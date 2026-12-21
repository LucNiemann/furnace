/**
 * Furnace Tracker - multi-system chiptune tracker
 * Copyright (C) 2021-2026 tildearrow and contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */
// Registro Gamer: SMAF export (.mmf) for the Yamaha YMU759 (MA-2), in the HandyPhone format of the MA-1/MA-2.
// SMAF is a score, not a register log: the song is played once and the note commands of every FM channel are
// recorded tick by tick, like the MIDI export (note on/off, instrument, volume, panning, slides, vibrato,
// arpeggio, volume macro), then written as HandyPhone events: 4 MTR tracks of 4 channels (the 16 FM voices),
// notes with their length (gate), octave shift, pitch bend (+-2 semitones: a bigger slide plays the note again),
// expression and panning. each instrument becomes an MA-2 FM voice (VMA exclusive, 2 or 4 operators: the fields of
// the YMU759 instrument are the same as the chip's). time base: 4 ms. the PCM channel is not exported.

#include "smaf.h"
#include "../engine.h"
#include "../ta-log.h"
#include <fmt/printf.h>
#include <map>
#include <vector>
#include <algorithm>
#include <math.h>

namespace {

struct SEv {
  int ms4;      // time, in 4 ms units
  int order;
  int type;     // 0 note, 1 control (long event: data, value), 2 program/bank (done as control)
  int a, b;     // note: midi key, gate (4 ms units); control: data code, value
};

enum { SE_NOTE=0, SE_CTRL=1 };

void varHps(std::vector<unsigned char>& o, unsigned int v) {
  if (v<0x80) {
    o.push_back(v);
  } else {
    o.push_back(0x80|(((v>>7)-1)&0x7f));
    o.push_back(v&0x7f);
  }
}

void be32(std::vector<unsigned char>& o, unsigned int v) {
  o.push_back(v>>24); o.push_back((v>>16)&0xff); o.push_back((v>>8)&0xff); o.push_back(v&0xff);
}

void chunk(std::vector<unsigned char>& o, const char* id, unsigned char id4, const std::vector<unsigned char>& body) {
  o.push_back(id[0]); o.push_back(id[1]); o.push_back(id[2]); o.push_back(id4);
  be32(o,body.size());
  o.insert(o.end(),body.begin(),body.end());
}

// SMAF CRC: CRC-16/CCITT (polynomial 1021h, starting at FFFFh), inverted
unsigned short smafCRC(const unsigned char* p, size_t n) {
  unsigned short c=0xffff;
  for (size_t i=0; i<n; i++) {
    c^=(unsigned short)p[i]<<8;
    for (int k=0; k<8; k++) c=(c&0x8000)?((c<<1)^0x1021):(c<<1);
  }
  return ~c;
}

}

void DivExportSMAF::run() {
  int sysY=-1;
  for (int i=0; i<e->song.systemLen; i++) {
    if (e->song.system[i]==DIV_SYSTEM_YMU759 && sysY<0) sysY=i;
    else logAppendf("WARNING: chip %d (%s) is not exported to SMAF; ignored",i,e->getSystemName(e->song.system[i]));
  }
  if (sysY<0) {
    fail(_("no Yamaha YMU759 in this song"));
    return;
  }
  int chBase=0;
  for (int i=0; i<sysY; i++) chBase+=e->getChannelCount(e->song.system[i]);
  int chans=16;   // the FM channels (the 17th is the PCM)

  // instruments -> program numbers (in the order they are used)
  std::map<int,int> progOf;
  std::vector<int> progIns;

  // RG: same pitch model as the MIDI export: 1/128 semitone units
  bool linear=e->song.compatFlags.linearPitch!=0;
  double unitsPerSemi=linear?128.0:16.0;
  struct MacroRun {
    const DivInstrumentMacro* m;
    int pos, delay, spd;
    bool on;
    MacroRun(): m(NULL), pos(0), delay(0), spd(1), on(false) {}
    void start(const DivInstrumentMacro* mm) {
      m=mm;
      on=(mm!=NULL && mm->len>0);
      pos=0;
      if (on) { delay=mm->delay; spd=MAX(1,(int)mm->speed); }
    }
    int value() const { return on?m->val[MIN(pos,(int)m->len-1)]:0; }
    void step(bool released) {
      if (!on) return;
      if (delay>0) { delay--; return; }
      if (--spd>0) return;
      spd=MAX(1,(int)m->speed);
      int len=m->len, loop=m->loop, rel=m->rel;
      pos++;
      if (!released && rel<len && pos>rel) {
        pos=(loop<len && loop<rel)?loop:rel;
      } else if (pos>=len) {
        pos=(loop<len && (released?(rel>=len || loop>rel):true))?loop:len-1;
      }
    }
  };

  // per channel: notes (start tick, end tick, key) and controls (tick, code, value)
  struct Note { int t0, t1, key; };
  struct Ctl { int t, order, code, val; };
  std::vector<std::vector<Note>> notes(chans);
  std::vector<std::vector<Ctl>> ctls(chans);
  std::vector<int> curIns(chans,-1), playing(chans,-1), onTick(chans,0), lastNote(chans,-1);
  std::vector<int> lastProg(chans,-1), lastBend(chans,64), lastExpr(chans,-1), lastPan(chans,-1);
  std::vector<double> pitchAbs(chans,0.0), pitchCmd(chans,0.0);
  std::vector<int> baseNote(chans,-1), volNow(chans,-1);
  std::vector<bool> released(chans,false);
  std::vector<MacroRun> volMac(chans), arpMac(chans);
  int order=0;
  int maxVol=MAX(1,e->getMaxVolumeChan(chBase));
  auto ctl=[&](int c, int t, int code, int val) {
    Ctl x; x.t=t; x.order=order++; x.code=code; x.val=val&0xff;
    ctls[c].push_back(x);
  };
  auto noteOff=[&](int c, int t) {
    if (playing[c]>=0) {
      Note n; n.t0=onTick[c]; n.t1=MAX(t,onTick[c]); n.key=playing[c];
      notes[c].push_back(n);
      playing[c]=-1;
    }
  };
  auto noteOn=[&](int c, int t, int note) {
    noteOff(c,t);
    int key=note-48;   // Furnace note -> SMAF key (octave 0, C = key 36), as DefleMask writes it
    if (key<0 || key>127) return;
    int ins=curIns[c];
    if (ins>=0 && ins<e->song.insLen) {
      if (!progOf.count(ins)) {
        if (progIns.size()>=128) {
          logAppend("WARNING: more than 128 instruments; the rest play as the first");
        } else {
          progOf[ins]=progIns.size();
          progIns.push_back(ins);
        }
      }
      int pc=progOf.count(ins)?progOf[ins]:0;
      if (pc!=lastProg[c]) {
        ctl(c,t,0x1,0);     // bank 0
        ctl(c,t,0x0,pc);    // program
        lastProg[c]=pc;
      }
    }
    if (lastBend[c]!=64) {
      ctl(c,t,0x4,64);
      lastBend[c]=64;
    }
    playing[c]=key;
    onTick[c]=t;
    baseNote[c]=note;
  };

  e->rgCmdHook=[&](const DivCommand& cmd) {
    int c=cmd.chan-chBase;
    if (c<0 || c>=chans) return;
    int tick=(int)ticks.size();
    switch (cmd.cmd) {
      case DIV_CMD_NOTE_ON: {
        int note=cmd.value;
        if (note==DIV_NOTE_NULL) note=lastNote[c];
        if (note<0 || (note&DIV_NOTE_RAW_FLAG)) break;
        lastNote[c]=note;
        pitchAbs[c]=note*unitsPerSemi;
        released[c]=false;
        {
          int ins=curIns[c];
          DivInstrument* in=(ins>=0 && ins<e->song.insLen)?e->song.ins[ins]:NULL;
          volMac[c].start(in?&in->std.volMacro:NULL);
          arpMac[c].start(in?&in->std.arpMacro:NULL);
        }
        noteOn(c,tick,note);
        break;
      }
      case DIV_CMD_LEGATO: {
        int note=cmd.value;
        if (note<0 || note==DIV_NOTE_NULL || (note&DIV_NOTE_RAW_FLAG)) break;
        lastNote[c]=note;
        pitchAbs[c]=note*unitsPerSemi;
        break;
      }
      case DIV_CMD_NOTE_PORTA: {
        double target=(cmd.value2==DIV_NOTE_NULL)?pitchAbs[c]:(double)cmd.value2*unitsPerSemi;
        double sp=(double)MAX(0,cmd.value);
        if (pitchAbs[c]<target) pitchAbs[c]=MIN(target,pitchAbs[c]+sp);
        else if (pitchAbs[c]>target) pitchAbs[c]=MAX(target,pitchAbs[c]-sp);
        break;
      }
      case DIV_CMD_PITCH:
        pitchCmd[c]=(double)cmd.value*(linear?1.0:unitsPerSemi/128.0);
        break;
      case DIV_CMD_NOTE_OFF:
        noteOff(c,tick);
        break;
      case DIV_CMD_NOTE_OFF_ENV:
      case DIV_CMD_ENV_RELEASE:
        released[c]=true;
        if (!volMac[c].on || volMac[c].m->rel>=volMac[c].m->len) noteOff(c,tick);
        break;
      case DIV_CMD_INSTRUMENT:
        curIns[c]=cmd.value;
        break;
      case DIV_CMD_VOLUME:
        volNow[c]=cmd.value;
        break;
      case DIV_CMD_PANNING: {
        int l=cmd.value, r=cmd.value2;
        int pan=64;
        if (l+r>0) pan=(127*r+(l+r)/2)/(l+r);
        if (pan>127) pan=127;
        if (pan!=lastPan[c]) {
          ctl(c,tick,0xA,pan);
          lastPan[c]=pan;
        }
        break;
      }
      default:
        break;
    }
  };
  // each tick: pitch bend (+-2 semitones; further away the note plays again) and expression (volume x macro)
  tickHook=[&](int t) {
    for (int c=0; c<chans; c++) {
      if (playing[c]<0) {
        volMac[c].step(released[c]);
        arpMac[c].step(released[c]);
        continue;
      }
      double semis=(pitchAbs[c]+pitchCmd[c])/unitsPerSemi-(double)baseNote[c];
      if (arpMac[c].on) {
        int av=arpMac[c].value();
        if (av&(1<<30)) semis=(double)((av&~(1<<30))+60-baseNote[c]);
        else semis+=(double)av;
      }
      if (semis>1.98 || semis<-1.98) {
        int nn=(int)floor((double)baseNote[c]+semis+0.5);
        noteOn(c,t+1,nn);
        semis-=(double)(nn-baseNote[c]);
        baseNote[c]=nn;
      }
      int bend=64+(int)round(semis/2.0*64.0);
      if (bend<0) bend=0;
      if (bend>127) bend=127;
      if (bend!=lastBend[c]) {
        ctl(c,t,0x4,bend);
        lastBend[c]=bend;
      }
      double ex=1.0;
      if (volMac[c].on) ex*=(double)MAX(0,volMac[c].value())/(double)maxVol;
      if (volNow[c]>=0) ex*=(double)volNow[c]/(double)maxVol;
      int expr=(int)round(MIN(1.0,MAX(0.0,ex))*127.0);
      if (expr!=lastExpr[c]) {
        ctl(c,t,0xB,expr);
        lastExpr[c]=expr;
      }
      if (released[c] && volMac[c].on && volMac[c].pos>=volMac[c].m->len-1 && volMac[c].m->loop>=volMac[c].m->len) noteOff(c,t+1);
      volMac[c].step(released[c]);
      arpMac[c].step(released[c]);
    }
  };
  bool ok=capture(std::vector<int>());
  e->rgCmdHook=nullptr;
  tickHook=nullptr;
  if (!ok) {
    fail("aborted");
    return;
  }
  int endTick=(int)ticks.size();
  for (int c=0; c<chans; c++) noteOff(c,endTick);
  progress[0].amount=0.6f;

  // ticks -> 4 ms units
  auto ms4=[&](int t) -> int { return (int)floor((double)t*250.0/tickRate+0.5); };

  // the FM voices (VMA exclusives: 43 03 00 bank pc, 2 global bytes, 5 bytes per operator)
  std::vector<std::vector<unsigned char>> voices;
  for (size_t p=0; p<progIns.size(); p++) {
    DivInstrument* in=e->song.ins[progIns[p]];
    std::vector<unsigned char> v;
    v.push_back(0x43); v.push_back(0x03); v.push_back(0x00); v.push_back(0x00); v.push_back(p);
    // global: LFO (the instrument's FMS field) | FB | algorithm. 4-op instruments use the MA-2 4-op algorithms
    // (OPL3 0: 1>2>3>4 = 4, 1: 1+(2>3>4) = 6, 2: (1>2)+(3>4) = 5, 3: 1+(2>3)+4 = 7) and the operators go in the
    // chip's order (Furnace keeps the 4-op pairs as 1, 3, 2, 4)
    bool four=(in->fm.ops==4);
    static const unsigned char alg4[4]={4,6,5,7};
    v.push_back(((in->fm.fms&3)<<6)|((in->fm.fb&7)<<3)|(four?alg4[in->fm.alg&3]:(in->fm.alg&1)));
    v.push_back(0x01);
    static const int ord4[4]={0,2,1,3};
    for (int o=0; o<(four?4:2); o++) {
      const DivInstrumentFM::Operator& op=in->fm.op[four?ord4[o]:o];
      v.push_back(((op.mult&15)<<4)|((op.vib&1)<<3)|((op.egt&1)<<2)|((op.sus&1)<<1)|(op.ksr&1));
      v.push_back(((op.rr&15)<<4)|(op.dr&15));
      v.push_back(((op.ar&15)<<4)|(op.sl&15));
      v.push_back(((op.tl&63)<<2)|(op.ksl&3));
      v.push_back(((op.dvb&3)<<6)|((op.dam&3)<<4)|((op.am&1)<<3)|(op.ws&7));
    }
    v.push_back(0xf7);
    voices.push_back(v);
  }

  // 4 tracks of 4 channels
  std::vector<unsigned char> tracks;
  int usedTracks=0;
  for (int tr=0; tr<4; tr++) {
    std::vector<SEv> ev;
    int ord=0;
    bool any=false;
    for (int k=0; k<4; k++) {
      int c=tr*4+k;
      if (notes[c].empty()) continue;
      any=true;
      // octave shift of this channel: the note goes in 4 octaves (36 + 12*shift .. 83 + 12*shift)
      int shift=0;
      for (Ctl& x: ctls[c]) {
        SEv s; s.ms4=ms4(x.t); s.order=x.order*2; s.type=SE_CTRL; s.a=(k<<6)|0x30|x.code; s.b=x.val; ev.push_back(s);
      }
      for (Note& n: notes[c]) {
        int on=ms4(n.t0), off=ms4(n.t1);
        int gate=MAX(1,off-on);
        if (gate>16511) gate=16511;
        // octave of the note inside the 4 of the current shift; (ch 0, octave 0, C) is 00h, the control
        // prefix: that one goes an octave up with the shift
        int rel=n.key-36-12*shift;
        int need=shift;
        if (rel<0 || rel>47 || (k==0 && rel<12 && (rel%12)==0)) {
          need=(int)floor((double)(n.key-36-12)/12.0)-1+1;
          need=MAX(-4,MIN(4,(n.key-36)/12-1));
          rel=n.key-36-12*need;
          if (k==0 && rel>=0 && rel<12 && rel==0) { need--; rel+=12; }
          if (rel<0 || rel>47) continue;   // out of reach even with the shift
        }
        if (need!=shift) {
          SEv s; s.ms4=on; s.order=ord++; s.type=SE_CTRL; s.a=(k<<6)|0x32; s.b=(need>0)?need:(need<0)?(0x80-need):0;
          s.order=-1000000+s.order;  // before the note
          ev.push_back(s);
          shift=need;
        }
        SEv s; s.ms4=on; s.order=1000000+ord++; s.type=SE_NOTE; s.a=(k<<6)|((rel/12)<<4)|(rel%12); s.b=gate;
        ev.push_back(s);
      }
    }
    if (!any) continue;
    std::stable_sort(ev.begin(),ev.end(),[](const SEv& x, const SEv& y) {
      if (x.ms4!=y.ms4) return x.ms4<y.ms4;
      return x.order<y.order;
    });
    std::vector<unsigned char> seq;
    int now=0;
    auto dur=[&](int to) {
      int d=to-now;
      while (d>16511) {
        varHps(seq,16511);
        seq.push_back(0xff); seq.push_back(0x00);   // NOP
        d-=16511;
      }
      varHps(seq,MAX(0,d));
      now=to;
    };
    for (SEv& s: ev) {
      dur(s.ms4);
      if (s.type==SE_NOTE) {
        seq.push_back(s.a);
        varHps(seq,s.b);
      } else {
        seq.push_back(0x00);
        seq.push_back(s.a);
        seq.push_back(s.b);
      }
    }
    // end: after the last note ends
    int lastEnd=now;
    for (SEv& s: ev) if (s.type==SE_NOTE) lastEnd=MAX(lastEnd,s.ms4+s.b);
    dur(lastEnd);
    seq.push_back(0x00); seq.push_back(0x00); seq.push_back(0x00);

    // setup: the voices (FF F0 len payload)
    std::vector<unsigned char> setup;
    for (auto& v: voices) {
      setup.push_back(0xff); setup.push_back(0xf0);
      varHps(setup,v.size());
      setup.insert(setup.end(),v.begin(),v.end());
    }
    std::vector<unsigned char> body;
    body.push_back(0x00);   // format: HandyPhone
    body.push_back(0x00);   // sequence: stream
    body.push_back(0x02);   // duration time base: 4 ms
    body.push_back(0x02);   // gate time base: 4 ms
    body.push_back(0x11); body.push_back(0x11);   // channel status: 4 melody channels
    chunk(body,"Mts",'u',setup);
    chunk(body,"Mts",'q',seq);
    chunk(tracks,"MTR",(unsigned char)(tr+1),body);
    usedTracks++;
  }
  if (!usedTracks) {
    fail(_("the song has no notes to export"));
    return;
  }

  // contents info + title/author (OPDA) + tracks, in MMMD with the CRC at the end
  std::vector<unsigned char> all;
  {
    std::vector<unsigned char> cnti;
    cnti.push_back(0x00);   // class: Yamaha
    cnti.push_back(0x00);   // type
    cnti.push_back(0x01);   // text code: ISO 8859-1
    cnti.push_back(0x00);   // copy status
    cnti.push_back(0x00);   // copy count
    chunk(all,"CNT",'I',cnti);
    std::vector<unsigned char> dch;
    auto tag=[&](const char* k, const String& s) {
      if (s.empty()) return;
      String v=s.substr(0,250);
      dch.push_back(k[0]); dch.push_back(k[1]); dch.push_back(v.size()>>8); dch.push_back(v.size()&0xff);
      dch.insert(dch.end(),v.begin(),v.end());
    };
    tag("ST",e->song.name);
    tag("AN",e->song.author);
    tag("SW","Registro Gamer Tracker (Furnace)");
    if (!dch.empty()) {
      std::vector<unsigned char> opda;
      chunk(opda,"Dch",0x01,dch);
      chunk(all,"OPD",'A',opda);
    }
    all.insert(all.end(),tracks.begin(),tracks.end());
  }
  std::vector<unsigned char> file;
  file.push_back('M'); file.push_back('M'); file.push_back('M'); file.push_back('D');
  be32(file,all.size()+2);
  file.insert(file.end(),all.begin(),all.end());
  unsigned short crc=smafCRC(file.data(),file.size());
  file.push_back(crc>>8);
  file.push_back(crc&0xff);
  logAppendf("%d tracks, %d FM voices",usedTracks,(int)voices.size());

  SafeWriter* w=new SafeWriter;
  w->init();
  w->write(file.data(),file.size());
  output.push_back(DivROMExportOutput("export.mmf",w));
  progress[0].amount=1.0f;
  logAppend("finished!");
  running=false;
}
