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

// Registro Gamer: Sega Dreamcast AICA.
// 64 canais tocando amostras PCM de 16 ou 8 bits da RAM de som (2MB), com envelope, LFO, filtro passa-baixa e o DSP.
// os registradores são os do AICA (canal n em n*80h, um registrador de 16 bits a cada 4 bytes; comuns a partir de 2800h).
// envelope, altura (OCT/FNS) e LFO têm os mesmos bits do SCSP do Saturn (platform/scsp.cpp): os efeitos 10-2x e a aba
// do instrumento servem aos dois. o som vem do AICA do Highly Theoretical (extern/ht-yam).

#include "aica.h"
#include "../engine.h"
#include "../../ta-log.h"
#include "../../../extern/ht-yam/aicacore.h"
#include <math.h>

// frequência: 10000h = 44100Hz (proporção 1.0); OCT/FNS saem dela (como no SCSP)
#define CHIP_FREQBASE 2097152
#define AICA_MAXFREQ 0xffffff

#define rWrite(a,v) if (!skipRegisterWrites) {writes.push(QueuedWrite(a,v)); if ((((a)>>1))<0x1600) regPool[(a)>>1]=(v); if (dumpWrites) {addWrite(a,v);} }

const char* regCheatSheetAICA[]={
  "CxControl", "x*80+0",
  "CxAddrLow", "x*80+4",
  "CxLoopStart", "x*80+8",
  "CxLoopEnd", "x*80+C",
  "CxEnv1", "x*80+10",
  "CxEnv2", "x*80+14",
  "CxPitch", "x*80+18",
  "CxLFO", "x*80+1C",
  "CxDSPSend", "x*80+20",
  "CxDirect", "x*80+24",
  "CxLevelFilter", "x*80+28",
  "CxFLV0-4", "x*80+2C-3C",
  "CxFilterEnv", "x*80+40-44",
  "DSPOut", "2000",
  "MasterVol", "2800",
  "RingBuffer", "2804",
  NULL
};

const char** DivPlatformAICA::getRegisterSheet() {
  return regCheatSheetAICA;
}

static inline void aicaFreqToReg(int f, int& oct, int& fns) {
  if (f<256) f=256;
  if (f>AICA_MAXFREQ) f=AICA_MAXFREQ;
  int o=0;
  while ((f>>o)>=0x20000) o++;
  int ob=0;
  while ((f<<ob)<0x10000) ob++;
  int m=(o>0)?((f+(1<<(o-1)))>>o):(f<<ob);
  oct=o-ob;
  fns=(m-0x10000+32)>>6;
  if (fns>=0x400) {
    fns=0;
    oct++;
  }
  if (oct>7) {
    oct=7;
    fns=0x3ff;
  }
  if (oct<-8) {
    oct=-8;
    fns=0;
  }
  if (fns<0) fns=0;
  if (fns>0x3ff) fns=0x3ff;
}

unsigned short DivPlatformAICA::slotReg(int ch, int reg) {
  Channel& c=chan[ch];
  unsigned int sa=AICA_SAMPLES, lsa=0, lea=0;
  int fmt=0;
  if (c.sample>=0 && c.sample<parent->song.sampleLen && sampleLoaded[c.sample]) {
    sa=sampleOff[c.sample];
    lsa=sampleLoopS[c.sample];
    lea=sampleLoopE[c.sample];
    fmt=sampleFmt[c.sample];
  }
  int lp=(c.lpctl>=0)?c.lpctl:((fmt>>1)&1);
  switch (reg) {
    case 0x00:
      // KYONB(14) SSCTL(10) LPCTL(9) PCMS(8-7: 0 = 16 bits, 1 = 8 bits) SA(22-16)
      return (c.kyonb?0x4000:0)|((c.ssctl&1)<<10)|((lp&1)<<9)|((fmt&1)<<7)|((sa>>16)&0x7f);
    case 0x04:
      return sa&0xffff;
    case 0x08:
      return lsa;
    case 0x0c:
      return lea;
    case 0x10:
      return c.env1&0xffdf;   // (o AICA não tem o EGHOLD do SCSP)
    case 0x14:
      return c.env2&0x7fff;
    case 0x18: {
      int oct, fns;
      aicaFreqToReg(c.freq,oct,fns);
      return ((oct&15)<<11)|fns;
    }
    case 0x1c:
      return ((c.lfore&1)<<15)|((c.lfof&31)<<10)|((c.plfows&3)<<8)|((c.plfos&7)<<5)|((c.alfows&3)<<3)|(c.alfos&7);
    case 0x20:
      return ((c.imxl&15)<<4)|(c.isel&15);
    case 0x24:
      return ((c.disdl&15)<<8)|(c.dipan&31);
    case 0x28: {
      int tl=255-c.outVol;
      if (tl<0) tl=0;
      if (tl>255) tl=255;
      return (tl<<8)|((c.lpoff&1)<<5)|(c.q&31);
    }
    case 0x2c: return c.flv0&0x1fff;
    case 0x30: return c.flv0&0x1fff;
    case 0x34: return c.flv4&0x1fff;
    case 0x38: return c.flv4&0x1fff;
    case 0x3c: return c.flv4&0x1fff;
    case 0x40: return ((c.far&31)<<8)|0;   // FAR, FD1R = 0
    case 0x44: return (0<<8)|(c.frr&31);   // FD2R = 0, FRR
  }
  return 0;
}

void DivPlatformAICA::writeSlot(int ch, int reg) {
  rWrite((ch<<7)|reg,slotReg(ch,reg));
}

void DivPlatformAICA::writeAllSlot(int ch) {
  for (int r=0x04; r<=0x44; r+=4) writeSlot(ch,r);
  writeSlot(ch,0);
}

// panorama do Furnace (E/D 0-255) para DIPAN: 0-15 abaixa a esquerda, 16-31 a direita, em passos de 3dB (15 = cala)
void DivPlatformAICA::panToDipan(int ch) {
  int l=chan[ch].panL, r=chan[ch].panR;
  if (l==r) {
    chan[ch].dipan=0;
    return;
  }
  int hi=MAX(l,r), lo=MIN(l,r);
  int steps=15;
  if (lo>0) {
    steps=(int)round(-20.0*log10((double)lo/(double)hi)/3.0);
    if (steps>15) steps=15;
  }
  chan[ch].dipan=(l<r)?steps:(16+steps);
}

// ---------------- dispatch ----------------

void DivPlatformAICA::acquire(short** buf, size_t len) {
  for (int i=0; i<64; i++) oscBuf[i]->begin(len);
  while (!writes.empty()) {
    QueuedWrite w=writes.front();
    aicacore_write(core,w.addr,w.val);
    writes.pop();
  }
  if (oscTmp.size()<len*64) oscTmp.resize(len*64);
  if (outTmp.size()<len*2) outTmp.resize(len*2);
  aicacore_render(core,outTmp.data(),len,muteMask,oscTmp.data());
  for (size_t h=0; h<len; h++) {
    buf[0][h]=outTmp[h*2];
    buf[1][h]=outTmp[h*2+1];
    for (int i=0; i<64; i++) oscBuf[i]->putSample(h,oscTmp[i*len+h]>>1);
  }
  for (int i=0; i<64; i++) oscBuf[i]->end(len);
}

void DivPlatformAICA::tick(bool sysTick) {
  bool anyOff=false, anyOn=false;
  for (int i=0; i<64; i++) {
    chan[i].std.next();
    if (chan[i].std.vol.had) {
      chan[i].outVol=((chan[i].vol&0xff)*MIN(chan[i].macroVolMul,chan[i].std.vol.val))/chan[i].macroVolMul;
      if (!chan[i].keyOn) writeSlot(i,0x28);
    }
    if (NEW_ARP_STRAT) {
      chan[i].handleArp();
    } else if (chan[i].std.arp.had) {
      if (!chan[i].inPorta) {
        chan[i].baseFreq=chan[i].calcBaseFreq(parent->calcArp(chan[i].note,chan[i].std.arp.val));
      }
      chan[i].freqChanged=true;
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
    if (chan[i].std.panL.had || chan[i].std.panR.had) {
      if (chan[i].std.panL.had) chan[i].panL=chan[i].std.panL.val&255;
      if (chan[i].std.panR.had) chan[i].panR=chan[i].std.panR.val&255;
      panToDipan(i);
      if (!chan[i].keyOn) writeSlot(i,0x24);
    }
    if (chan[i].std.ex1.had) {
      chan[i].env1=chan[i].std.ex1.val&0xffff;
      if (!chan[i].keyOn) writeSlot(i,0x10);
    }
    if (chan[i].std.ex2.had) {
      chan[i].env2=chan[i].std.ex2.val&0x7fff;
      if (!chan[i].keyOn) writeSlot(i,0x14);
    }
    if (chan[i].freqChanged || chan[i].keyOn || chan[i].keyOff) {
      chan[i].freq=chan[i].calcFreq();
      if (chan[i].freq<0) chan[i].freq=0;
      if (chan[i].freq>AICA_MAXFREQ) chan[i].freq=AICA_MAXFREQ;
      if (chan[i].keyOn) {
        chan[i].keyOff=false;
        // nota nova: se a voz já estava ligada, desliga antes (o AICA ignora key on numa voz que não está em release)
        if (chan[i].kyonb) {
          chan[i].kyonb=false;
          writeSlot(i,0);
          anyOff=true;
        }
      } else if (chan[i].keyOff) {
        if (chan[i].kyonb) {
          chan[i].kyonb=false;
          writeSlot(i,0);
          anyOff=true;
        }
        chan[i].keyOff=false;
      }
      if (chan[i].freqChanged && !chan[i].keyOn) {
        writeSlot(i,0x18);
      }
      chan[i].freqChanged=false;
    }
  }
  // KYONEX (bit 15): executa o key on/off de todas as vozes de uma vez
  if (anyOff) rWrite(0,slotReg(0,0)|0x8000);
  for (int i=0; i<64; i++) {
    if (chan[i].keyOn) {
      chan[i].kyonb=true;
      writeAllSlot(i);
      chan[i].keyOn=false;
      anyOn=true;
    }
  }
  if (anyOn) rWrite(0,slotReg(0,0)|0x8000);
}

int DivPlatformAICA::dispatch(DivCommand c) {
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(chan[c.chan].ins,DIV_INS_AMIGA);
      chan[c.chan].macroVolMul=ins->type==DIV_INS_AMIGA?64:255;
      if (c.value!=DIV_NOTE_NULL) {
        chan[c.chan].sample=ins->amiga.getSample(c.value);
        chan[c.chan].pitchTable=samplePitchTable.get(chan[c.chan].sample);
        chan[c.chan].sampleNote=c.value;
        c.value=ins->amiga.getFreq(c.value);
        chan[c.chan].sampleNoteDelta=c.value-chan[c.chan].sampleNote;
      }
      if (chan[c.chan].sample<0 || chan[c.chan].sample>=parent->song.sampleLen) {
        chan[c.chan].sample=-1;
      }
      if (c.value!=DIV_NOTE_NULL) {
        chan[c.chan].baseFreq=chan[c.chan].calcBaseFreq(c.value);
        chan[c.chan].freqChanged=true;
        chan[c.chan].note=c.value;
      }
      chan[c.chan].active=true;
      chan[c.chan].keyOn=true;
      if (!ins->std.ex1Macro.len) chan[c.chan].env1=0x001f;
      if (!ins->std.ex2Macro.len) chan[c.chan].env2=0x3c0e;
      chan[c.chan].macroInit(ins);
      if (!parent->song.compatFlags.brokenOutVol && !chan[c.chan].std.vol.will) {
        chan[c.chan].outVol=chan[c.chan].vol;
      }
      break;
    }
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
      if (chan[c.chan].ins!=c.value || c.value2==1) {
        chan[c.chan].ins=c.value;
      }
      break;
    case DIV_CMD_VOLUME:
      if (chan[c.chan].vol!=c.value) {
        chan[c.chan].vol=c.value;
        if (!chan[c.chan].std.vol.has) {
          chan[c.chan].outVol=c.value;
          writeSlot(c.chan,0x28);
        }
      }
      break;
    case DIV_CMD_GET_VOLUME:
      if (chan[c.chan].std.vol.has) {
        return chan[c.chan].vol;
      }
      return chan[c.chan].outVol;
      break;
    case DIV_CMD_PANNING:
      chan[c.chan].panL=c.value;
      chan[c.chan].panR=c.value2;
      panToDipan(c.chan);
      writeSlot(c.chan,0x24);
      break;
    case DIV_CMD_PITCH:
      chan[c.chan].pitch=c.value;
      chan[c.chan].freqChanged=true;
      break;
    case DIV_CMD_NOTE_PORTA: {
      int destFreq=chan[c.chan].calcBaseFreq(c.value2+chan[c.chan].sampleNoteDelta);
      bool return2=false;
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
    case DIV_CMD_LEGATO: {
      chan[c.chan].baseFreq=chan[c.chan].calcBaseFreq(c.value+chan[c.chan].sampleNoteDelta+((HACKY_LEGATO_MESS)?(chan[c.chan].std.arp.val-12):(0)));
      chan[c.chan].freqChanged=true;
      chan[c.chan].note=c.value;
      break;
    }
    case DIV_CMD_PRE_PORTA:
      if (chan[c.chan].active && c.value2) {
        if (parent->song.compatFlags.resetMacroOnPorta) chan[c.chan].macroInit(parent->getIns(chan[c.chan].ins,DIV_INS_AMIGA));
      }
      if (!chan[c.chan].inPorta && c.value && !parent->song.compatFlags.brokenPortaArp && chan[c.chan].std.arp.will && !NEW_ARP_STRAT) chan[c.chan].baseFreq=chan[c.chan].calcBaseFreq(chan[c.chan].note);
      chan[c.chan].inPorta=c.value;
      break;
    case DIV_CMD_GET_VOLMAX:
      return 255;
      break;
    case DIV_CMD_SCSP_PARAM: {
      Channel& ch=chan[c.chan];
      int v=c.value2;
      int reg=-1;
      switch (c.value) {
        // envelope (vale até a próxima nota)
        case SCSP_P_AR: ch.env1=(ch.env1&~0x001f)|(v&31); reg=0x10; break;
        case SCSP_P_D1R: ch.env1=(ch.env1&~0x07c0)|((v&31)<<6); reg=0x10; break;
        case SCSP_P_D2R: ch.env1=(ch.env1&~0xf800)|((v&31)<<11); reg=0x10; break;
        case SCSP_P_RR: ch.env2=(ch.env2&~0x001f)|(v&31); reg=0x14; break;
        case SCSP_P_DL: ch.env2=(ch.env2&~0x03e0)|((v&31)<<5); reg=0x14; break;
        case SCSP_P_KRS: ch.env2=(ch.env2&~0x3c00)|((v&15)<<10); reg=0x14; break;
        case SCSP_P_LPSLNK: ch.env2=(ch.env2&~0x4000)|((v&1)<<14); reg=0x14; break;
        // LFO
        case SCSP_P_LFOF: ch.lfof=v&31; reg=0x1c; break;
        case SCSP_P_PLFOWS: ch.plfows=v&3; reg=0x1c; break;
        case SCSP_P_PLFOS: ch.plfos=v&7; reg=0x1c; break;
        case SCSP_P_ALFOWS: ch.alfows=v&3; reg=0x1c; break;
        case SCSP_P_ALFOS: ch.alfos=v&7; reg=0x1c; break;
        case SCSP_P_LFORE: ch.lfore=v&1; reg=0x1c; break;
        // saídas
        case SCSP_P_DISDL: ch.disdl=v&15; reg=0x24; break;
        case SCSP_P_DIPAN:
          ch.dipan=v&31;
          {
            int st=ch.dipan&15;
            int weak=(st>=15)?0:(int)round(255.0*pow(10.0,-3.0*st/20.0));
            if (ch.dipan&16) {
              ch.panL=255;
              ch.panR=weak;
            } else {
              ch.panL=weak;
              ch.panR=255;
            }
          }
          reg=0x24;
          break;
        case SCSP_P_ISEL: ch.isel=v&15; reg=0x20; break;
        case SCSP_P_IMXL: ch.imxl=v&15; reg=0x20; break;
        // amostra
        case SCSP_P_LPCTL: ch.lpctl=(v>=2)?-1:(v&1); reg=0x00; break;
        case SCSP_P_SSCTL: ch.ssctl=v&1; reg=0x00; break;
        case SCSP_P_MVOL:
          mvol=v&15;
          rWrite(0x2800,mvol);
          break;
        // filtro passa-baixa
        case AICA_P_Q: ch.q=v&31; reg=0x28; break;
        case AICA_P_LPOFF: ch.lpoff=v?0:1; reg=0x28; break;   // (o efeito liga o filtro com 1)
        case AICA_P_FLV0: ch.flv0=(v&255)<<5; writeSlot(c.chan,0x2c); reg=0x30; break;
        case AICA_P_FLV4: ch.flv4=(v&255)<<5; writeSlot(c.chan,0x34); writeSlot(c.chan,0x38); reg=0x3c; break;
        case AICA_P_FAR: ch.far=v&31; reg=0x40; break;
        case AICA_P_FRR: ch.frr=v&31; reg=0x44; break;
      }
      if (reg>=0) writeSlot(c.chan,reg);
      break;
    }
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

void DivPlatformAICA::muteChannel(int ch, bool mute) {
  isMuted[ch]=mute;
  if (mute) {
    muteMask|=1ULL<<ch;
  } else {
    muteMask&=~(1ULL<<ch);
  }
}

void DivPlatformAICA::forceIns() {
  for (int i=0; i<64; i++) {
    chan[i].insChanged=true;
    chan[i].freqChanged=true;
    for (int r=0x04; r<=0x44; r+=4) writeSlot(i,r);
  }
}

SharedChannel* DivPlatformAICA::getChanState(int ch) {
  return &chan[ch];
}

DivMacroInt* DivPlatformAICA::getChanMacroInt(int ch) {
  return &chan[ch].std;
}

unsigned short DivPlatformAICA::getPan(int ch) {
  return (chan[ch].panL<<8)|chan[ch].panR;
}

DivDispatchOscBuffer* DivPlatformAICA::getOscBuffer(int ch) {
  return oscBuf[ch];
}

void DivPlatformAICA::reset() {
  writes.clear();
  memset(regPool,0,sizeof(regPool));
  aicacore_reset(core,sampleMem);
  for (int i=0; i<64; i++) {
    chan[i]=DivPlatformAICA::Channel(parent->song.compatFlags.linearPitch);
    chan[i].std.setEngine(parent);
  }
  rWrite(0x2800,mvol);
  for (int i=0; i<64; i++) {
    for (int r=0x04; r<=0x44; r+=4) writeSlot(i,r);
    writeSlot(i,0);
  }
  rWrite(0,slotReg(0,0)|0x8000);
}

int DivPlatformAICA::getOutputCount() {
  return 2;
}

bool DivPlatformAICA::hasSoftPan(int ch) {
  return true;
}

void DivPlatformAICA::notifyInsChange(int ins) {
  for (int i=0; i<64; i++) {
    if (chan[i].ins==ins) chan[i].insChanged=true;
  }
}

void DivPlatformAICA::notifyInsDeletion(void* ins) {
  for (int i=0; i<64; i++) chan[i].std.notifyInsDeletion((DivInstrument*)ins);
}

void DivPlatformAICA::notifyPitchTable(int sample) {
  samplePitchTable.update<Channel>(chan,64,parent->song.tuning,chipClock,CHIP_FREQBASE,AICA_MAXFREQ,false,parent->song.compatFlags.linearPitch,sample);
}

unsigned int DivPlatformAICA::getMaxFreq(int ch) {
  return AICA_MAXFREQ;
}

void DivPlatformAICA::poke(unsigned int addr, unsigned short val) {
  rWrite(addr&0xfffc,val);
}

void DivPlatformAICA::poke(std::vector<DivRegWrite>& wlist) {
  for (DivRegWrite& i: wlist) rWrite(i.addr&0xfffc,i.val);
}

unsigned char* DivPlatformAICA::getRegisterPool() {
  return (unsigned char*)regPool;
}

int DivPlatformAICA::getRegisterPoolSize() {
  return 0x1600;
}

int DivPlatformAICA::getRegisterPoolDepth() {
  return 16;
}

const void* DivPlatformAICA::getSampleMem(int index) {
  return index==0?sampleMem:NULL;
}

size_t DivPlatformAICA::getSampleMemCapacity(int index) {
  return index==0?AICA_RAM:0;
}

size_t DivPlatformAICA::getSampleMemUsage(int index) {
  return index==0?sampleMemLen:0;
}

bool DivPlatformAICA::isSampleLoaded(int index, int sample) {
  if (index!=0) return false;
  if (sample<0 || sample>=32768) return false;
  return sampleLoaded[sample];
}

const DivMemoryComposition* DivPlatformAICA::getMemCompo(int index) {
  if (index!=0) return NULL;
  return &memCompo;
}

void DivPlatformAICA::renderSamples(int sysID) {
  memset(sampleMem,0,AICA_RAM);
  memset(sampleOff,0,32768*sizeof(unsigned int));
  memset(sampleLoaded,0,32768*sizeof(bool));

  memCompo=DivMemoryComposition();
  memCompo.name="Sound RAM";
  memCompo.entries.push_back(DivMemoryEntry(DIV_MEMORY_RESERVED,"ARM7 program",-1,0,AICA_SAMPLES));

  size_t memPos=AICA_SAMPLES;
  for (int i=0; i<parent->song.sampleLen; i++) {
    DivSample* s=parent->song.sample[i];
    if (!s->renderOn[0][sysID]) continue;
    if (s->samples<1) continue;
    bool is8=(s->depth==DIV_SAMPLE_DEPTH_8BIT && s->data8!=NULL);
    if (!is8 && s->data16==NULL) continue;
    // LSA/LEA têm 16 bits: no máximo 65535 amostras
    unsigned int len=s->samples;
    if (len>0xffff) {
      logW("AICA: sample %d is longer than 65535 samples; cutting",i);
      len=0xffff;
    }
    int lp=0;
    unsigned int ls=0, le=len;
    if (s->isLoopable()) {
      ls=s->loopStart;
      le=s->loopEnd;
      if (le>len) le=len;
      if (ls>=le) {
        ls=0;
        le=len;
      } else {
        lp=1;   // (o AICA só faz loop para frente)
      }
    }
    size_t bytes=is8?len:len*2;
    // endereço múltiplo de 4 (como o ARM7 do Dreamcast escreve na RAM)
    size_t need=(bytes+3)&~3;
    if (memPos+need>AICA_RAM) {
      logW("out of AICA sound RAM for sample %d!",i);
      break;
    }
    if (is8) {
      for (unsigned int j=0; j<len; j++) sampleMem[memPos+j]=(unsigned char)s->data8[j];
    } else {
      for (unsigned int j=0; j<len; j++) {
        unsigned short v=(unsigned short)s->data16[j];
        sampleMem[memPos+j*2]=v&0xff;
        sampleMem[memPos+j*2+1]=v>>8;
      }
    }
    sampleOff[i]=memPos;
    sampleLen[i]=len;
    sampleLoopS[i]=ls;
    sampleLoopE[i]=lp?le:len;
    sampleFmt[i]=(is8?1:0)|(lp<<1);
    sampleLoaded[i]=true;
    memCompo.entries.push_back(DivMemoryEntry(DIV_MEMORY_SAMPLE,"Sample",i,memPos,memPos+need));
    memPos+=need;
  }
  sampleMemLen=memPos;
  memCompo.capacity=AICA_RAM;
  memCompo.used=sampleMemLen;
}

void DivPlatformAICA::setFlags(const DivConfig& flags) {
  mvol=flags.getInt("mvol",15)&15;
  chipClock=44100*32;
  CHECK_CUSTOM_CLOCK;
  rate=44100;
  for (int i=0; i<64; i++) oscBuf[i]->setRate(rate);
  memCompo.capacity=AICA_RAM;
  notifyPitchTable();
}

int DivPlatformAICA::init(DivEngine* p, int channels, int sugRate, const DivConfig& flags) {
  parent=p;
  samplePitchTable.init(parent);
  dumpWrites=false;
  skipRegisterWrites=false;
  muteMask=0;
  for (int i=0; i<64; i++) {
    isMuted[i]=false;
    oscBuf[i]=new DivDispatchOscBuffer;
  }
  sampleMem=new unsigned char[AICA_RAM];
  memset(sampleMem,0,AICA_RAM);
  sampleMemLen=AICA_SAMPLES;
  core=aicacore_new(sampleMem);
  setFlags(flags);
  reset();
  return 64;
}

void DivPlatformAICA::quit() {
  aicacore_free(core);
  core=NULL;
  delete[] sampleMem;
  for (int i=0; i<64; i++) delete oscBuf[i];
}

DivPlatformAICA::DivPlatformAICA():
  DivDispatch(),
  muteMask(0),
  core(NULL),
  mvol(15) {
  sampleOff=new unsigned int[32768];
  sampleLen=new unsigned int[32768];
  sampleFmt=new unsigned char[32768];
  sampleLoopS=new unsigned int[32768];
  sampleLoopE=new unsigned int[32768];
  sampleLoaded=new bool[32768];
}

DivPlatformAICA::~DivPlatformAICA() {
  delete[] sampleOff;
  delete[] sampleLen;
  delete[] sampleFmt;
  delete[] sampleLoopS;
  delete[] sampleLoopE;
  delete[] sampleLoaded;
  samplePitchTable.destroy<Channel>(chan,64);
}
