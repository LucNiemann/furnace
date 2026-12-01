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

// Registro Gamer: Standard MIDI File export.
// the song is played once and the note commands of every channel are recorded tick by tick
// (note on/off, legato, instrument, volume, panning). one MIDI tick = one Furnace tick, and the
// tempo is set so that a beat (rows per beat x speed) is a quarter note.
// chip effects become their closest MIDI counterpart: vibrato, slides, portamento, arpeggio (effect and
// macro) and fine pitch become pitch bend (range +-24 semitones, set by RPN); the volume macro, volume
// slides and volume changes during a note become expression (CC 11); panning becomes CC 10.
// each Furnace channel becomes a track. instruments named after General MIDI programs or drums
// (as the MIDI import names them) go back to that program or drum key, so a MIDI file imported
// into Furnace comes back out close to the original; other instruments use Lead 1 (square).

#include "midiexp.h"
#include "../engine.h"
#include "../ta-log.h"
#include <fmt/printf.h>
#include <map>
#include <vector>
#include <algorithm>
#include <string.h>
#include <math.h>

#define RGM_DRUM_FIRST 35
#define RGM_DRUM_LAST 81
#define RGM_NOTE_BIAS 48

extern const char* midiGMInstrumentNames[128];
extern const char* midiGMDrumNames[RGM_DRUM_LAST-RGM_DRUM_FIRST+1];

namespace {

struct MEv {
  int tick;
  int order; // keeps events of the same tick in the order they happened
  unsigned char st, d1, d2;
  int len; // 2 or 3 bytes
};

// what an instrument means in MIDI terms
struct MIns {
  bool drum;     // plays on the drum channel
  int program;   // GM program (melodic) or drum kit (drums)
  int key;       // fixed drum key (-1: use the note)
};

void varLen(std::vector<unsigned char>& o, unsigned int v) {
  unsigned char b[5];
  int n=0;
  b[n++]=v&0x7f;
  v>>=7;
  while (v) {
    b[n++]=0x80|(v&0x7f);
    v>>=7;
  }
  while (n>0) o.push_back(b[--n]);
}

void be32(std::vector<unsigned char>& o, unsigned int v) {
  o.push_back(v>>24); o.push_back(v>>16); o.push_back(v>>8); o.push_back(v);
}

}

void DivExportMIDI::run() {
  int chans=e->getTotalChannelCount();
  if (chans<1) {
    fail("no channels");
    return;
  }

  // instruments -> MIDI meaning
  std::vector<MIns> insMap;
  for (int i=0; i<e->song.insLen; i++) {
    MIns m;
    m.drum=false;
    m.program=80; // Lead 1 (square): a good default for chip sounds
    m.key=-1;
    String name=e->song.ins[i]->name;
    bool found=false;
    for (int p=0; p<128; p++) {
      if (name==midiGMInstrumentNames[p]) {
        m.program=p;
        found=true;
        break;
      }
    }
    if (!found) {
      for (int d=0; d<=RGM_DRUM_LAST-RGM_DRUM_FIRST; d++) {
        if (name.compare(0,strlen(midiGMDrumNames[d]),midiGMDrumNames[d])==0) {
          m.drum=true;
          m.program=0;
          m.key=RGM_DRUM_FIRST+d;
          found=true;
          break;
        }
      }
    }
    if (!found) {
      int kit=0, k=0;
      if (name=="Standard Drum Kit") {
        m.drum=true;
        m.program=0;
      } else if (sscanf(name.c_str(),"Drum Kit %d",&kit)==1) {
        m.drum=true;
        m.program=kit&127;
      } else if (sscanf(name.c_str(),"Drum %d",&k)==1) {
        m.drum=true;
        m.program=0;
        m.key=k&127;
      }
      // "(Kit n)" after a drum name
      size_t kp=name.find("(Kit ");
      if (m.drum && kp!=String::npos) m.program=atoi(name.c_str()+kp+5)&127;
    }
    insMap.push_back(m);
  }

  // per channel recording
  std::vector<std::vector<MEv>> evs(chans);
  std::vector<int> curIns(chans,-1);
  std::vector<int> curVel(chans,100);
  std::vector<int> playing(chans,-1);     // key playing (-1: none)
  std::vector<int> playingCh(chans,-1);   // MIDI channel of that key
  std::vector<int> progOf(16,-1);         // last program sent on each MIDI channel
  std::vector<int> panOf(chans,-1);
  int order=0;

  // MIDI channel of each Furnace channel for melodic notes (skipping the drum channel 10)
  std::vector<int> melCh(chans);
  for (int c=0; c<chans; c++) {
    int k=c%15;
    melCh[c]=(k>=9)?(k+1):k;
  }

  int maxVolOf[DIV_MAX_CHANS];
  for (int c=0; c<chans && c<DIV_MAX_CHANS; c++) {
    maxVolOf[c]=MAX(1,e->getMaxVolumeChan(c));
    curVel[c]=127;
  }

  // RG: efeitos -> MIDI. altura em 1/128 de semitom (como o "linear pitch" do Furnace)
  bool linear=e->song.compatFlags.linearPitch!=0;
  double unitsPerSemi=linear?128.0:16.0; // sem linear pitch os slides são em período; aproximação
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
  std::vector<double> pitchAbs(chans,0.0);   // altura atual da nota (com slides/portamento/legato)
  std::vector<double> pitchCmd(chans,0.0);   // vibrato e afinação (comando PITCH)
  std::vector<int> baseNote(chans,-1);       // nota do Furnace que está tocando no MIDI
  std::vector<int> lastBend(chans,8192);
  std::vector<int> lastExpr(chans,127);
  std::vector<int> volNow(chans,-1);         // volume do canal agora
  std::vector<int> volAtOn(chans,-1);        // volume quando a nota começou (vai na velocidade)
  std::vector<bool> released(chans,false);
  std::vector<MacroRun> volMac(chans), arpMac(chans);
  std::vector<bool> rpnSent(16,false);
  auto chOf=[&](int c) -> int {
    int ins=curIns[c];
    if (ins>=0 && ins<(int)insMap.size() && insMap[ins].drum) return 9;
    return melCh[c];
  };

  auto add=[&](int ch, int tick, unsigned char st, unsigned char d1, unsigned char d2, int len) {
    MEv v;
    v.tick=tick;
    v.order=order++;
    v.st=st;
    v.d1=d1&127;
    v.d2=d2&127;
    v.len=len;
    evs[ch].push_back(v);
  };
  auto noteOff=[&](int c, int tick) {
    if (playing[c]>=0) {
      add(c,tick,0x80|playingCh[c],playing[c],0,3);
      playing[c]=-1;
    }
  };
  auto noteOn=[&](int c, int tick, int note) {
    noteOff(c,tick);
    int ins=curIns[c];
    MIns m;
    m.drum=false; m.program=80; m.key=-1;
    if (ins>=0 && ins<(int)insMap.size()) m=insMap[ins];
    int mch=m.drum?9:melCh[c];
    int key=m.drum?((m.key>=0)?m.key:(note-RGM_NOTE_BIAS)):(note-RGM_NOTE_BIAS);
    if (key<0 || key>127) return;
    if (progOf[mch]!=m.program) {
      add(c,tick,0xc0|mch,m.program,0,2);
      progOf[mch]=m.program;
    }
    if (mch!=9 && !rpnSent[mch]) {
      // faixa do pitch bend: +-24 semitons
      add(c,tick,0xb0|mch,101,0,3); add(c,tick,0xb0|mch,100,0,3);
      add(c,tick,0xb0|mch,6,24,3); add(c,tick,0xb0|mch,38,0,3);
      add(c,tick,0xb0|mch,101,127,3); add(c,tick,0xb0|mch,100,127,3);
      rpnSent[mch]=true;
    }
    if (mch!=9 && lastBend[c]!=8192) {
      add(c,tick,0xe0|mch,0,64,3);
      lastBend[c]=8192;
    }
    int vel=MAX(1,MIN(127,curVel[c]));
    add(c,tick,0x90|mch,key,vel,3);
    playing[c]=key;
    playingCh[c]=mch;
    baseNote[c]=key+RGM_NOTE_BIAS;
    volAtOn[c]=volNow[c];
  };

  std::vector<int> lastNote(chans,-1);


  e->rgCmdHook=[&](const DivCommand& cmd) {
    int c=cmd.chan;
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
        // troca a altura sem tocar a nota de novo (arpejo, legato): vira pitch bend
        int note=cmd.value;
        if (note<0 || note==DIV_NOTE_NULL || (note&DIV_NOTE_RAW_FLAG)) break;
        lastNote[c]=note;
        pitchAbs[c]=note*unitsPerSemi;
        break;
      }
      case DIV_CMD_NOTE_PORTA: {
        // slide/portamento: anda "value" unidades por tique até a nota alvo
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
        // soltar: a nota acaba, mas antes o macro de volume vai para a parte de soltar (se tiver)
        released[c]=true;
        if (!volMac[c].on || volMac[c].m->rel>=volMac[c].m->len) noteOff(c,tick);
        break;
      case DIV_CMD_INSTRUMENT:
        curIns[c]=cmd.value;
        break;
      case DIV_CMD_VOLUME:
        if (c<DIV_MAX_CHANS) curVel[c]=(127*MAX(0,cmd.value)+maxVolOf[c]/2)/maxVolOf[c];
        volNow[c]=cmd.value;
        break;
      case DIV_CMD_PANNING: {
        int l=cmd.value, r=cmd.value2;
        int pan=64;
        if (l+r>0) pan=(127*r+(l+r)/2)/(l+r);
        if (pan!=panOf[c]) {
          int mch=(curIns[c]>=0 && curIns[c]<(int)insMap.size() && insMap[curIns[c]].drum)?9:melCh[c];
          add(c,tick,0xb0|mch,10,MIN(127,pan),3);
          panOf[c]=pan;
        }
        break;
      }
      default:
        break;
    }
  };
  // a cada tique: pitch bend (altura atual - nota tocando) e expressão (macro de volume e mudanças de volume)
  tickHook=[&](int t) {
    for (int c=0; c<chans && c<DIV_MAX_CHANS; c++) {
      if (playing[c]<0) {
        volMac[c].step(released[c]);
        arpMac[c].step(released[c]);
        continue;
      }
      int mch=playingCh[c];
      if (mch!=9) {
        double semis=(pitchAbs[c]+pitchCmd[c])/unitsPerSemi-(double)baseNote[c];
        if (semis>23.9 || semis<-23.9) {
          // slide/legato saiu da faixa do bend: toca a nota nova
          int nn=(int)floor((pitchAbs[c]+pitchCmd[c])/unitsPerSemi+0.5);
          noteOn(c,t+1,nn);
          semis=(pitchAbs[c]+pitchCmd[c])/unitsPerSemi-(double)baseNote[c];
        }
        if (arpMac[c].on) {
          int av=arpMac[c].value();
          // nota fixa: valor absoluto (0 = C-0, que é a nota 60 do Furnace); senão, semitons a mais
          if (av&(1<<30)) semis=(double)((av&~(1<<30))+60-baseNote[c]);
          else semis+=(double)av;
        }
        if (semis>24.0) semis=24.0;
        if (semis<-24.0) semis=-24.0;
        int bend=8192+(int)round(semis/24.0*8192.0);
        if (bend<0) bend=0;
        if (bend>16383) bend=16383;
        if (bend!=lastBend[c]) {
          add(c,t,0xe0|mch,bend&127,bend>>7,3);
          lastBend[c]=bend;
        }
      }
      // expressão: macro de volume x (volume agora / volume quando a nota começou)
      double ex=1.0;
      if (volMac[c].on) ex*=(double)MAX(0,volMac[c].value())/(double)maxVolOf[c];
      if (volNow[c]>=0 && volAtOn[c]>0) ex*=(double)volNow[c]/(double)volAtOn[c];
      else if (volNow[c]==0) ex=0.0;
      int expr=(int)round(MIN(1.0,MAX(0.0,ex))*127.0);
      if (expr!=lastExpr[c]) {
        add(c,t,0xb0|mch,11,expr,3);
        lastExpr[c]=expr;
      }
      // macro de volume chegou ao fim depois de soltar: a nota acaba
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

  // timing: a beat (rows per beat x speed) is a quarter note
  int speed=MAX(1,(int)e->curSubSong->speeds.val[0]);
  int rpb=MAX(1,(int)e->curSubSong->hilightA);
  int ppq=MIN(960,MAX(1,speed*rpb));
  double hz=(tickRate>0)?tickRate:60.0;
  unsigned int usPerQ=(unsigned int)(1000000.0*(double)ppq/hz+0.5);
  if (usPerQ>0xffffff) usPerQ=0xffffff;

  // tracks
  std::vector<std::vector<unsigned char>> tracks;
  {
    std::vector<unsigned char> t;
    // song name
    String name=e->song.name.empty()?String("Furnace"):e->song.name;
    if (name.size()>255) name.resize(255);
    t.push_back(0); t.push_back(0xff); t.push_back(0x03); t.push_back((unsigned char)name.size());
    for (char ch: name) t.push_back((unsigned char)ch);
    // tempo
    t.push_back(0); t.push_back(0xff); t.push_back(0x51); t.push_back(0x03);
    t.push_back((usPerQ>>16)&0xff); t.push_back((usPerQ>>8)&0xff); t.push_back(usPerQ&0xff);
    // 4/4
    t.push_back(0); t.push_back(0xff); t.push_back(0x58); t.push_back(0x04);
    t.push_back(4); t.push_back(2); t.push_back(24); t.push_back(8);
    // loop point (as a marker, like many players read it)
    if (loopTick>=0) {
      varLen(t,(unsigned int)loopTick);
      t.push_back(0xff); t.push_back(0x06); t.push_back(9);
      const char* lp="loopStart";
      for (int k=0; k<9; k++) t.push_back((unsigned char)lp[k]);
      varLen(t,(unsigned int)(endTick-loopTick));
      t.push_back(0xff); t.push_back(0x06); t.push_back(7);
      const char* le="loopEnd";
      for (int k=0; k<7; k++) t.push_back((unsigned char)le[k]);
    }
    t.push_back(0); t.push_back(0xff); t.push_back(0x2f); t.push_back(0);
    tracks.push_back(t);
  }
  int used=0;
  for (int c=0; c<chans; c++) {
    bool hasNote=false;
    for (MEv& v: evs[c]) if ((v.st&0xf0)==0x90) hasNote=true;
    if (!hasNote) continue;
    used++;
    std::stable_sort(evs[c].begin(),evs[c].end(),[](const MEv& a, const MEv& b) {
      if (a.tick!=b.tick) return a.tick<b.tick;
      return a.order<b.order;
    });
    std::vector<unsigned char> t;
    String tn=e->getChannelName(c);
    if (tn.size()>255) tn.resize(255);
    t.push_back(0); t.push_back(0xff); t.push_back(0x03); t.push_back((unsigned char)tn.size());
    for (char ch: tn) t.push_back((unsigned char)ch);
    int last=0;
    for (MEv& v: evs[c]) {
      varLen(t,(unsigned int)(v.tick-last));
      last=v.tick;
      t.push_back(v.st);
      t.push_back(v.d1);
      if (v.len==3) t.push_back(v.d2);
    }
    varLen(t,(unsigned int)MAX(0,endTick-last));
    t.push_back(0xff); t.push_back(0x2f); t.push_back(0);
    tracks.push_back(t);
  }
  if (used==0) {
    fail(_("the song has no notes to export"));
    return;
  }

  SafeWriter* w=new SafeWriter;
  w->init();
  w->write("MThd",4);
  w->writeI_BE(6);
  w->writeS_BE(1);
  w->writeS_BE((short)tracks.size());
  w->writeS_BE((short)ppq);
  for (std::vector<unsigned char>& t: tracks) {
    w->write("MTrk",4);
    w->writeI_BE((int)t.size());
    w->write(t.data(),t.size());
  }
  logAppendf("%d tracks, %d ticks per quarter note, %.2f BPM",used,ppq,60000000.0/(double)usPerQ);
  output.push_back(DivROMExportOutput("export.mid",w));
  progress[0].amount=1.0f;
  logAppend("finished!");
  running=false;
}
