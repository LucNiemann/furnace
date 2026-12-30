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

#include "sms.h"
#include "../engine.h"
#include "../../ta-log.h"
#include <math.h>
#include <algorithm>

#define rWrite(a,v) {if (!skipRegisterWrites) {writes.push(QueuedWrite(a,v)); if (dumpWrites) {addWrite(a,v);}}}

const char* regCheatSheetSN[]={
  "DATA", "0",
  NULL
};

const char* regCheatSheetGG[]={
  "DATA", "0",
  "Stereo", "1",
  NULL
};

const char** DivPlatformSMS::getRegisterSheet() {
  return stereo?regCheatSheetGG:regCheatSheetSN;
}

float DivPlatformSMS::getPostAmp() {
  return 1.5f;
}

void DivPlatformSMS::poolWrite(unsigned short a, unsigned char v) {
  if (a) {
    regPool[9]=v;
  } else {
    if (v>=0x80) {
      regPool[(v>>4)&7]&=~15;
      regPool[(v>>4)&7]|=v&15;
      chanLatch=(v>>5)&3;
    } else {
      regPool[chanLatch<<1]&=15;
      regPool[chanLatch<<1]|=((v&15)<<4);
      regPool[1+(chanLatch<<1)]&=15;
      regPool[1+(chanLatch<<1)]|=v&0xf0;
    }
  }
}

// RG: nível de volume (passos de 2 dB) mais próximo de cada valor de amostra; nos 16 níveis exatos é a tabela do SnoozeTracker
static unsigned char rgDacTable[256];
static bool rgDacTableInit=false;

static void rgInitDacTable() {
  if (rgDacTableInit) return;
  rgDacTable[0]=0;
  for (int i=1; i<256; i++) {
    int v=(int)round(15.0+10.0*log10((double)i/255.0));
    rgDacTable[i]=(v<0)?0:v;
  }
  rgDacTableInit=true;
}

// RG: três canais somados: dos 816 volumes possíveis, o mais próximo de cada valor (por volume da coluna). Fica 3x mais alto
// que um canal só, e com uns 7 bits em vez de 4
static unsigned char rgTriTable[16][256][3];
static bool rgTriTableInit=false;

static void rgInitTriTable() {
  if (rgTriTableInit) return;
  double lv[16];
  lv[0]=0;
  for (int i=1; i<16; i++) lv[i]=pow(10.0,-0.1*(15-i));
  struct Combo { double sum; unsigned char l[3]; };
  std::vector<Combo> all;
  for (int a=0; a<16; a++) for (int b=0; b<=a; b++) for (int c=0; c<=b; c++) {
    Combo x;
    x.sum=lv[a]+lv[b]+lv[c];
    x.l[0]=a; x.l[1]=b; x.l[2]=c;
    all.push_back(x);
  }
  std::sort(all.begin(),all.end(),[](const Combo& a, const Combo& b) { return a.sum<b.sum; });
  for (int v=0; v<16; v++) {
    size_t at=0;
    for (int i=0; i<256; i++) {
      double want=(v==0)?0.0:(3.0*i/255.0*pow(10.0,-0.1*(15-v)));
      while (at+1<all.size() && fabs(all[at+1].sum-want)<=fabs(all[at].sum-want)) at++;
      for (int j=0; j<3; j++) rgTriTable[v][i][j]=all[at].l[j];
    }
  }
  rgTriTableInit=true;
}

// RG: os canais de tom ficam no período 1 (saída parada) e o volume vira o DAC. No de ruído o registro é reescrito antes
// de sair o primeiro 1, então a saída fica parada em 0: isso só soa nos emuladores de saída bipolar (a maioria dos players
// de VGM); no console o canal de ruído fica mudo.
void DivPlatformSMS::rgRunDAC(double runRate, int advance) {
  if (chan[3].dac.on) {
    rgNoiseReset+=advance;
    if (rgNoiseReset>=runRate*1024.0*divider/chipClock) {
      rgNoiseReset=0;
      rgNoiseFlip=!rgNoiseFlip;
      rgDacWrites.push_back((rgNcr && rgNoiseFlip)?0xe6:0xe2);
    }
  }
  for (int i=0; i<4; i++) {
    Channel& c=chan[i];
    if (!c.dac.on || ((i==1 || i==2) && rgTri())) continue;
    c.dac.period+=c.dac.rate*advance;
    int amp=0;
    if (c.dac.wave) {
      if (c.dac.period>=runRate) {
        int steps=(int)(c.dac.period/runRate);
        c.dac.period-=steps*runRate;
        c.dac.pos=(c.dac.pos+steps)&31;
      }
      amp=CLAMP(c.dac.ws.output[c.dac.pos],0,15)*17;
    } else if (c.dac.sample>=0 && c.dac.sample<parent->song.sampleLen) {
      DivSample* s=parent->getSample(c.dac.sample);
      while (c.dac.period>=runRate) {
        c.dac.period-=runRate;
        c.dac.pos++;
        if (s->isLoopable() && c.dac.pos>=s->loopEnd) c.dac.pos=s->loopStart;
        if (c.dac.pos>=(int)s->samples) break;
      }
      if (c.dac.pos<0 || c.dac.pos>=(int)s->samples || s->data8==NULL) {
        c.dac.sample=-1;
      } else {
        amp=((unsigned char)s->data8[c.dac.pos])^0x80;
      }
    }
    if (i==0 && rgTri()) {
      bool on=(c.active && !isMuted[0]);
      for (int j=0; j<3; j++) {
        int out=on?rgTriTable[c.outVol&15][amp][j]:0;
        if (out!=chan[j].dac.out || c.dac.dirty) {
          chan[j].dac.out=out;
          rgDacWrites.push_back(0x90|(j<<5)|(15-out));
        }
      }
      c.dac.dirty=false;
      continue;
    }
    int out=(c.active && !isMuted[i])?MAX(0,(int)rgDacTable[amp]-(15-c.outVol)):0;
    if (out!=c.dac.out || c.dac.dirty) {
      c.dac.out=out;
      c.dac.dirty=false;
      rgDacWrites.push_back(0x90|(i<<5)|(15-out));
    }
  }
}

int DivPlatformSMS::rgDacAdvance(int advance) {
  for (int i=0; i<4; i++) {
    Channel& c=chan[i];
    if (!c.dac.on || ((i==1 || i==2) && rgTri())) continue;
    if (c.dac.dirty) return 1;
    if (c.dac.rate<=0 || (!c.dac.wave && c.dac.sample<0)) continue;
    int remain=(int)ceil((rate-c.dac.period)/c.dac.rate);
    if (remain<advance) advance=remain;
  }
  return (advance<1)?1:advance;
}

void DivPlatformSMS::rgDacStop(int ch) {
  if (!chan[ch].dac.on) return;
  if (ch==0 && rgTri()) {
    // devolve os canais 2 e 3 ao que estavam tocando
    for (int j=1; j<3; j++) {
      if (chan[j].dac.on) {
        rWrite(0,0x81|(j<<5));
        rWrite(0,0);
        chan[j].dac.dirty=true;
      } else {
        chan[j].freqChanged=true;
        if (chan[j].active) chan[j].writeVol=true; else rWrite(0,0x9f|(j<<5));
      }
    }
  }
  chan[ch].dac.on=false;
  chan[ch].dac.sample=-1;
  chan[ch].pitchTable=(ch==3)?(&noisePitchTable):(&tonePitchTable);
  if (ch==3) updateSNMode=true;
}

void DivPlatformSMS::fillStream(std::vector<DivDelayedWrite>& stream, int sRate, size_t len) {
  if (!rgDac) return;
  if (!chan[0].dac.on && !chan[1].dac.on && !chan[2].dac.on && !chan[3].dac.on) return;
  rgDacWrites.clear();
  int order=0x40000000;
  for (size_t i=0; i<len; i++) {
    rgRunDAC(sRate,1);
    for (unsigned char v: rgDacWrites) {
      stream.push_back(DivDelayedWrite(i,order++,0,v));
    }
    rgDacWrites.clear();
  }
}

int DivPlatformSMS::rgDacLevel(unsigned char amp, int vol, int part) {
  rgInitDacTable();
  if (part>=0) {
    rgInitTriTable();
    return rgTriTable[vol&15][amp][part];
  }
  return MAX(0,(int)rgDacTable[amp]-(15-vol));
}

void DivPlatformSMS::rgDacState(int ch, DivSmsDacState& st) {
  // os canais 2 e 3 tocam a parte deles da amostra do canal 1
  bool tri=(ch<3 && rgTri());
  st.part=tri?ch:-1;
  if (tri) ch=0;
  Channel& c=chan[ch];
  st.on=(c.dac.on && c.active && !isMuted[ch] && c.dac.rate>0 && c.outVol>0 && (c.dac.wave || (c.dac.sample>=0 && c.dac.sample<parent->song.sampleLen)));
  st.wave=c.dac.wave;
  st.restart=c.dac.restart;
  st.sample=c.dac.sample;
  st.pos=c.dac.pos;
  st.vol=c.outVol;
  st.frac=c.dac.period;
  st.rate=c.dac.rate;
  if (st.on && st.wave) {
    for (int i=0; i<32; i++) st.out[i]=CLAMP(c.dac.ws.output[i],0,15);
  }
  if (tri) {
    if (st.part==0) rgTriRestart=c.dac.restart;
    st.restart=rgTriRestart;
  }
  c.dac.restart=false;
}

void DivPlatformSMS::rgDacSkip(int runRate, int len) {
  if (!rgDac) return;
  for (int i=0; i<len; i++) rgRunDAC(runRate,1);
  rgDacWrites.clear();
}

DivSamplePos DivPlatformSMS::getSamplePos(int ch) {
  if (ch>=4 || !chan[ch].dac.on || chan[ch].dac.wave) return DivSamplePos();
  return DivSamplePos(chan[ch].dac.sample,chan[ch].dac.pos,(int)chan[ch].dac.rate);
}

void DivPlatformSMS::notifyWaveChange(int wave) {
  for (int i=0; i<4; i++) {
    if (chan[i].dac.on && chan[i].dac.wave && chan[i].dac.waveNum==wave) chan[i].dac.ws.changeWave1(wave);
  }
}

void DivPlatformSMS::acquire_nuked(short** buf, size_t len) {
  int oL=0;
  int oR=0;

  for (int i=0; i<4; i++) {
    oscBuf[i]->begin(len);
  }

  for (size_t h=0; h<len; h++) {
    if (rgDac && writes.empty()) {
      rgRunDAC(rate,1);
      for (unsigned char v: rgDacWrites) writes.push(QueuedWrite(0,v));
      rgDacWrites.clear();
    }
    if (!writes.empty()) {
      QueuedWrite w=writes.front();
      if (w.addr==0) {
        YMPSG_Write(&sn_nuked,w.val);
      } else if (w.addr==1) {
        YMPSG_WriteStereo(&sn_nuked,w.val);
      }

      poolWrite(w.addr,w.val);

      writes.pop();
    }
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_Clock(&sn_nuked);
    YMPSG_GetOutput(&sn_nuked,&oL,&oR);
    if (chan[3].dac.on) {
      int extra=(int)(sn_nuked.vol_table[sn_nuked.volume_out[3]]*0.5f);
      oL+=extra;
      if (!stereo || (lastPan&0x08)) oR+=extra;
    }
    if (oL<-32768) oL=-32768;
    if (oL>32767) oL=32767;
    if (oR<-32768) oR=-32768;
    if (oR>32767) oR=32767;
    buf[0][h]=oL;
    if (stereo) buf[1][h]=oR;
    for (int i=0; i<4; i++) {
      if (isMuted[i] || ((i==1 || i==2) && rgTri())) {
        oscBuf[i]->putSample(h,0);
      } else if (i==0 && rgTri()) {
        oscBuf[i]->putSample(h,(sn_nuked.vol_table[sn_nuked.volume_out[0]]+sn_nuked.vol_table[sn_nuked.volume_out[1]]+sn_nuked.vol_table[sn_nuked.volume_out[2]])*0.75f);
      } else if (chan[i].dac.on) {
        oscBuf[i]->putSample(h,sn_nuked.vol_table[sn_nuked.volume_out[i]]*1.5f);
      } else {
        oscBuf[i]->putSample(h,sn_nuked.vol_table[sn_nuked.volume_out[i]]*3);
      }
    }
  }

  for (int i=0; i<4; i++) {
    oscBuf[i]->end(len);
  }
}

void DivPlatformSMS::acquire_mame(blip_buffer_t** bb, size_t len) {
  thread_local short outs[2];

  while (!writes.empty()) {
    QueuedWrite w=writes.front();
    if (stereo && (w.addr==1))
      sn->stereo_w(w.val);
    else if (w.addr==0) {
      sn->write(w.val);
    }

    poolWrite(w.addr,w.val);

    writes.pop();
  }

  for (int i=0; i<4; i++) {
    oscBuf[i]->begin(len);
  }

  bool rgAnyDac=(chan[0].dac.on || chan[1].dac.on || chan[2].dac.on || chan[3].dac.on);

  for (size_t h=0; h<len; h++) {
    // wahahaha heuristic...
    int advance=len-h;
    for (int i=0; i<4; i++) {
      if (sn->m_volume[i]==0) continue;
      if (sn->m_count[i]<advance) advance=sn->m_count[i];
    }
    if (advance<1) advance=1;

    if (rgAnyDac) {
      advance=rgDacAdvance(advance);
      rgRunDAC(rate,advance);
      for (unsigned char v: rgDacWrites) {
        sn->write(v);
        poolWrite(0,v);
      }
      rgDacWrites.clear();
    }

    sn->sound_stream_update(outs,advance);

    if (chan[3].dac.on) {
      // o canal de ruído parado, na mesma força dos outros
      int extra=sn->m_volume[3]/2;
      if (sn->m_negate) extra=-extra;
      if (!stereo || (lastPan&0x80)) outs[0]+=extra;
      if (stereo && (lastPan&0x08)) outs[1]+=extra;
    }

    h+=advance-1;

    if (outs[0]!=lastOut[0]) {
      blip_add_delta(bb[0],h,outs[0]-lastOut[0]);
      lastOut[0]=outs[0];
    }
    if (stereo) {
      if (outs[1]!=lastOut[1]) {
        blip_add_delta(bb[1],h,outs[1]-lastOut[1]);
        lastOut[1]=outs[1];
      }
    }
    
    for (int i=0; i<4; i++) {
      if (isMuted[i] || ((i==1 || i==2) && rgTri())) {
        oscBuf[i]->putSample(h,0);
      } else if (i==0 && rgTri()) {
        oscBuf[i]->putSample(h,((sn->m_volume[0]+sn->m_volume[1]+sn->m_volume[2])*3)>>2);
      } else if (chan[i].dac.on) {
        oscBuf[i]->putSample(h,(sn->m_volume[i]*3)>>1);
      } else {
        oscBuf[i]->putSample(h,sn->get_channel_output(i)*3);
      }
    }
  }

  for (int i=0; i<4; i++) {
    oscBuf[i]->end(len);
  }
}

void DivPlatformSMS::acquire(short** buf, size_t len) {
  if (nuked) {
    acquire_nuked(buf,len);
  }
}

void DivPlatformSMS::acquireDirect(blip_buffer_t** bb, size_t len) {
  if (nuked) return;
  acquire_mame(bb,len);
}

double DivPlatformSMS::NOTE_SN(int ch, int note) {
  double CHIP_DIVIDER=toneDivider;
  if (ch==3) CHIP_DIVIDER=noiseDivider;
  if (parent->song.compatFlags.linearPitch || !easyNoise || chan[ch].dac.on) {
    return chan[ch].calcBaseFreq(note);
  }
  int easyStartingPeriod=16;
  int easyThreshold=round(12.0*log((chipClock/(easyStartingPeriod*CHIP_DIVIDER))/(0.0625*parent->song.tuning))/log(2.0))-3+60;
  if (note>easyThreshold) {
    return MAX(0,easyStartingPeriod-(note-easyThreshold));
  }
  return chan[ch].calcBaseFreq(note);
}

int DivPlatformSMS::snCalcFreq(int ch) {
  double CHIP_DIVIDER=toneDivider;
  if (ch==3) CHIP_DIVIDER=noiseDivider;
  if (chan[ch].rawFreq) return chan[ch].calcFreq();

  int easyStartingPeriod=16;
  int easyThreshold=round(128.0*12.0*log((chipClock/(easyStartingPeriod*CHIP_DIVIDER))/(0.0625*parent->song.tuning))/log(2.0))-384+64+60*128;
  int curFreq=chan[ch].baseFreq+chan[ch].pitch+chan[ch].pitch2+(chan[ch].arpOff<<7);
  if (chan[ch].fixedArp) {
    curFreq=chan[ch].baseNoteOverride<<7;
  }
  if (parent->song.compatFlags.linearPitch && easyNoise && curFreq>easyThreshold) {
    int ret=(((easyStartingPeriod<<7))-(curFreq-(easyThreshold)))>>7;
    if (ret<0) ret=0;
    return ret;
  }
  // RG: DefleMask: com o vibrato o período é arredondado para cima
  if (chan[ch].rgVib && parent->song.compatFlags.rgDefle()) {
    return (int)(((double)chan[ch].baseFreq+0.99)*pow(2.0,-(double)chan[ch].pitch/1536.0));
  }
  return chan[ch].calcFreq();
}

void DivPlatformSMS::tick(bool sysTick) {
  for (int i=0; i<4; i++) {
    chan[i].std.next();
    if (chan[i].std.vol.had) {
      chan[i].outVol=VOL_SCALE_LOG(chan[i].std.vol.val,chan[i].vol,15);
      if (chan[i].outVol<0) chan[i].outVol=0;
      if (rgFineVol) rgFineEnv[i]=(chan[i].std.vol.type==1)?chan[i].std.vol.pos:(chan[i].std.vol.val<<8);
      // old formula
      // ((chan[i].vol&15)*MIN(15,chan[i].std.vol.val))>>4;
      chan[i].writeVol=true;
    }
    if (NEW_ARP_STRAT) {
      chan[i].handleArp();
    } else if (chan[i].std.arp.had && !chan[i].rawFreq) {
      if (!chan[i].inPorta) {
        // TODO: add compatibility flag. this is horrible.
        int areYouSerious=parent->calcArp(chan[i].note,chan[i].std.arp.val);
        if (!easyNoise && !chan[i].dac.on) while (areYouSerious>156) areYouSerious-=12;
        chan[i].baseFreq=NOTE_SN(i,areYouSerious);
        chan[i].actualNote=areYouSerious;
        chan[i].freqChanged=true;
      }
    }
    if (i==3) {
      if (chan[i].std.duty.had) {
        if (chan[i].std.duty.val!=snNoiseMode || parent->song.compatFlags.snDutyReset) {
          snNoiseMode=chan[i].std.duty.val;
          if (chan[i].std.duty.val<2) {
            chan[3].freqChanged=false;
          }
          updateSNMode=true;
        }
      }
      if (chan[i].std.phaseReset.had) {
        if (chan[i].std.phaseReset.val==1) {
          updateSNMode=true;
        }
      }
    }
    if (stereo) {
      if (chan[i].std.panL.had) {
        lastPan&=~(0x11<<i);
        lastPan|=((chan[i].std.panL.val&1)<<i)|(((chan[i].std.panL.val>>1)&1)<<(i+4));
        rWrite(1,lastPan);
      }
    }
    if (chan[i].std.pitch.had) {
      if (chan[i].std.pitch.mode) {
        chan[i].pitch2+=chan[i].std.pitch.val;
        CLAMP_VAR(chan[i].pitch2,-32768,32767);
      } else {
        chan[i].pitch2=chan[i].std.pitch.val;
      }
      chan[i].freqChanged=true;
    }
  }
  for (int i=0; i<4; i++) {
    // RG: canal tocando pelo volume
    if (!chan[i].dac.on) continue;
    if (chan[i].dac.wave) {
      if (chan[i].std.wave.had && (chan[i].dac.waveNum!=chan[i].std.wave.val || chan[i].dac.ws.activeChanged())) {
        chan[i].dac.waveNum=chan[i].std.wave.val;
        chan[i].dac.ws.changeWave1(chan[i].dac.waveNum);
      }
      if (chan[i].active) chan[i].dac.ws.tick();
    }
    if (chan[i].std.phaseReset.had && chan[i].std.phaseReset.val==1) {
      chan[i].dac.pos=0;
      chan[i].dac.period=0;
      chan[i].dac.restart=true;
    }
    if (chan[i].freqChanged) {
      // a tabela do DAC dá a frequência em Hz vezes 16
      chan[i].freq=chan[i].calcFreq();
      if (chan[i].freq<0) chan[i].freq=0;
      if (chan[i].dac.wave) {
        chan[i].dac.rate=chan[i].freq*2.0;
      } else {
        double center=8363.0;
        if (chan[i].dac.sample>=0 && chan[i].dac.sample<parent->song.sampleLen) {
          center=parent->getSample(chan[i].dac.sample)->centerRate;
          if (center<1) center=8363.0;
        }
        // o dó 4 do Furnace (1046,5 Hz neste chip) toca na taxa da amostra
        chan[i].dac.rate=center*(chan[i].freq/16.0)/1046.5023;
      }
      chan[i].freqChanged=false;
    }
    if (chan[i].writeVol) {
      chan[i].dac.dirty=true;
      chan[i].writeVol=false;
    }
    if (i==3) updateSNMode=false;
    if (chan[i].keyOff) rgDacStop(i);
  }
  for (int i=0; i<3; i++) {
    if (i>0 && rgTri()) continue;   // RG: emprestados para a amostra do canal 1; a mudança fica guardada
    if (chan[i].freqChanged) {
      chan[i].freq=snCalcFreq(i);
      if (!chan[i].rawFreq) {
        if (chan[i].freq>1023) chan[i].freq=1023;
        if (parent->song.compatFlags.snNoLowPeriods) {
          if (chan[i].freq<8) chan[i].freq=1;
        } else {
          if (chan[i].freq<0) chan[i].freq=0;
        }
      }
      //if (chan[i].actualNote>153) chan[i].freq=0x01;
      rWrite(0,0x80|i<<5|(chan[i].freq&15));
      rWrite(0,chan[i].freq>>4);
      // what?
      /*if (i==2 && snNoiseMode&2) {
        chan[3].baseFreq=chan[2].baseFreq;
        chan[3].actualNote=chan[2].actualNote;
      }*/
      chan[i].freqChanged=false;
    }
  }
  if ((chan[3].freqChanged || updateSNMode) && !chan[3].dac.on) {
    chan[3].freq=snCalcFreq(3);
    if (!chan[3].rawFreq) {
      if (chan[3].freq>1023) chan[3].freq=1023;
      if (parent->song.compatFlags.snNoLowPeriods) {
        if (chan[3].actualNote>153) chan[3].freq=0x01;
      }
      if (chan[3].freq<0) chan[3].freq=0;
    }
    if (snNoiseMode&2) { // take period from channel 3
      if (updateSNMode || resetPhase) {
        if (snNoiseMode&1) {
          rWrite(0,0xe7);
        } else {
          rWrite(0,0xe3);
        }
        if (updateSNMode) {
          rWrite(0,0xdf);
        }
      }
      
      if (chan[3].freqChanged) {
        rWrite(0,0xc0|(chan[3].freq&15));
        rWrite(0,chan[3].freq>>4);
      }
    } else { // 3 fixed values
      unsigned char value;
      // TODO: new arp?
      if (chan[3].std.arp.had && !chan[3].rawFreq) {
        value=parent->calcArp(chan[3].note,chan[3].std.arp.val)%12;
      } else { // pardon?
        value=chan[3].note%12;
      }
      if (value<3) {
        value=2-value;
        if (value!=oldValue || updateSNMode || resetPhase) {
          oldValue=value;
          rWrite(0,0xe0|value|((snNoiseMode&1)<<2));
        }
      }
    }
    chan[3].freqChanged=false;
    updateSNMode=false;
  }
  if (rgFineVol) {
    // como o VGMMM: 15 - int(15 - envelope*volume), o nível arredondado para cima
    for (int i=0; i<4; i++) {
      int v=parent->rgChanVolume(this,i);
      if (v<0) v=0;
      if (v>(15<<8)) v=15<<8;
      int e=rgFineEnv[i];
      if (e<0) e=0;
      if (e>(15<<8)) e=15<<8;
      long long den=15LL*65536LL;
      int lvl=(int)(((long long)e*(long long)v+den-1)/den);
      if (lvl>15) lvl=15;
      if (lvl!=chan[i].outVol) {
        chan[i].outVol=lvl;
        if (chan[i].active) chan[i].writeVol=true;
      }
    }
  }
  for (int i=0; i<4; i++) {
    if ((i==1 || i==2) && rgTri()) {
      chan[i].keyOff=false;
      continue;
    }
    if (chan[i].writeVol) {
      rWrite(0,0x90|(i<<5)|(isMuted[i]?15:(15-(chan[i].outVol&15))));
      chan[i].writeVol=false;
    }
    if (chan[i].keyOff) {
      rWrite(0,0x9f|i<<5);
      chan[i].keyOff=false;
    }
  }
}

int DivPlatformSMS::dispatch(DivCommand c) {
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON:
      if (rgDac) {
        DivInstrument* ins=parent->getIns(chan[c.chan].ins,DIV_INS_STD);
        if (ins->type==DIV_INS_AMIGA || ins->amiga.useSample) {
          Channel::RgDac& d=chan[c.chan].dac;
          bool was=d.on;
          if (ins->amiga.useWave) {
            if (!was || !d.wave) {
              d.pos=0;
              d.period=0;
            }
            d.wave=true;
            d.sample=-1;
            if (d.waveNum<0) {
              d.waveNum=0;
              d.ws.changeWave1(0);
            }
          } else {
            d.wave=false;
            if (c.value!=DIV_NOTE_NULL) {
              d.sample=ins->amiga.getSample(c.value);
              chan[c.chan].sampleNote=c.value;
              c.value=ins->amiga.getFreq(c.value);
              chan[c.chan].sampleNoteDelta=c.value-chan[c.chan].sampleNote;
            } else if (chan[c.chan].sampleNote!=DIV_NOTE_NULL) {
              d.sample=ins->amiga.getSample(chan[c.chan].sampleNote);
              c.value=ins->amiga.getFreq(chan[c.chan].sampleNote);
            }
            if (d.sample>=parent->song.sampleLen) d.sample=-1;
            if (d.setPos) {
              d.setPos=false;
            } else {
              d.pos=0;
            }
            d.period=0;
          }
          d.on=true;
          d.dirty=true;
          d.restart=(!d.wave || !was || d.restart);
          chan[c.chan].pitchTable=&dacPitchTable;
          if (!was && c.chan==0 && rgTriple) {
            for (int j=0; j<3; j++) {
              rWrite(0,0x9f|(j<<5));
              rWrite(0,0x81|(j<<5));
              rWrite(0,0);
              chan[j].dac.out=0;
            }
          } else if (!was && !((c.chan==1 || c.chan==2) && rgTri())) {
            rWrite(0,0x9f|(c.chan<<5));
            if (c.chan<3) {
              rWrite(0,0x81|(c.chan<<5));
              rWrite(0,0);
            } else {
              rWrite(0,0xe2);
              rgNoiseReset=0;
            }
          }
          if (c.value!=DIV_NOTE_NULL) {
            chan[c.chan].baseFreq=chan[c.chan].calcBaseFreq(c.value);
            chan[c.chan].portaPause=false;
            chan[c.chan].freqChanged=true;
            chan[c.chan].note=c.value;
            chan[c.chan].actualNote=c.value;
          }
          chan[c.chan].active=true;
          chan[c.chan].keyOff=false;
          chan[c.chan].macroInit(ins);
          if (d.wave) d.ws.init(ins,32,15,chan[c.chan].insChanged);
          chan[c.chan].insChanged=false;
          chan[c.chan].outVol=chan[c.chan].vol;
          break;
        }
        rgDacStop(c.chan);
        chan[c.chan].sampleNote=DIV_NOTE_NULL;
        chan[c.chan].sampleNoteDelta=0;
      }
      if (c.value!=DIV_NOTE_NULL) {
        chan[c.chan].baseFreq=NOTE_SN(c.chan,c.value);
        chan[c.chan].portaPause=false;   // RG
        chan[c.chan].freqChanged=true;
        chan[c.chan].note=c.value;
        chan[c.chan].actualNote=c.value;
      }
      chan[c.chan].active=true;
      chan[c.chan].keyOff=false;
      //if (!parent->song.compatFlags.brokenOutVol2) {
        chan[c.chan].writeVol=true;
        chan[c.chan].outVol=chan[c.chan].vol;
        //rWrite(0,0x90|c.chan<<5|(isMuted[c.chan]?15:(15-(chan[c.chan].vol&15))));
      //}
      rgFineEnv[c.chan]=15<<8;
      chan[c.chan].macroInit(parent->getIns(chan[c.chan].ins,DIV_INS_STD));
      if (!parent->song.compatFlags.brokenOutVol && !chan[c.chan].std.vol.will) {
        chan[c.chan].outVol=chan[c.chan].vol;
      }
      break;
    case DIV_CMD_NOTE_OFF:
      chan[c.chan].active=false;
      chan[c.chan].keyOff=true;
      chan[c.chan].macroInit(NULL);
      break;
    case DIV_CMD_NOTE_OFF_ENV:
    case DIV_CMD_ENV_RELEASE:
      chan[c.chan].std.release();
      break;
    case DIV_CMD_INSTRUMENT:
      if (chan[c.chan].ins!=c.value) chan[c.chan].insChanged=true;
      chan[c.chan].ins=c.value;
      //chan[c.chan].macroInit(parent->getIns(chan[c.chan].ins,DIV_INS_STD));
      break;
    case DIV_CMD_VOLUME:
      if (chan[c.chan].vol!=c.value) {
        chan[c.chan].vol=c.value;
        if (!chan[c.chan].std.vol.has) {
          chan[c.chan].outVol=c.value;
        }
        if (chan[c.chan].active) {
          chan[c.chan].writeVol=true;
        }
      }
      break;
    case DIV_CMD_GET_VOLUME:
      if (chan[c.chan].std.vol.has) {
        return chan[c.chan].vol;
      }
      return chan[c.chan].outVol;
      break;
    case DIV_CMD_PITCH:
      chan[c.chan].pitch=c.value;
      chan[c.chan].rgVib=(c.value2==1);
      chan[c.chan].freqChanged=true;
      break;
    case DIV_CMD_NOTE_PORTA: {
      int destFreq=NOTE_SN(c.chan,c.value2);
      bool return2=false;
      // RG: DefleMask: como no FM, o deslize espera um tick em cada dó: ao chegar nele (sem gravar) e ao subir
      // a partir de uma nota dó
      if (parent->song.compatFlags.rgDefle() && c.chan<3) {
        if (chan[c.chan].portaPause) {
          chan[c.chan].portaPause=false;
        } else {
          int rgDe=chan[c.chan].baseFreq;
          int rgPara=(destFreq>rgDe)?MIN(destFreq,rgDe+c.value):MAX(destFreq,rgDe-c.value);
          bool rgEspera=false;
          for (int rgN=60; rgN<=180; rgN+=12) {
            int rgDo=NOTE_SN(c.chan,rgN);
            if (rgDo==rgDe && rgPara<rgDe) { rgEspera=true; break; }
            if (rgPara!=destFreq && ((rgDe>rgDo && rgPara<=rgDo) || (rgDe<rgDo && rgPara>=rgDo))) {
              chan[c.chan].baseFreq=rgDo;
              rgEspera=true;
              break;
            }
          }
          if (rgEspera) {
            chan[c.chan].portaPause=true;
            break;
          }
        }
      }
      if (destFreq>chan[c.chan].baseFreq) {
        chan[c.chan].baseFreq+=c.value;
        if (chan[c.chan].baseFreq>=destFreq) {
          chan[c.chan].baseFreq=destFreq;
          return2=true;
        }
      } else {
        chan[c.chan].baseFreq-=c.value;
        if (chan[c.chan].baseFreq<=destFreq) {
          chan[c.chan].baseFreq=destFreq;
          return2=true;
        }
      }
      chan[c.chan].freqChanged=true;
      if (return2) {
        chan[c.chan].inPorta=false;
        return 2;
      }
      break;
    }
    case DIV_CMD_WAVE:
      if (!rgDac) break;
      chan[c.chan].dac.waveNum=c.value;
      chan[c.chan].dac.ws.changeWave1(c.value);
      break;
    case DIV_CMD_SAMPLE_POS:
      if (!rgDac) break;
      chan[c.chan].dac.pos=c.value;
      chan[c.chan].dac.setPos=true;
      break;
    case DIV_CMD_STD_NOISE_MODE:
      snNoiseMode=(c.value&1)|((c.value&16)>>3);
      updateSNMode=true;
      break;
    case DIV_CMD_PANNING: {
      if (stereo) {
        if (c.chan>3) c.chan=3;
        lastPan&=~(0x11<<c.chan);
        int pan=0;
        if (c.value>0) pan|=0x10;
        if (c.value2>0) pan|=0x01;
        if (pan==0) pan=0x11;
        lastPan|=pan<<c.chan;
        rWrite(1,lastPan);
      }
      break;
    }
    case DIV_CMD_LEGATO:
      chan[c.chan].baseFreq=NOTE_SN(c.chan,c.value+((HACKY_LEGATO_MESS)?(chan[c.chan].std.arp.val):(0)));
      chan[c.chan].freqChanged=true;
      chan[c.chan].note=c.value;
      chan[c.chan].actualNote=c.value;
      break;
    case DIV_CMD_PRE_PORTA:
      if (chan[c.chan].active && c.value2) {
        if (parent->song.compatFlags.resetMacroOnPorta) chan[c.chan].macroInit(parent->getIns(chan[c.chan].ins,DIV_INS_STD));
      }
      if (!chan[c.chan].inPorta && c.value && !parent->song.compatFlags.brokenPortaArp && chan[c.chan].std.arp.will && !NEW_ARP_STRAT) chan[c.chan].baseFreq=NOTE_SN(c.chan,chan[c.chan].note);
      chan[c.chan].inPorta=c.value;
      break;
    case DIV_CMD_GET_VOLMAX:
      return 15;
      break;
    case DIV_CMD_MACRO_OFF:
      chan[c.chan].std.mask(c.value,true);
      break;
    case DIV_CMD_MACRO_ON:
      chan[c.chan].std.mask(c.value,false);
      break;
    case DIV_CMD_MACRO_RESTART:
      chan[c.chan].std.restart(c.value);
      break;
    default:
      break;
  }
  return 1;
}

// RG: byte do tocador do VGM Music Maker; o volume do canal mudo vira 15 (silêncio)
void DivPlatformSMS::rgVgeWrite(unsigned char val) {
  if (val&0x80) {
    rgVgeLatch=(val>>4)&7;
    if (rgVgeLatch&1) {
      int ch=rgVgeLatch>>1;
      rgVgeVol[ch]=val&15;
      if (isMuted[ch]) val|=15;
    }
  } else if (rgVgeLatch&1) {
    int ch=rgVgeLatch>>1;
    rgVgeVol[ch]=val&15;
    if (isMuted[ch]) val|=15;
  }
  rWrite(0,val);
}

// RG: estéreo do Game Gear vindo do tocador do VGMMM (bits 4-7 esquerda, 0-3 direita)
void DivPlatformSMS::rgVgeStereo(unsigned char val) {
  lastPan=val;
  if (stereo) rWrite(1,lastPan);
}

void DivPlatformSMS::muteChannel(int ch, bool mute) {
  if (rgVge) {
    isMuted[ch]=mute;
    rWrite(0,0x90|(ch<<5)|(mute?15:(rgVgeVol[ch]&15)));
    rgVgeLatch=(ch<<1)|1;
    return;
  }
  isMuted[ch]=mute;
  if (chan[ch].active) chan[ch].writeVol=true;
}

void DivPlatformSMS::forceIns() {
  for (int i=0; i<4; i++) {
    if (chan[i].active) {
      chan[i].insChanged=true;
      chan[i].freqChanged=true;
    }
  }
  updateSNMode=true;
}

SharedChannel* DivPlatformSMS::getChanState(int ch) {
  return &chan[ch];
}

DivMacroInt* DivPlatformSMS::getChanMacroInt(int ch) {
  return &chan[ch].std;
}

unsigned short DivPlatformSMS::getPan(int ch) {
  if (!stereo) return 0;
  unsigned char p=lastPan&(0x11<<ch);
  return ((p&0xf0)?0x100:0)|((p&0x0f)?1:0);
}

void DivPlatformSMS::getPaired(int ch, std::vector<DivChannelPair>& ret) {
  if (ch==3 && snNoiseMode&2) {
    ret.push_back(DivChannelPair(_("freq"),ch-1));
  }
}

DivDispatchOscBuffer* DivPlatformSMS::getOscBuffer(int ch) {
  return oscBuf[ch];
}

int DivPlatformSMS::mapVelocity(int ch, float vel) {
  return round(15.0*pow(vel,0.33));
}

float DivPlatformSMS::getGain(int ch, int vol) {
  if (vol==0) return 0;
  return 1.0/pow(10.0,(float)(15-vol)*2.0/20.0);
}

unsigned char* DivPlatformSMS::getRegisterPool() {
  return regPool;
}

int DivPlatformSMS::getRegisterPoolSize() {
  return stereo?9:8;
}

void DivPlatformSMS::softReset() {
  for (int i=0; i<4; i++) {
    rWrite(0,0x90|(i<<5)|15);
  }
}

void DivPlatformSMS::reset() {
  memset(regPool,0,16);
  chanLatch=0;
  while (!writes.empty()) writes.pop();
  for (int i=0; i<4; i++) {
    chan[i]=DivPlatformSMS::Channel(parent->song.compatFlags.linearPitch);
    chan[i].pitchTable=(i==3)?(&noisePitchTable):(&tonePitchTable);
    chan[i].std.setEngine(parent);
    chan[i].dac.ws.setEngine(parent);
    chan[i].dac.ws.init(NULL,32,15,false);
  }
  rgNoiseReset=0;
  rgDacWrites.clear();
  if (dumpWrites) {
    softReset();
  }
  sn->device_start();
  YMPSG_Init(&sn_nuked,isRealSN,12,isRealSN?13:15,isRealSN?16383:32767);
  snNoiseMode=3;
  rWrite(0,0xe7);
  updateSNMode=true;
  oldValue=0xff;
  lastPan=0xff;
  if (stereo) {
    rWrite(1,0xff);
  }
  lastOut[0]=0;
  lastOut[1]=0;
}

int DivPlatformSMS::getOutputCount() {
  return stereo?2:1;
}

bool DivPlatformSMS::keyOffAffectsArp(int ch) {
  return true;
}

bool DivPlatformSMS::keyOffAffectsPorta(int ch) {
  return true;
}

bool DivPlatformSMS::hasAcquireDirect() {
  return !nuked;
}

bool DivPlatformSMS::getLegacyAlwaysSetVolume() {
  return false;
}

int DivPlatformSMS::getPortaFloor(int ch) {
  return 72;
}

void DivPlatformSMS::notifyInsDeletion(void* ins) {
  for (int i=0; i<4; i++) {
    chan[i].std.notifyInsDeletion((DivInstrument*)ins);
  }
}

void DivPlatformSMS::notifyPitchTable(int sample) {
  tonePitchTable.init(parent->song.tuning,chipClock,toneDivider,0x3ff,true,parent->song.compatFlags.linearPitch);
  noisePitchTable.init(parent->song.tuning,chipClock,noiseDivider,0x3ff,true,parent->song.compatFlags.linearPitch);
  dacPitchTable.init(parent->song.tuning*0.125,1.0,16.0,0x7ffffff,false,parent->song.compatFlags.linearPitch);
}

unsigned int DivPlatformSMS::getMaxFreq(int ch) {
  return 0x3ff;
}

void DivPlatformSMS::poke(unsigned int addr, unsigned short val) {
  rWrite(addr,val);
}

void DivPlatformSMS::poke(std::vector<DivRegWrite>& wlist) {
  for (DivRegWrite& i: wlist) rWrite(i.addr,i.val);
}

void DivPlatformSMS::setFlags(const DivConfig& flags) {
  switch (flags.getInt("clockSel",0)) {
    case 1:
      chipClock=COLOR_PAL*4.0/5.0;
      break;
    case 2:
      chipClock=4000000;
      break;
    case 3:
      chipClock=COLOR_NTSC/2.0;
      break;
    case 4:
      chipClock=3000000;
      break;
    case 5:
      chipClock=2000000;
      break;
    case 6:
      chipClock=COLOR_NTSC/8.0;
      break;
    default:
      chipClock=COLOR_NTSC;
      break;
  }
  CHECK_CUSTOM_CLOCK;
  resetPhase=!flags.getBool("noPhaseReset",false);
  easyNoise=!flags.getBool("noEasyNoise",false);
  rgFineVol=flags.getBool("rgFineVol",false);
  bool newTriple=flags.getBool("rgTriple",false);
  if (newTriple!=rgTriple) {
    rgDacStop(0);
    rgTriple=newTriple;
  }
  if (rgTriple) rgInitTriTable();
  rgDac=flags.getBool("rgDac",false);
  rgNcr=(flags.getInt("chipType",0)==6 || flags.getInt("chipType",0)==7);
  if (rgDac) {
    rgInitDacTable();
  } else {
    for (int i=0; i<4; i++) rgDacStop(i);
  }
  divider=16;
  toneDivider=64.0;
  noiseDivider=64.0;
  if (sn!=NULL) delete sn;
  switch (flags.getInt("chipType",0)) {
    case 1: // TI SN76489
      sn=new sn76489_device();
      isRealSN=true;
      stereo=false;
      noiseDivider=60.0; // 64 for match to tone frequency on non-Sega PSG but compatibility
      break;
    case 2: // TI+Atari
      sn=new sn76496_base_device(0x4000, 0x0f35, 0x01, 0x02, true, false, false, true);
      isRealSN=true;
      stereo=false;
      noiseDivider=60.0;
      break;
    case 3: // Game Gear (not fully emulated yet!)
      sn=new gamegear_device();
      isRealSN=false;
      stereo=true;
      break;
    case 4: // TI SN76489A
      sn=new sn76489a_device();
      isRealSN=false; // TODO
      stereo=false;
      noiseDivider=60.0;
      break;
    case 5: // TI SN76496
      sn=new sn76496_device();
      isRealSN=false; // TODO
      stereo=false;
      noiseDivider=60.0;
      break;
    case 6: // NCR 8496
      sn=new ncr8496_device();
      isRealSN=false;
      stereo=false;
      noiseDivider=60.0;
      break;
    case 7: // Tandy PSSJ 3-voice sound
      sn=new pssj3_device();
      isRealSN=false;
      stereo=false;
      noiseDivider=60.0;
      break;
    case 8: // TI SN94624
      sn=new sn94624_device();
      isRealSN=true;
      stereo=false;
      divider=2;
      toneDivider=8.0;
      noiseDivider=7.5;
      break;
    case 9: // TI SN76494
      sn=new sn76494_device();
      isRealSN=false; // TODO
      stereo=false;
      divider=2;
      toneDivider=8.0;
      noiseDivider=7.5;
      break;
    default: // Sega
      sn=new segapsg_device();
      isRealSN=false;
      stereo=false;
      break;
  }

  rate=chipClock/divider;
  for (int i=0; i<4; i++) {
    oscBuf[i]->setRate(rate);
  }

  notifyPitchTable();
}

void DivPlatformSMS::setNuked(bool value) {
  nuked=value;
}

int DivPlatformSMS::init(DivEngine* p, int channels, int sugRate, const DivConfig& flags) {
  parent=p;
  dumpWrites=false;
  skipRegisterWrites=false;
  resetPhase=false;
  oldValue=0xff;
  lastPan=0xff;
  for (int i=0; i<4; i++) {
    isMuted[i]=false;
    oscBuf[i]=new DivDispatchOscBuffer;
  }
  sn=NULL;
  setFlags(flags);
  reset();
  return 4;
}

void DivPlatformSMS::quit() {
  for (int i=0; i<4; i++) {
    delete oscBuf[i];
  }
  if (sn!=NULL) delete sn;
}

DivPlatformSMS::~DivPlatformSMS() {
}
