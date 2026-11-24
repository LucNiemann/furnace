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

// Registro Gamer: "faithful" module export (MOD, S3M, XM, IT, MPTM).
// the song is played once and the state of every sample channel is recorded on every tick
// (sample, frequency, volume, panning, note starts). the module then plays one row per tick:
// a note starts the sample, the volume column holds the volume (or panning) and the effect column
// follows the pitch with fine slides (or regular slides, at speed 2), so macros, arpeggios, vibratos
// and slides all sound as in Furnace. the patterns are not meant for editing.

#include "module.h"
#include "../engine.h"
#include "../ta-log.h"
#include "../platform/amiga.h"
#include "../platform/pcmdac.h"
#include <fmt/printf.h>
#include <math.h>
#include <map>
#include <algorithm>
#include <string.h>

namespace {

// one sample of the module
struct MSmp {
  std::vector<short> data;
  bool bits16;
  int loopStart, loopEnd; // frames; loopEnd is exclusive
  int loopType; // 0: none, 1: forward, 2: ping-pong
  String name;
  bool isWave;
  double scale; // the data was resampled: play at freq/scale, offsets/scale
  long long uses;
  std::vector<double> freqs; // playback rates at note starts (for tuning)
  // tuning (filled in later): base0 = pitch (in model units) of note index 0
  double ref;
  int c5; // IT/S3M rate of the reference note
  int rel, fine; // XM relative note and finetune; MOD finetune in fine
  MSmp(): bits16(false), isWave(false), scale(1.0), uses(0), loopStart(0), loopEnd(0), loopType(0), ref(8363), c5(8363), rel(0), fine(0) {}
};

// state of one channel at one tick
struct MState {
  int smp;
  double freq;
  int vol, pan;
  bool trig;
  int off;
  MState(): smp(-1), freq(0), vol(0), pan(32), trig(false), off(0) {}
};

struct MSrc {
  int sys, ch, gch;
  DivSystem type;
};

// generic pattern cell
enum {
  FX_NONE=0,
  FX_OFFSET, // val: offset in units of 256 frames
  FX_PAN, // val: 0-64
  FX_SLIDE_XF, // val: signed amount (extra fine)
  FX_SLIDE_F, // val: signed amount (fine)
  FX_SLIDE_R, // val: signed amount (regular)
  FX_VOL, // val: 0-64 (MOD only)
  FX_JUMP, // val: order
  FX_BREAK // val: row
};

#define NOTE_NONE -1
#define NOTE_CUT -2

struct Cell {
  int note, ins, vtype, vval, fx, fv;
  Cell(): note(NOTE_NONE), ins(0), vtype(0), vval(0), fx(FX_NONE), fv(0) {}
  bool operator<(const Cell& o) const {
    if (note!=o.note) return note<o.note;
    if (ins!=o.ins) return ins<o.ins;
    if (vtype!=o.vtype) return vtype<o.vtype;
    if (vval!=o.vval) return vval<o.vval;
    if (fx!=o.fx) return fx<o.fx;
    return fv<o.fv;
  }
  bool operator==(const Cell& o) const {
    return note==o.note && ins==o.ins && vtype==o.vtype && vval==o.vval && fx==o.fx && fv==o.fv;
  }
};

struct FmtSpec {
  const char* name;
  const char* ext;
  int maxChans, maxSamples, maxRows, fixedRows, maxOrders, maxPatterns, maxTempo, maxNote;
  bool hasVolCol, hasExtraFine, periods, hasRestart;
  int maxOffset; // in units of 256 frames
  int maxRegular; // biggest regular slide parameter
};

const FmtSpec specs[5]={
  // name, ext, chans, samples, rows, fixed, orders, patterns, tempo, notes, volcol, xfine, periods, restart, offset, regular
  {"MOD", ".mod", 32, 31, 64, 64, 128, 100, 255, 36, false, false, true, false, 255, 255},
  {"S3M", ".s3m", 32, 99, 64, 64, 255, 100, 255, 96, true, true, true, false, 255, 0xdf},
  {"XM", ".xm", 32, 128, 256, 0, 256, 256, 255, 96, true, true, false, true, 255, 255},
  {"IT", ".it", 64, 240, 200, 0, 255, 240, 255, 120, true, true, false, false, 255, 0xdf},
  {"MPTM", ".mptm", 64, 240, 1024, 0, 255, 240, 1000, 120, true, true, false, false, 255, 0xdf},
};

// ProTracker periods (finetune 0), notes C-1 to B-3
const int ptPeriods[36]={
  856,808,762,720,678,640,604,570,538,508,480,453,
  428,404,381,360,340,320,302,285,269,254,240,226,
  214,202,190,180,170,160,151,143,135,127,120,113
};

#define MOD_CLOCK 3546895.0
#define S3M_CLOCK 14317056.0

}

void DivExportModule::run() {
  const FmtSpec& sp=specs[fmt];
  // find the sample channels
  std::vector<MSrc> src;
  int totalChans=e->getTotalChannelCount();
  for (int i=0; i<e->song.systemLen; i++) {
    DivSystem s=e->song.system[i];
    int n=0;
    if (s==DIV_SYSTEM_AMIGA) {
      n=4;
    } else if (s==DIV_SYSTEM_PCM_DAC) {
      n=((DivPlatformPCMDAC*)dispatchOf(i))->chans;
    } else {
      logAppendf("WARNING: chip %d (%s) does not play samples the module can use; ignored",i,e->getSystemName(s));
      continue;
    }
    for (int j=0; j<n; j++) {
      MSrc m;
      m.sys=i;
      m.ch=j;
      m.type=s;
      m.gch=-1;
      for (int c=0; c<totalChans; c++) {
        if (e->song.dispatchOfChan[c]==i && e->song.dispatchChanOfChan[c]==j) {
          m.gch=c;
          break;
        }
      }
      src.push_back(m);
    }
  }
  if (src.empty()) {
    fail(_("no sample chip in this song (the module export works with Amiga and Generic PCM)"));
    return;
  }
  int nch=(int)src.size();
  if (nch>sp.maxChans) {
    fail(fmt::sprintf(_("the song has %d sample channels, but %s supports up to %d"),nch,sp.name,sp.maxChans));
    return;
  }

  // capture
  std::vector<MSmp> bank;
  std::map<int,int> bankOfSample;
  std::map<std::vector<short>,int> bankOfWave;
  std::vector<std::vector<MState>> st;
  std::vector<bool> cmdTrig(DIV_MAX_CHANS,false);
  std::vector<int> cmdPos(DIV_MAX_CHANS,-1);
  std::vector<bool> amigaOn(4*DIV_MAX_CHIPS,false);
  std::vector<MState> prev(nch);
  bool warnedWave=false;

  auto sampleToBank=[&](int si, bool amiga) -> int {
    std::map<int,int>::iterator it=bankOfSample.find(si);
    if (it!=bankOfSample.end()) return it->second;
    DivSample* s=e->getSample(si);
    MSmp m;
    m.name=s->name;
    if (amiga) {
      int end=s->getLoopEndPosition(DIV_SAMPLE_DEPTH_8BIT);
      if (end>(int)s->samples) end=s->samples;
      if (end<0) end=0;
      for (int k=0; k<end; k++) m.data.push_back(s->data8==NULL?0:(short)(s->data8[k]*256));
      m.bits16=false;
      if (s->isLoopable()) {
        m.loopType=1;
        m.loopStart=s->getLoopStartPosition(DIV_SAMPLE_DEPTH_8BIT)&(~1);
        m.loopEnd=end;
      }
    } else {
      int len=s->samples;
      if (s->data16!=NULL && s->depth!=DIV_SAMPLE_DEPTH_8BIT) {
        m.bits16=true;
        for (int k=0; k<len; k++) m.data.push_back(s->data16[k]);
      } else if (s->data8!=NULL) {
        for (int k=0; k<len; k++) m.data.push_back((short)(s->data8[k]*256));
      } else if (s->data16!=NULL) {
        m.bits16=true;
        for (int k=0; k<len; k++) m.data.push_back(s->data16[k]);
      }
      if (s->isLoopable()) {
        m.loopType=(s->loopMode==DIV_SAMPLE_LOOP_PINGPONG)?2:1;
        if (s->loopMode==DIV_SAMPLE_LOOP_BACKWARD) logAppendf("WARNING: sample %d loops backwards; exported as a forward loop",si);
        m.loopStart=s->loopStart;
        m.loopEnd=MIN(s->loopEnd,len);
        if (m.loopEnd<len) m.data.resize(m.loopEnd);
      }
    }
    if (m.data.empty()) m.data.push_back(0);
    int idx=(int)bank.size();
    bank.push_back(m);
    bankOfSample[si]=idx;
    return idx;
  };

  auto waveToBank=[&](const std::vector<short>& w) -> int {
    std::map<std::vector<short>,int>::iterator it=bankOfWave.find(w);
    if (it!=bankOfWave.end()) return it->second;
    MSmp m;
    m.name=fmt::sprintf("wave %d",(int)bankOfWave.size());
    m.isWave=true;
    m.data=w;
    m.loopType=1;
    m.loopStart=0;
    m.loopEnd=w.size();
    int idx=(int)bank.size();
    bank.push_back(m);
    bankOfWave[w]=idx;
    return idx;
  };

  e->rgCmdHook=[&](const DivCommand& c) {
    if (c.chan<0 || c.chan>=DIV_MAX_CHANS) return;
    if (c.cmd==DIV_CMD_NOTE_ON) {
      cmdTrig[c.chan]=true;
    } else if (c.cmd==DIV_CMD_SAMPLE_POS) {
      cmdTrig[c.chan]=true;
      cmdPos[c.chan]=c.value;
    }
  };
  tickHook=[&](int t) {
    std::vector<MState> row(nch);
    // Amiga: note starts and DMA from the register log
    std::map<int,std::vector<int>> amigaLoc; // sys -> first location written per channel (-1: none)
    for (RGWrite& w: ticks[t]) {
      if (e->song.system[w.sys]!=DIV_SYSTEM_AMIGA) continue;
      std::vector<int>& loc=amigaLoc[w.sys];
      if (loc.empty()) loc.resize(4,-1);
      if (w.addr==0x96) {
        for (int k=0; k<4; k++) {
          if (w.val&(1<<k)) amigaOn[w.sys*4+k]=(w.val&0x8000)?true:false;
        }
      } else if (w.addr>=0x200 && w.addr<0x204) {
        if (loc[w.addr-0x200]<0) loc[w.addr-0x200]=w.val;
      }
    }
    for (int i=0; i<nch; i++) {
      MSrc& m=src[i];
      MState& o=row[i];
      if (m.type==DIV_SYSTEM_AMIGA) {
        DivPlatformAmiga* a=(DivPlatformAmiga*)dispatchOf(m.sys);
        DivPlatformAmiga::Channel& c=a->chan[m.ch];
        int sep=e->song.systemFlags[m.sys].getInt("stereoSep",0)&127;
        o.pan=(m.ch==0 || m.ch==3)?(32-(32*sep)/127):(32+(32*sep)/127);
        bool on=amigaOn[m.sys*4+m.ch];
        std::map<int,std::vector<int>>::iterator li=amigaLoc.find(m.sys);
        int loc=(li==amigaLoc.end())?-1:li->second[m.ch];
        if (!on || c.freq<1) {
          o.smp=-1;
        } else {
          o.freq=(double)a->chipClock/(double)c.freq;
          o.vol=MIN(64,MAX(0,c.outVol));
          if (c.useWave) {
            int len=MIN(256,c.audLen*2);
            if (len<2) len=2;
            std::vector<short> w;
            for (int k=0; k<len; k++) w.push_back((short)((signed char)(c.ws.output[k]^0x80))*256);
            o.smp=waveToBank(w);
            if (loc>=0) o.trig=true;
            else if (prev[i].smp!=o.smp) o.trig=true;
            o.off=0;
          } else if (c.sample>=0 && c.sample<e->song.sampleLen) {
            o.smp=sampleToBank(c.sample,true);
            if (loc>=0 && loc!=0x400) {
              o.trig=true;
              o.off=c.audPos&(~1);
            }
            if (prev[i].smp!=o.smp && !o.trig) {
              o.trig=true;
              o.off=0;
            }
          } else {
            o.smp=-1;
          }
        }
      } else if (m.type==DIV_SYSTEM_PCM_DAC) {
        DivPlatformPCMDAC* p=(DivPlatformPCMDAC*)dispatchOf(m.sys);
        DivPlatformPCMDAC::Channel& c=p->chan[m.ch];
        int pl=c.panL, pr=c.panR;
        o.pan=(pl+pr>0)?((64*pr+(pl+pr)/2)/(pl+pr)):32;
        if (c.useWave) {
          if (!warnedWave) logAppend("WARNING: wavetable mode of Generic PCM is not exported");
          warnedWave=true;
          o.smp=-1;
        } else if (c.active && c.sample>=0 && c.sample<e->song.sampleLen) {
          // freq is a 16.16 step per output sample
          o.freq=(double)c.freq*(double)p->chipClock/65536.0;
          int vm=MAX(1,p->volMax);
          o.vol=(MIN(vm,c.vol)*MIN(c.envVol,64))/vm;
          o.smp=sampleToBank(c.sample,false);
          if (m.gch>=0 && cmdTrig[m.gch]) {
            o.trig=true;
            o.off=MAX(0,c.audPos);
          } else if (prev[i].smp!=o.smp) {
            o.trig=true;
            o.off=MAX(0,c.audPos);
          }
          if (o.freq<1) o.smp=-1;
        } else {
          o.smp=-1;
        }
      }
      if (o.smp>=0) bank[o.smp].uses++;
      if (o.smp>=0 && o.trig) bank[o.smp].freqs.push_back(o.freq);
    }
    for (int i=0; i<DIV_MAX_CHANS; i++) {
      cmdTrig[i]=false;
      cmdPos[i]=-1;
    }
    prev=row;
    st.push_back(row);
  };

  std::vector<int> capSys;
  for (MSrc& m: src) {
    if (m.type==DIV_SYSTEM_AMIGA && std::find(capSys.begin(),capSys.end(),m.sys)==capSys.end()) capSys.push_back(m.sys);
  }
  bool ok=capture(capSys);
  e->rgCmdHook=nullptr;
  tickHook=nullptr;
  if (!ok) {
    fail("aborted");
    return;
  }
  if (st.size()<ticks.size()) {
    fail("internal error: missing ticks");
    return;
  }
  progress[0].amount=0.5f;
  // too many waves (wavetable synths make a new one on every change): merge the least used ones into
  // the closest of the most used ones of the same length
  if ((int)bank.size()>sp.maxSamples) {
    int nWave=0;
    for (MSmp& m: bank) if (m.isWave) nWave++;
    int budget=sp.maxSamples-((int)bank.size()-nWave);
    if (budget>=1 && nWave>budget) {
      std::vector<int> waves;
      for (int i=0; i<(int)bank.size(); i++) if (bank[i].isWave) waves.push_back(i);
      std::sort(waves.begin(),waves.end(),[&](int a, int b) { return bank[a].uses>bank[b].uses; });
      std::vector<int> keep(waves.begin(),waves.begin()+budget);
      std::vector<int> remap(bank.size(),-1);
      for (int i=0; i<(int)bank.size(); i++) remap[i]=i;
      for (size_t k=budget; k<waves.size(); k++) {
        int a=waves[k];
        double best=1e300;
        int bi=-1;
        for (int c: keep) {
          if (bank[c].data.size()!=bank[a].data.size()) continue;
          double d=0;
          for (size_t j=0; j<bank[a].data.size(); j++) {
            double x=(double)bank[a].data[j]-(double)bank[c].data[j];
            d+=x*x;
          }
          if (d<best) {
            best=d;
            bi=c;
          }
        }
        if (bi<0) bi=keep[0];
        remap[a]=bi;
      }
      // renumber
      std::vector<int> newIdx(bank.size(),-1);
      std::vector<MSmp> nb;
      for (int i=0; i<(int)bank.size(); i++) {
        if (remap[i]==i) {
          newIdx[i]=nb.size();
          nb.push_back(bank[i]);
        }
      }
      for (int i=0; i<(int)bank.size(); i++) {
        if (remap[i]!=i) {
          MSmp& d=nb[newIdx[remap[i]]];
          d.freqs.insert(d.freqs.end(),bank[i].freqs.begin(),bank[i].freqs.end());
        }
      }
      for (std::vector<MState>& row: st) {
        for (MState& o: row) {
          if (o.smp>=0) o.smp=newIdx[remap[o.smp]];
        }
      }
      logAppendf("WARNING: %d different waves were merged into %d (%s supports up to %d samples)",nWave,budget,sp.name,sp.maxSamples);
      bank.swap(nb);
    }
  }
  // MOD: samples must fit 128KB and the 3 octaves of ProTracker: resample them an octave at a time
  if (fmt==RG_FMT_MOD) {
    for (size_t b=0; b<bank.size(); b++) {
      MSmp& m=bank[b];
      std::vector<double> fs=m.freqs;
      std::sort(fs.begin(),fs.end());
      double med=fs.empty()?11745.0:fs[fs.size()/2];
      int k=(int)round(log2(med/11745.0));
      while (((double)m.data.size()/pow(2.0,k))>131070.0) k++;
      if (k>4) k=4;
      if (k<-3) k=-3;
      if (k==0) continue;
      double r=pow(2.0,k);
      size_t nl=(size_t)ceil(m.data.size()/r);
      std::vector<short> nd(nl);
      for (size_t i=0; i<nl; i++) {
        if (k>0) {
          // average r source frames
          double acc=0;
          int cnt=0;
          for (int j=0; j<(int)r; j++) {
            size_t si=(size_t)(i*r)+j;
            if (si<m.data.size()) {
              acc+=m.data[si];
              cnt++;
            }
          }
          nd[i]=(short)(cnt?acc/cnt:0);
        } else {
          double x=i*r;
          size_t i0=(size_t)x;
          double fr=x-i0;
          double a=m.data[MIN(i0,m.data.size()-1)], c=m.data[MIN(i0+1,m.data.size()-1)];
          nd[i]=(short)(a+(c-a)*fr);
        }
      }
      m.data.swap(nd);
      m.loopStart=(int)(m.loopStart/r);
      m.loopEnd=MIN((int)(m.loopEnd/r),(int)m.data.size());
      m.scale=r;
      for (double& f: m.freqs) f/=r;
      logAppendf("sample %d resampled by %g to fit the MOD format",(int)b+1,1.0/r);
    }
  }
  if (fmt==RG_FMT_IT && bank.size()>99) logAppendf("WARNING: %d samples: more than Impulse Tracker itself supports (99); OpenMPT and other players are fine",(int)bank.size());
  if ((int)bank.size()>sp.maxSamples) {
    fail(fmt::sprintf(_("the song uses %d different samples (and waves), but %s supports up to %d"),(int)bank.size(),sp.name,sp.maxSamples));
    return;
  }
  if (bank.empty()) {
    fail(_("the song plays no samples"));
    return;
  }
  int rows=(int)st.size();

  // speed and tempo: one row per tick. speed 2 lets regular slides happen in the middle of the row.
  int speed=2;
  double tempoD=tickRate*2.5*speed;
  if (tempoD>sp.maxTempo+0.5) {
    speed=1;
    tempoD=tickRate*2.5;
  }
  if (tempoD>sp.maxTempo+0.5) {
    fail(fmt::sprintf(_("the song runs at %.2f ticks per second, too fast for %s (up to %.1f)%s"),tickRate,sp.name,sp.maxTempo/2.5,(fmt==RG_FMT_MPTM)?"":_(".\nexport it as MPTM, which goes up to 400 ticks per second.")));
    return;
  }
  if (tempoD<32) {
    fail(fmt::sprintf(_("the song runs at %.2f ticks per second, too slow for a module (at least 12.8)"),tickRate));
    return;
  }
  int tempo=(int)round(tempoD);
  int tempoFrac=0;
  if (fmt==RG_FMT_MPTM) {
    tempo=(int)floor(tempoD);
    tempoFrac=(int)round((tempoD-tempo)*10000.0);
    if (tempoFrac>=10000) {
      tempo++;
      tempoFrac=0;
    }
  } else if (fabs(tempo-tempoD)/tempoD>0.002) {
    logAppendf("WARNING: %.2f ticks per second become tempo %d (%.2f%% off)",tickRate,tempo,100.0*(tempo-tempoD)/tempoD);
  }
  logAppendf("speed %d, tempo %d%s",speed,tempo,tempoFrac?fmt::sprintf(".%04d",tempoFrac).c_str():"");

  // pitch model. units: linear formats use 1/64 semitone; period formats use minus the period.
  auto targetUnits=[&](double freq) -> double {
    if (freq<1) freq=1;
    if (fmt==RG_FMT_MOD) return -MOD_CLOCK/freq;
    if (fmt==RG_FMT_S3M) return -S3M_CLOCK/freq;
    return 768.0*log2(freq/8363.0);
  };

  // tuning of each sample: the reference rate keeps the note starts close to whole notes
  for (size_t b=0; b<bank.size(); b++) {
    MSmp& m=bank[b];
    std::vector<double> semis;
    double base=(fmt==RG_FMT_MOD)?(MOD_CLOCK/428.0):8363.0;
    for (double f: m.freqs) if (f>0) semis.push_back(12.0*log2(f/base));
    double frac=0, med=0;
    if (!semis.empty()) {
      double sx=0, sy=0;
      for (double s: semis) {
        sx+=cos(2*M_PI*s);
        sy+=sin(2*M_PI*s);
      }
      frac=atan2(sy,sx)/(2*M_PI);
      std::vector<double> sorted=semis;
      std::sort(sorted.begin(),sorted.end());
      med=sorted[sorted.size()/2];
    }
    double refSemis=frac+round(med-frac);
    if (fmt==RG_FMT_MOD) {
      // MOD: middle of the 3 octaves (F#-2) must sit near the median; finetune in 1/8 semitone
      double ft=round(frac*8.0);
      int fine=(int)ft;
      while (fine>7) fine-=8;
      while (fine<-8) fine+=8;
      m.fine=fine;
      m.ref=0;
    } else if (fmt==RG_FMT_XM) {
      double q=round(refSemis*128.0)/128.0;
      m.rel=(int)floor(q+0.5);
      m.fine=(int)round((q-m.rel)*128.0);
      if (m.fine>127) m.fine=127;
      if (m.fine<-128) m.fine=-128;
      if (m.rel>95) m.rel=95;
      if (m.rel<-96) m.rel=-96;
    } else {
      double r=8363.0*pow(2.0,refSemis/12.0);
      while (r>9999999) r/=2;
      while (r<256) r*=2;
      m.c5=(int)round(r);
    }
  }

  // pitch (in units) of note index n of sample b
  auto noteUnits=[&](int b, int n) -> double {
    const MSmp& m=bank[b];
    switch (fmt) {
      case RG_FMT_MOD: {
        // finetune shifts the period by 1/8 semitone steps
        double per=ptPeriods[n]*pow(2.0,-(double)m.fine/96.0);
        return -round(per);
      }
      case RG_FMT_S3M: {
        // C-4 (index 48) plays at the C2 speed
        double f=m.c5*pow(2.0,(n-48)/12.0);
        return -round(S3M_CLOCK/f);
      }
      case RG_FMT_XM:
        // C-4 (index 48) plays at 8363Hz, shifted by the relative note and finetune
        return 64.0*(n-48+m.rel)+m.fine/2.0;
      default:
        // IT: C-5 (index 60) plays at C5Speed
        return 768.0*log2(m.c5/8363.0)+64.0*(n-60);
    }
  };
  auto bestNote=[&](int b, double u) -> int {
    int best=0;
    double bd=1e30;
    for (int n=0; n<sp.maxNote; n++) {
      double d=fabs(noteUnits(b,n)-u);
      if (fmt==RG_FMT_MOD || fmt==RG_FMT_S3M) d=fabs(log2(noteUnits(b,n)/u));
      if (d<bd) {
        bd=d;
        best=n;
      }
    }
    return best;
  };
  // slide units per step of each kind
  int xfUnit=sp.hasExtraFine?1:0;
  int fUnit=(fmt==RG_FMT_MOD)?1:4;
  int rUnit=(fmt==RG_FMT_MOD)?1:4;

  // channel panning of the first row (IT, MPTM, S3M header)
  std::vector<int> chPan(nch,32);
  for (int c=0; c<nch; c++) {
    for (int t=0; t<rows; t++) {
      if (st[t][c].smp>=0) {
        chPan[c]=st[t][c].pan;
        break;
      }
    }
  }

  // build the rows
  std::vector<Cell> grid((size_t)rows*nch);
  int outOfRange=0, cutOffsets=0, lateFx=0;
  for (int c=0; c<nch; c++) {
    bool playing=false;
    int cs=-1, cv=-1, cp=-1;
    if (fmt==RG_FMT_IT || fmt==RG_FMT_MPTM || fmt==RG_FMT_S3M) cp=chPan[c];
    else if (fmt==RG_FMT_MOD) cp=((c&3)==0 || (c&3)==3)?0:64;
    else cp=32;
    double cu=0, pos=0;
    for (int t=0; t<rows; t++) {
      MState& s=st[t][c];
      Cell& o=grid[(size_t)t*nch+c];
      bool wantPan=false;
      if (s.smp<0) {
        if (playing) {
          o.note=NOTE_CUT;
          playing=false;
        }
        continue;
      }
      double sfreq=s.freq/bank[s.smp].scale;
      double tu=targetUnits(sfreq);
      bool trig=s.trig || !playing || s.smp!=cs;
      int trigOff=s.trig?(int)(s.off/bank[s.smp].scale):(int)pos;
      if (!s.trig && trig && playing && s.smp!=cs) trigOff=0;
      if (trig) {
        int n=bestNote(s.smp,tu);
        double nu=noteUnits(s.smp,n);
        if (fmt==RG_FMT_MOD || fmt==RG_FMT_S3M) {
          if (fabs(log2(nu/tu))>0.06) outOfRange++;
        } else if (fabs(nu-tu)>64) {
          outOfRange++;
        }
        o.note=n;
        o.ins=s.smp+1;
        cs=s.smp;
        cu=nu;
        if (fmt==RG_FMT_XM) cp=32; // the note brings the sample panning (center)
        pos=trigOff;
        playing=true;
        if (fmt==RG_FMT_MOD) {
          // MOD: the note sets the default volume (64)
          cv=64;
        } else {
          o.vtype=1;
          o.vval=s.vol;
          cv=s.vol;
        }
        if (trigOff>=256) {
          int ov=trigOff>>8;
          if (ov>sp.maxOffset) {
            ov=sp.maxOffset;
            cutOffsets++;
          }
          o.fx=FX_OFFSET;
          o.fv=ov;
        }
      }
      // volume
      if (s.vol!=cv) {
        if (sp.hasVolCol) {
          o.vtype=1;
          o.vval=s.vol;
          cv=s.vol;
        } else if (o.fx==FX_NONE) {
          o.fx=FX_VOL;
          o.fv=s.vol;
          cv=s.vol;
        }
      }
      // pitch
      double d=tu-cu;
      if (o.fx==FX_NONE && d!=0) {
        double ad=fabs(d);
        int sg=(d>0)?1:-1;
        if (xfUnit && ad>=0.5 && ad<=15.5) {
          int x=(int)round(ad);
          if (x>15) x=15;
          if (x>0) {
            o.fx=FX_SLIDE_XF;
            o.fv=sg*x;
            cu+=sg*x*xfUnit;
          }
        } else if (ad>=fUnit*0.5 && (ad<=fUnit*15.5 || speed<2)) {
          int x=(int)round(ad/fUnit);
          if (x>15) x=15;
          if (x>0) {
            o.fx=FX_SLIDE_F;
            o.fv=sg*x;
            cu+=sg*x*fUnit;
          }
        } else if (speed>=2 && ad>fUnit*15.5) {
          int x=(int)round(ad/(rUnit*(speed-1)));
          if (x>sp.maxRegular) x=sp.maxRegular;
          if (x>0) {
            o.fx=FX_SLIDE_R;
            o.fv=sg*x;
            cu+=sg*x*rUnit*(speed-1);
          }
        }
      } else if (d!=0 && fabs(d)>fUnit*2) {
        lateFx++;
      }
      // panning
      if (s.pan!=cp) wantPan=true;
      if (wantPan) {
        if (sp.hasVolCol && o.vtype==0 && fmt!=RG_FMT_S3M) {
          o.vtype=2;
          o.vval=s.pan;
          cp=s.pan;
        } else if (o.fx==FX_NONE) {
          o.fx=FX_PAN;
          o.fv=s.pan;
          cp=s.pan;
        }
      }
      // where the sample is (for restarts)
      pos+=sfreq/tickRate;
      const MSmp& m=bank[cs];
      if (m.loopType && pos>=m.loopEnd && m.loopEnd>m.loopStart) {
        pos=m.loopStart+fmod(pos-m.loopStart,(double)(m.loopEnd-m.loopStart));
      }
    }
  }
  if (outOfRange) logAppendf("WARNING: %d notes are outside of the %s note range",outOfRange,sp.name);
  if (cutOffsets) logAppendf("WARNING: %d sample offsets are beyond the reach of the offset effect",cutOffsets);
  if (lateFx) logAppendf("note: %d pitch changes had to wait for a free effect column",lateFx);
  progress[0].amount=0.7f;

  // patterns: split at the loop point, then in pieces of the biggest pattern size
  struct Chunk {
    int start, len;
  };
  std::vector<Chunk> chunks;
  int lp=(loopTick>0 && loopTick<rows)?loopTick:-1;
  int loopChunk=0;
  {
    int t=0;
    while (t<rows) {
      if (t==lp) loopChunk=chunks.size();
      int end=t+sp.maxRows;
      if (lp>t && lp<end) end=lp;
      if (end>rows) end=rows;
      Chunk ch;
      ch.start=t;
      ch.len=end-t;
      chunks.push_back(ch);
      t=end;
    }
  }
  bool looping=(loopTick>=0);
  if (loopTick==0) loopChunk=0;
  // control effects (pattern break for short fixed patterns, jump at the end)
  int ctlCh=-1;
  auto needCtl=[&](int t, int kind, int val) {
    // find a free effect slot on row t
    for (int c=0; c<nch; c++) {
      Cell& o=grid[(size_t)t*nch+c];
      if (o.fx==FX_NONE) {
        o.fx=kind;
        o.fv=val;
        return;
      }
    }
    if (fmt!=RG_FMT_MOD && nch<sp.maxChans) {
      if (ctlCh<0) {
        // add a channel just for these effects
        std::vector<Cell> g2((size_t)rows*(nch+1));
        for (int r=0; r<rows; r++) {
          for (int c=0; c<nch; c++) g2[(size_t)r*(nch+1)+c]=grid[(size_t)r*nch+c];
        }
        grid.swap(g2);
        nch++;
        ctlCh=nch-1;
        chPan.push_back(32);
      }
      Cell& o=grid[(size_t)t*nch+ctlCh];
      o.fx=kind;
      o.fv=val;
      return;
    }
    // MOD: take over the effect of the last channel
    Cell& o=grid[(size_t)t*nch+nch-1];
    o.fx=kind;
    o.fv=val;
    logAppend("note: a pitch or volume change was replaced by a jump effect");
  };
  for (size_t i=0; i<chunks.size(); i++) {
    int last=chunks[i].start+chunks[i].len-1;
    bool isLast=(i+1==chunks.size());
    if (isLast && looping && !sp.hasRestart) {
      needCtl(last,FX_JUMP,-1-(int)loopChunk); // fixed after the order list is known
    } else if (sp.fixedRows && chunks[i].len<sp.fixedRows) {
      needCtl(last,FX_BREAK,0);
    }
  }
  if (sp.fixedRows) {
    for (Chunk& ch: chunks) {
      if (ch.len<sp.fixedRows) ch.len=sp.fixedRows; // rows after the break are empty and never play
    }
  }
  // dedupe
  std::vector<std::vector<Cell>> pats;
  std::vector<int> patLen;
  std::vector<int> order;
  std::map<std::vector<Cell>,int> patIndex;
  int loopOrder=0;
  for (size_t i=0; i<chunks.size(); i++) {
    std::vector<Cell> p((size_t)chunks[i].len*nch);
    for (int r=0; r<chunks[i].len; r++) {
      int t=chunks[i].start+r;
      if (t>=rows) continue;
      for (int c=0; c<nch; c++) p[(size_t)r*nch+c]=grid[(size_t)t*nch+c];
    }
    if ((int)i==loopChunk) loopOrder=order.size();
    std::map<std::vector<Cell>,int>::iterator it=patIndex.find(p);
    if (it!=patIndex.end()) {
      order.push_back(it->second);
    } else {
      int idx=pats.size();
      patIndex[p]=idx;
      pats.push_back(p);
      patLen.push_back(chunks[i].len);
      order.push_back(idx);
    }
  }
  // the jump target
  for (std::vector<Cell>& p: pats) {
    for (Cell& o: p) {
      if (o.fx==FX_JUMP && o.fv<0) o.fv=loopOrder;
    }
  }
  logAppendf("%d rows in %d patterns, %d orders",rows,(int)pats.size(),(int)order.size());
  if ((int)order.size()>sp.maxOrders || (int)pats.size()>sp.maxPatterns) {
    fail(fmt::sprintf(_("the song is too long for %s: it needs %d patterns and %d orders (up to %d and %d).\nexport it as XM, IT or MPTM, which have bigger patterns."),sp.name,(int)pats.size(),(int)order.size(),sp.maxPatterns,sp.maxOrders));
    return;
  }

  SafeWriter* w=new SafeWriter;
  w->init();
  String songName=e->song.name;
  auto putName=[&](const String& s, int len) {
    for (int i=0; i<len; i++) w->writeC(i<(int)s.size()?s[i]:0);
  };
  auto clampVol=[](int v) { return MIN(64,MAX(0,v)); };

  if (fmt==RG_FMT_IT || fmt==RG_FMT_MPTM) {
    bool mptm=(fmt==RG_FMT_MPTM);
    int nsmp=bank.size(), npat=pats.size(), nord=order.size()+1;
    w->write("IMPM",4);
    putName(songName,26);
    w->writeS(0x1004); // pattern highlight
    w->writeS(nord);
    w->writeS(0);
    w->writeS(nsmp);
    w->writeS(npat);
    w->writeS(mptm?0x0891:0x0214);
    w->writeS(mptm?0x0888:0x0214);
    w->writeS(1|8); // stereo, linear slides, samples only
    w->writeS(0);
    w->writeC(128); // global volume
    w->writeC(48); // mix volume
    w->writeC(speed);
    w->writeC(MIN(255,tempo));
    w->writeC(128); // separation
    w->writeC(0);
    w->writeS(0); // message
    w->writeI(0);
    w->writeI(0);
    for (int c=0; c<64; c++) w->writeC(c<nch?chPan[c]:(32|128));
    for (int c=0; c<64; c++) w->writeC(64);
    for (int o: order) w->writeC(o);
    w->writeC(255);
    size_t smpPtr=w->tell();
    for (int i=0; i<nsmp; i++) w->writeI(0);
    size_t patPtr=w->tell();
    for (int i=0; i<npat; i++) w->writeI(0);
    // sample headers
    std::vector<size_t> dataPtr(nsmp);
    for (int i=0; i<nsmp; i++) {
      MSmp& m=bank[i];
      size_t at=w->tell();
      w->seek(smpPtr+4*i,SEEK_SET);
      w->writeI(at);
      w->seek(at,SEEK_SET);
      w->write("IMPS",4);
      putName("",12);
      w->writeC(0);
      w->writeC(64); // global volume
      unsigned char flg=1;
      if (m.bits16) flg|=2;
      if (m.loopType) flg|=0x10;
      if (m.loopType==2) flg|=0x40;
      w->writeC(flg);
      w->writeC(64); // default volume
      putName(m.name,26);
      w->writeC(1); // signed
      w->writeC(32); // default pan (off)
      w->writeI(m.data.size());
      w->writeI(m.loopType?m.loopStart:0);
      w->writeI(m.loopType?m.loopEnd:0);
      w->writeI(m.c5);
      w->writeI(0);
      w->writeI(0);
      dataPtr[i]=w->tell();
      w->writeI(0);
      w->writeC(0);
      w->writeC(0);
      w->writeC(0);
      w->writeC(0);
    }
    // patterns
    for (int i=0; i<npat; i++) {
      size_t at=w->tell();
      w->seek(patPtr+4*i,SEEK_SET);
      w->writeI(at);
      w->seek(at,SEEK_SET);
      std::vector<unsigned char> pd;
      for (int r=0; r<patLen[i]; r++) {
        for (int c=0; c<nch; c++) {
          const Cell& o=pats[i][(size_t)r*nch+c];
          unsigned char mask=0;
          if (o.note!=NOTE_NONE) mask|=1;
          if (o.ins) mask|=2;
          if (o.vtype) mask|=4;
          int cmd=0, par=0;
          switch (o.fx) {
            case FX_OFFSET: cmd=15; par=o.fv; break;
            case FX_PAN: cmd=24; par=MIN(255,o.fv*4); break;
            case FX_SLIDE_XF: cmd=(o.fv>0)?6:5; par=0xe0|abs(o.fv); break;
            case FX_SLIDE_F: cmd=(o.fv>0)?6:5; par=0xf0|abs(o.fv); break;
            case FX_SLIDE_R: cmd=(o.fv>0)?6:5; par=abs(o.fv); break;
            case FX_JUMP: cmd=2; par=o.fv; break;
            case FX_BREAK: cmd=3; par=o.fv; break;
            case FX_VOL: cmd=0; break;
          }
          if (cmd) mask|=8;
          if (!mask) continue;
          pd.push_back((c+1)|0x80);
          pd.push_back(mask);
          if (mask&1) pd.push_back(o.note==NOTE_CUT?254:o.note);
          if (mask&2) pd.push_back(o.ins);
          if (mask&4) pd.push_back(o.vtype==1?clampVol(o.vval):(128+clampVol(o.vval)));
          if (mask&8) {
            pd.push_back(cmd);
            pd.push_back(par);
          }
        }
        pd.push_back(0);
      }
      w->writeS(pd.size());
      w->writeS(patLen[i]);
      w->writeI(0);
      w->write(pd.data(),pd.size());
    }
    // sample data
    for (int i=0; i<nsmp; i++) {
      MSmp& m=bank[i];
      size_t at=w->tell();
      w->seek(dataPtr[i],SEEK_SET);
      w->writeI(at);
      w->seek(at,SEEK_SET);
      for (short v: m.data) {
        if (m.bits16) {
          w->writeS(v);
        } else {
          w->writeC((signed char)(v>>8));
        }
      }
    }
    // OpenMPT song extensions: tempo beyond 255 and fractional tempo
    if (mptm) {
      w->write("STPM",4);
      if (tempo>255) {
        w->write("..TD",4);
        w->writeS(4);
        w->writeI(tempo);
      }
      if (tempoFrac) {
        w->write("DTFR",4);
        w->writeS(4);
        w->writeI(tempoFrac);
      }
      // empty MPTM data block ("228" serialization with no items)
      size_t mptStart=w->tell();
      static const unsigned char ssb[31]={
        0x32,0x32,0x38,0x04,0x6d,0x70,0x74,0x6d,0x1f,0x08,0x00,0x00,0x00,0x00,0x00,0x00,
        0x00,0x00,0xc8,0x04,0x01,0x01,0x00,0x7f,0x00,0x00,0x00,0x00,0x00,0x00,0x00
      };
      w->write(ssb,31);
      w->writeI(mptStart);
    }
  } else if (fmt==RG_FMT_XM) {
    int nchXM=nch+(nch&1);
    w->write("Extended Module: ",17);
    putName(songName,20);
    w->writeC(0x1a);
    putName("Registro Gamer",20);
    w->writeS(0x0104);
    w->writeI(276);
    w->writeS(order.size());
    w->writeS(looping?loopOrder:0);
    w->writeS(nchXM);
    w->writeS(pats.size());
    w->writeS(bank.size());
    w->writeS(1); // linear frequencies
    w->writeS(speed);
    w->writeS(tempo);
    for (int i=0; i<256; i++) w->writeC(i<(int)order.size()?order[i]:0);
    for (size_t i=0; i<pats.size(); i++) {
      std::vector<unsigned char> pd;
      for (int r=0; r<patLen[i]; r++) {
        for (int c=0; c<nchXM; c++) {
          if (c>=nch) {
            pd.push_back(0x80);
            continue;
          }
          const Cell& o=pats[i][(size_t)r*nch+c];
          int note=0, ins=o.ins, vol=0, fx=-1, par=0;
          if (o.note==NOTE_CUT) note=97;
          else if (o.note>=0) note=o.note+1;
          if (o.vtype==1) vol=0x10+clampVol(o.vval);
          else if (o.vtype==2) vol=0xc0+MIN(15,(clampVol(o.vval)*15+32)/64);
          switch (o.fx) {
            case FX_OFFSET: fx=9; par=o.fv; break;
            case FX_PAN: fx=8; par=MIN(255,o.fv*4); break;
            case FX_SLIDE_XF: fx=33; par=((o.fv>0)?0x10:0x20)|abs(o.fv); break;
            case FX_SLIDE_F: fx=14; par=((o.fv>0)?0x10:0x20)|abs(o.fv); break;
            case FX_SLIDE_R: fx=(o.fv>0)?1:2; par=abs(o.fv); break;
            case FX_JUMP: fx=11; par=o.fv; break;
            case FX_BREAK: fx=13; par=o.fv; break;
          }
          unsigned char mask=0x80;
          if (note) mask|=1;
          if (ins) mask|=2;
          if (vol) mask|=4;
          if (fx>=0) mask|=8|16;
          pd.push_back(mask);
          if (note) pd.push_back(note);
          if (ins) pd.push_back(ins);
          if (vol) pd.push_back(vol);
          if (fx>=0) {
            pd.push_back(fx);
            pd.push_back(par);
          }
        }
      }
      w->writeI(9);
      w->writeC(0);
      w->writeS(patLen[i]);
      w->writeS(pd.size());
      w->write(pd.data(),pd.size());
    }
    for (size_t i=0; i<bank.size(); i++) {
      MSmp& m=bank[i];
      w->writeI(263);
      putName(m.name,22);
      w->writeC(0);
      w->writeS(1);
      w->writeI(40);
      for (int k=0; k<96; k++) w->writeC(0);
      for (int k=0; k<96; k++) w->writeC(0); // envelopes
      for (int k=0; k<14; k++) w->writeC(0); // envelope settings, vibrato
      w->writeS(0); // fadeout
      for (int k=0; k<22; k++) w->writeC(0);
      int bytes=m.bits16?2:1;
      w->writeI(m.data.size()*bytes);
      w->writeI(m.loopType?m.loopStart*bytes:0);
      w->writeI(m.loopType?(m.loopEnd-m.loopStart)*bytes:0);
      w->writeC(64);
      w->writeC((signed char)m.fine);
      w->writeC((m.loopType&3)|(m.bits16?0x10:0));
      w->writeC(128);
      w->writeC((signed char)m.rel);
      w->writeC(0);
      putName(m.name,22);
      int last=0;
      for (short v: m.data) {
        if (m.bits16) {
          w->writeS((short)(v-last));
          last=v;
        } else {
          int b=v>>8;
          w->writeC((signed char)(b-last));
          last=b;
        }
      }
    }
  } else if (fmt==RG_FMT_S3M) {
    int nsmp=bank.size(), npat=pats.size(), nord=order.size();
    if (nord&1) nord++;
    putName(songName,28);
    w->writeC(0x1a);
    w->writeC(16);
    w->writeS(0);
    w->writeS(nord);
    w->writeS(nsmp);
    w->writeS(npat);
    w->writeS(0); // flags
    w->writeS(0x1320); // made with (ST 3.20)
    w->writeS(2); // unsigned samples
    w->write("SCRM",4);
    w->writeC(64); // global volume
    w->writeC(speed);
    w->writeC(tempo);
    w->writeC(0x80|48); // stereo, master volume
    w->writeC(0);
    w->writeC(252); // panning table present
    for (int k=0; k<10; k++) w->writeC(0);
    for (int c=0; c<32; c++) {
      if (c<nch) {
        w->writeC((chPan[c]<32)?(c&7):(8+(c&7)));
      } else {
        w->writeC(255);
      }
    }
    for (int i=0; i<nord; i++) w->writeC(i<(int)order.size()?order[i]:255);
    size_t smpPtr=w->tell();
    for (int i=0; i<nsmp; i++) w->writeS(0);
    size_t patPtr=w->tell();
    for (int i=0; i<npat; i++) w->writeS(0);
    for (int c=0; c<32; c++) w->writeC(c<nch?(0x20|MIN(15,(chPan[c]*15+32)/64)):0);
    auto align16=[&]() {
      while (w->tell()&15) w->writeC(0);
    };
    std::vector<size_t> dataPtr(nsmp);
    for (int i=0; i<nsmp; i++) {
      MSmp& m=bank[i];
      align16();
      size_t at=w->tell();
      w->seek(smpPtr+2*i,SEEK_SET);
      w->writeS(at>>4);
      w->seek(at,SEEK_SET);
      w->writeC(1);
      putName("",12);
      dataPtr[i]=w->tell();
      w->writeC(0);
      w->writeS(0);
      w->writeI(m.data.size());
      w->writeI(m.loopType?m.loopStart:0);
      w->writeI(m.loopType?m.loopEnd:0);
      w->writeC(64);
      w->writeC(0);
      w->writeC(0);
      w->writeC((m.loopType?1:0)|(m.bits16?4:0));
      w->writeI(m.c5);
      for (int k=0; k<12; k++) w->writeC(0);
      putName(m.name,28);
      w->write("SCRS",4);
    }
    for (int i=0; i<npat; i++) {
      align16();
      size_t at=w->tell();
      w->seek(patPtr+2*i,SEEK_SET);
      w->writeS(at>>4);
      w->seek(at,SEEK_SET);
      std::vector<unsigned char> pd;
      for (int r=0; r<64; r++) {
        for (int c=0; c<nch; c++) {
          const Cell& o=pats[i][(size_t)r*nch+c];
          int note=-1, cmd=0, par=0;
          if (o.note==NOTE_CUT) note=254;
          else if (o.note>=0) note=((o.note/12)<<4)|(o.note%12);
          switch (o.fx) {
            case FX_OFFSET: cmd=15; par=o.fv; break;
            case FX_PAN: cmd=19; par=0x80|MIN(15,(o.fv*15+32)/64); break;
            case FX_SLIDE_XF: cmd=(o.fv>0)?6:5; par=0xe0|abs(o.fv); break;
            case FX_SLIDE_F: cmd=(o.fv>0)?6:5; par=0xf0|abs(o.fv); break;
            case FX_SLIDE_R: cmd=(o.fv>0)?6:5; par=abs(o.fv); break;
            case FX_JUMP: cmd=2; par=o.fv; break;
            case FX_BREAK: cmd=3; par=o.fv; break;
          }
          unsigned char what=0;
          if (note>=0 || o.ins) what|=0x20;
          if (o.vtype==1) what|=0x40;
          if (cmd) what|=0x80;
          if (!what) continue;
          pd.push_back(what|c);
          if (what&0x20) {
            pd.push_back(note>=0?note:255);
            pd.push_back(o.ins);
          }
          if (what&0x40) pd.push_back(clampVol(o.vval));
          if (what&0x80) {
            pd.push_back(cmd);
            pd.push_back(par);
          }
        }
        pd.push_back(0);
      }
      w->writeS(pd.size()+2);
      w->write(pd.data(),pd.size());
    }
    for (int i=0; i<nsmp; i++) {
      MSmp& m=bank[i];
      align16();
      size_t at=w->tell();
      w->seek(dataPtr[i],SEEK_SET);
      w->writeC((at>>20)&0xff);
      w->writeS((at>>4)&0xffff);
      w->seek(at,SEEK_SET);
      for (short v: m.data) {
        if (m.bits16) {
          w->writeS((unsigned short)(v+32768));
        } else {
          w->writeC((unsigned char)((v>>8)+128));
        }
      }
    }
  } else {
    // MOD
    if (order.size()>128) {
      fail("internal error: too many orders");
      delete w;
      return;
    }
    putName(songName,20);
    for (int i=0; i<31; i++) {
      if (i<(int)bank.size()) {
        MSmp& m=bank[i];
        int len=MIN((int)m.data.size(),131070)&(~1);
        if (len<(int)m.data.size()) logAppendf("WARNING: sample %d is longer than 128KB and was cut",i+1);
        putName(m.name,22);
        w->writeS_BE(len/2);
        w->writeC(m.fine&15);
        w->writeC(64);
        if (m.loopType && m.loopEnd>m.loopStart) {
          int ls=MIN(m.loopStart,len)/2;
          int ll=(MIN(m.loopEnd,len)/2)-ls;
          if (ll<1) ll=1;
          w->writeS_BE(ls);
          w->writeS_BE(ll);
        } else {
          w->writeS_BE(0);
          w->writeS_BE(1);
        }
      } else {
        putName("",22);
        w->writeS_BE(0);
        w->writeC(0);
        w->writeC(0);
        w->writeS_BE(0);
        w->writeS_BE(1);
      }
    }
    w->writeC(order.size());
    w->writeC(127);
    for (int i=0; i<128; i++) w->writeC(i<(int)order.size()?order[i]:0);
    if (nch==4) {
      w->write("M.K.",4);
    } else if (nch<10) {
      w->writeC('0'+nch);
      w->write("CHN",3);
    } else {
      w->writeC('0'+nch/10);
      w->writeC('0'+nch%10);
      w->write("CH",2);
    }
    for (size_t i=0; i<pats.size(); i++) {
      for (int r=0; r<64; r++) {
        for (int c=0; c<nch; c++) {
          const Cell& o=pats[i][(size_t)r*nch+c];
          int per=0, cmd=0, par=0;
          if (o.note>=0 && o.ins) {
            per=ptPeriods[o.note];
          }
          switch (o.fx) {
            case FX_OFFSET: cmd=9; par=o.fv; break;
            case FX_PAN: cmd=8; par=MIN(255,o.fv*4); break;
            case FX_SLIDE_F: cmd=14; par=((o.fv>0)?0x10:0x20)|abs(o.fv); break;
            case FX_SLIDE_R: cmd=(o.fv>0)?1:2; par=abs(o.fv); break;
            case FX_VOL: cmd=12; par=o.fv; break;
            case FX_JUMP: cmd=11; par=o.fv; break;
            case FX_BREAK: cmd=13; par=0; break;
          }
          if (o.note==NOTE_CUT && cmd==0) {
            cmd=12;
            par=0;
          }
          int ins=o.ins;
          w->writeC((ins&0xf0)|((per>>8)&15));
          w->writeC(per&0xff);
          w->writeC(((ins&15)<<4)|cmd);
          w->writeC(par);
        }
      }
    }
    for (int i=0; i<(int)bank.size() && i<31; i++) {
      MSmp& m=bank[i];
      int len=MIN((int)m.data.size(),131070)&(~1);
      for (int k=0; k<len; k++) w->writeC((signed char)(m.data[k]>>8));
    }
  }

  output.push_back(DivROMExportOutput(String("export")+sp.ext,w));
  progress[0].amount=1.0f;
  logAppend("finished!");
  running=false;
}
