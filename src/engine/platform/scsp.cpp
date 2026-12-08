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

// Registro Gamer: Sega Saturn SCSP.
// 32 slots tocando amostras PCM de 16 ou 8 bits da RAM de som (512KB), com envelope, LFO, FM entre slots e o DSP.
// os registradores são os do SCSP (slot n em n*20h, comuns a partir de 400h, DSP a partir de 700h), então a
// exportação SSF só repete as escritas. o som vem do SCSP do Highly Theoretical (extern/ht-yam).
// a RAM fica em palavras de 16 bits na ordem da máquina: amostra de 16 bits no endereço par, byte de 8 bits em a^1.

#include "scsp.h"
#include "../engine.h"
#include "../../ta-log.h"
#include "../../../extern/ht-yam/scspcore.h"
#include <math.h>

// frequência: 10000h = 44100Hz (proporção 1.0); OCT/FNS saem dela
#define CHIP_FREQBASE 2097152
#define SCSP_MAXFREQ 0xffffff

#define rWrite(a,v) if (!skipRegisterWrites) {writes.push(QueuedWrite(a,v)); regPool[((a)>>1)&0x7ff]=(v); if (dumpWrites) {addWrite(a,v);} }

const char* regCheatSheetSCSP[]={
  "SxControl", "x*20+0",
  "SxAddrLow", "x*20+2",
  "SxLoopStart", "x*20+4",
  "SxLoopEnd", "x*20+6",
  "SxEnv1", "x*20+8",
  "SxEnv2", "x*20+A",
  "SxLevel", "x*20+C",
  "SxModulation", "x*20+E",
  "SxPitch", "x*20+10",
  "SxLFO", "x*20+12",
  "SxDSPInput", "x*20+14",
  "SxSend", "x*20+16",
  "MasterVol", "400",
  "RingBuffer", "402",
  "DSPCoef", "700",
  "DSPAddr", "780",
  "DSPProgram", "800",
  NULL
};

const char** DivPlatformSCSP::getRegisterSheet() {
  return regCheatSheetSCSP;
}

static inline void scspFreqToReg(int f, int& oct, int& fns) {
  if (f<256) f=256;
  if (f>SCSP_MAXFREQ) f=SCSP_MAXFREQ;
  int o=0;
  while ((f>>o)>=0x20000) o++;
  int ob=0;
  while ((f<<ob)<0x10000) ob++;
  // arredonda para o FNS mais perto (a ida e volta pelo SSF reconstrói a mesma altura)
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

unsigned short DivPlatformSCSP::slotReg(int ch, int reg) {
  Channel& c=chan[ch];
  unsigned int sa=SCSP_SAMPLES, lsa=0, lea=0;
  int fmt=0;
  if (c.sample>=0 && c.sample<parent->song.sampleLen && sampleLoaded[c.sample]) {
    sa=sampleOff[c.sample];
    lsa=sampleLoopS[c.sample];
    lea=sampleLoopE[c.sample];
    fmt=sampleFmt[c.sample];
  }
  int lp=(c.lpctl>=0)?c.lpctl:((fmt>>1)&3);
  switch (reg) {
    case 0x00:
      return (c.kyonb?0x800:0)|((c.sbctl&3)<<9)|((c.ssctl&3)<<7)|((lp&3)<<5)|((fmt&1)<<4)|((sa>>16)&15);
    case 0x02:
      return sa&0xffff;
    case 0x04:
      return lsa;
    case 0x06:
      return lea;
    case 0x08:
      return c.env1;
    case 0x0a:
      return c.env2;
    case 0x0c: {
      int tl=255-c.outVol;
      if (tl<0) tl=0;
      if (tl>255) tl=255;
      return ((c.stwinh&1)<<9)|((c.sdir&1)<<8)|tl;
    }
    case 0x0e:
      return ((c.mdl&15)<<12)|((c.mdxsl&63)<<6)|(c.mdysl&63);
    case 0x10: {
      int oct, fns;
      scspFreqToReg(c.freq,oct,fns);
      return ((oct&15)<<11)|fns;
    }
    case 0x12:
      return ((c.lfore&1)<<15)|((c.lfof&31)<<10)|((c.plfows&3)<<8)|((c.plfos&7)<<5)|((c.alfows&3)<<3)|(c.alfos&7);
    case 0x14:
      return ((c.isel&15)<<3)|(c.imxl&7);
    case 0x16:
      return ((c.disdl&7)<<13)|((c.dipan&31)<<8)|((c.efsdl&7)<<5)|(c.efpan&31);
  }
  return 0;
}

void DivPlatformSCSP::writeSlot(int ch, int reg) {
  rWrite((ch<<5)|reg,slotReg(ch,reg));
}

void DivPlatformSCSP::writeAllSlot(int ch) {
  for (int r=0x02; r<=0x16; r+=2) writeSlot(ch,r);
  writeSlot(ch,0);
}

// panorama do Furnace (E/D 0-255) para DIPAN: 0-15 abaixa a esquerda, 16-31 a direita, em passos de 3dB (15 = cala)
void DivPlatformSCSP::panToDipan(int ch) {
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

void DivPlatformSCSP::acquire(short** buf, size_t len) {
  for (int i=0; i<32; i++) oscBuf[i]->begin(len);
  while (!writes.empty()) {
    QueuedWrite w=writes.front();
    scspcore_write(core,w.addr,w.val);
    writes.pop();
  }
  if (oscTmp.size()<len*32) oscTmp.resize(len*32);
  if (outTmp.size()<len*2) outTmp.resize(len*2);
  scspcore_render(core,outTmp.data(),len,muteMask,oscTmp.data());
  for (size_t h=0; h<len; h++) {
    buf[0][h]=outTmp[h*2];
    buf[1][h]=outTmp[h*2+1];
    for (int i=0; i<32; i++) oscBuf[i]->putSample(h,oscTmp[i*len+h]>>1);
  }
  for (int i=0; i<32; i++) oscBuf[i]->end(len);
}

void DivPlatformSCSP::tick(bool sysTick) {
  bool anyOff=false, anyOn=false;
  for (int i=0; i<32; i++) {
    chan[i].std.next();
    if (chan[i].std.vol.had) {
      chan[i].outVol=((chan[i].vol&0xff)*MIN(chan[i].macroVolMul,chan[i].std.vol.val))/chan[i].macroVolMul;
      if (!chan[i].keyOn) writeSlot(i,0x0c);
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
      if (!chan[i].keyOn) writeSlot(i,0x16);
    }
    if (chan[i].std.ex1.had) {
      chan[i].env1=chan[i].std.ex1.val&0xffff;
      if (!chan[i].keyOn) writeSlot(i,0x08);
    }
    if (chan[i].std.ex2.had) {
      chan[i].env2=chan[i].std.ex2.val&0x7fff;
      if (!chan[i].keyOn) writeSlot(i,0x0a);
    }
    if (chan[i].freqChanged || chan[i].keyOn || chan[i].keyOff) {
      chan[i].freq=chan[i].calcFreq();
      if (chan[i].freq<0) chan[i].freq=0;
      if (chan[i].freq>SCSP_MAXFREQ) chan[i].freq=SCSP_MAXFREQ;
      if (chan[i].keyOn) {
        chan[i].keyOff=false;
        // nota nova: se a voz já estava ligada, desliga antes (o SCSP ignora key on numa voz que não está em release)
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
        writeSlot(i,0x10);
      }
      chan[i].freqChanged=false;
    }
  }
  // KYONEX: executa o key on/off de todas as vozes de uma vez
  if (anyOff) rWrite(0,slotReg(0,0)|0x1000);
  for (int i=0; i<32; i++) {
    if (chan[i].keyOn) {
      chan[i].kyonb=true;
      writeAllSlot(i);
      chan[i].keyOn=false;
      anyOn=true;
    }
  }
  if (anyOn) rWrite(0,slotReg(0,0)|0x1000);
}

int DivPlatformSCSP::dispatch(DivCommand c) {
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
      // envelope: o do instrumento (macros EX1/EX2) ou o padrão (ataque instantâneo, sem decaimento, soltura curta)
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
          writeSlot(c.chan,0x0c);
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
      writeSlot(c.chan,0x16);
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
        case SCSP_P_AR: ch.env1=(ch.env1&~0x001f)|(v&31); reg=0x08; break;
        case SCSP_P_D1R: ch.env1=(ch.env1&~0x07c0)|((v&31)<<6); reg=0x08; break;
        case SCSP_P_D2R: ch.env1=(ch.env1&~0xf800)|((v&31)<<11); reg=0x08; break;
        case SCSP_P_EGHOLD: ch.env1=(ch.env1&~0x0020)|((v&1)<<5); reg=0x08; break;
        case SCSP_P_RR: ch.env2=(ch.env2&~0x001f)|(v&31); reg=0x0a; break;
        case SCSP_P_DL: ch.env2=(ch.env2&~0x03e0)|((v&31)<<5); reg=0x0a; break;
        case SCSP_P_KRS: ch.env2=(ch.env2&~0x3c00)|((v&15)<<10); reg=0x0a; break;
        case SCSP_P_LPSLNK: ch.env2=(ch.env2&~0x4000)|((v&1)<<14); reg=0x0a; break;
        // LFO
        case SCSP_P_LFOF: ch.lfof=v&31; reg=0x12; break;
        case SCSP_P_PLFOWS: ch.plfows=v&3; reg=0x12; break;
        case SCSP_P_PLFOS: ch.plfos=v&7; reg=0x12; break;
        case SCSP_P_ALFOWS: ch.alfows=v&3; reg=0x12; break;
        case SCSP_P_ALFOS: ch.alfos=v&7; reg=0x12; break;
        case SCSP_P_LFORE: ch.lfore=v&1; reg=0x12; break;
        // FM entre slots
        case SCSP_P_MDL: ch.mdl=v&15; reg=0x0e; break;
        case SCSP_P_MDXSL: ch.mdxsl=v&63; reg=0x0e; break;
        case SCSP_P_MDYSL: ch.mdysl=v&63; reg=0x0e; break;
        // saídas
        case SCSP_P_DISDL: ch.disdl=v&7; reg=0x16; break;
        case SCSP_P_DIPAN:
          ch.dipan=v&31;
          // panorama do Furnace aproximado, para a tela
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
          reg=0x16;
          break;
        case SCSP_P_EFSDL: ch.efsdl=v&7; reg=0x16; break;
        case SCSP_P_EFPAN: ch.efpan=v&31; reg=0x16; break;
        case SCSP_P_ISEL: ch.isel=v&15; reg=0x14; break;
        case SCSP_P_IMXL: ch.imxl=v&7; reg=0x14; break;
        // amostra
        case SCSP_P_LPCTL: ch.lpctl=(v>=4)?-1:(v&3); reg=0x00; break;
        case SCSP_P_SSCTL: ch.ssctl=v&3; reg=0x00; break;
        case SCSP_P_SBCTL: ch.sbctl=v&3; reg=0x00; break;
        case SCSP_P_STWINH: ch.stwinh=v&1; reg=0x0c; break;
        case SCSP_P_SDIR: ch.sdir=v&1; reg=0x0c; break;
        case SCSP_P_MVOL:
          mvol=v&15;
          rWrite(0x400,mvol);
          break;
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

void DivPlatformSCSP::muteChannel(int ch, bool mute) {
  isMuted[ch]=mute;
  if (mute) {
    muteMask|=1U<<ch;
  } else {
    muteMask&=~(1U<<ch);
  }
}

void DivPlatformSCSP::forceIns() {
  for (int i=0; i<32; i++) {
    chan[i].insChanged=true;
    chan[i].freqChanged=true;
    for (int r=0x02; r<=0x16; r+=2) writeSlot(i,r);
  }
}

SharedChannel* DivPlatformSCSP::getChanState(int ch) {
  return &chan[ch];
}

DivMacroInt* DivPlatformSCSP::getChanMacroInt(int ch) {
  return &chan[ch].std;
}

unsigned short DivPlatformSCSP::getPan(int ch) {
  return (chan[ch].panL<<8)|chan[ch].panR;
}

DivDispatchOscBuffer* DivPlatformSCSP::getOscBuffer(int ch) {
  return oscBuf[ch];
}

void DivPlatformSCSP::reset() {
  writes.clear();
  memset(regPool,0,sizeof(regPool));
  scspcore_reset(core,sampleMem);
  for (int i=0; i<32; i++) {
    chan[i]=DivPlatformSCSP::Channel(parent->song.compatFlags.linearPitch);
    chan[i].std.setEngine(parent);
  }
  // DSP: área de trabalho zerada, programa e coeficientes da configuração do sistema
  if (dspOn && dspBase<SCSP_RAM) memset(sampleMem+dspBase,0,SCSP_RAM-dspBase);
  rWrite(0x400,mvol);
  if (dspOn) {
    rWrite(0x402,((dspRbl&3)<<7)|((dspBase>>13)&0x7f));
    for (size_t i=0; i<dspRegs.size(); i++) rWrite(0x700+i*2,dspRegs[i]);
  }
  for (int i=0; i<32; i++) {
    for (int r=0x02; r<=0x16; r+=2) writeSlot(i,r);
    writeSlot(i,0);
  }
  rWrite(0,slotReg(0,0)|0x1000);
}

int DivPlatformSCSP::getOutputCount() {
  return 2;
}

bool DivPlatformSCSP::hasSoftPan(int ch) {
  return true;
}

void DivPlatformSCSP::notifyInsChange(int ins) {
  for (int i=0; i<32; i++) {
    if (chan[i].ins==ins) chan[i].insChanged=true;
  }
}

void DivPlatformSCSP::notifyInsDeletion(void* ins) {
  for (int i=0; i<32; i++) chan[i].std.notifyInsDeletion((DivInstrument*)ins);
}

void DivPlatformSCSP::notifyPitchTable(int sample) {
  samplePitchTable.update<Channel>(chan,32,parent->song.tuning,chipClock,CHIP_FREQBASE,SCSP_MAXFREQ,false,parent->song.compatFlags.linearPitch,sample);
}

unsigned int DivPlatformSCSP::getMaxFreq(int ch) {
  return SCSP_MAXFREQ;
}

void DivPlatformSCSP::poke(unsigned int addr, unsigned short val) {
  rWrite(addr&0xffe,val);
}

void DivPlatformSCSP::poke(std::vector<DivRegWrite>& wlist) {
  for (DivRegWrite& i: wlist) rWrite(i.addr&0xffe,i.val);
}

unsigned char* DivPlatformSCSP::getRegisterPool() {
  return (unsigned char*)regPool;
}

int DivPlatformSCSP::getRegisterPoolSize() {
  return 0x800;
}

int DivPlatformSCSP::getRegisterPoolDepth() {
  return 16;
}

const void* DivPlatformSCSP::getSampleMem(int index) {
  return index==0?sampleMem:NULL;
}

size_t DivPlatformSCSP::getSampleMemCapacity(int index) {
  return index==0?SCSP_RAM:0;
}

size_t DivPlatformSCSP::getSampleMemUsage(int index) {
  return index==0?sampleMemLen:0;
}

bool DivPlatformSCSP::isSampleLoaded(int index, int sample) {
  if (index!=0) return false;
  if (sample<0 || sample>=32768) return false;
  return sampleLoaded[sample];
}

const DivMemoryComposition* DivPlatformSCSP::getMemCompo(int index) {
  if (index!=0) return NULL;
  return &memCompo;
}

void DivPlatformSCSP::renderSamples(int sysID) {
  memset(sampleMem,0,SCSP_RAM);
  memset(sampleOff,0,32768*sizeof(unsigned int));
  memset(sampleLoaded,0,32768*sizeof(bool));

  memCompo=DivMemoryComposition();
  memCompo.name="Sound RAM";
  memCompo.entries.push_back(DivMemoryEntry(DIV_MEMORY_RESERVED,"68000 program (SSF)",-1,0,SCSP_SAMPLES));

  size_t limit=dspOn?dspBase:SCSP_RAM;
  size_t memPos=SCSP_SAMPLES;
  for (int i=0; i<parent->song.sampleLen; i++) {
    DivSample* s=parent->song.sample[i];
    if (!s->renderOn[0][sysID]) continue;
    if (s->samples<1) continue;
    bool is8=(s->depth==DIV_SAMPLE_DEPTH_8BIT && s->data8!=NULL);
    if (!is8 && s->data16==NULL) continue;
    // LSA/LEA têm 16 bits: no máximo 65535 amostras
    unsigned int len=s->samples;
    if (len>0xffff) {
      logW("SCSP: sample %d is longer than 65535 samples; cutting",i);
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
        switch (s->loopMode) {
          case DIV_SAMPLE_LOOP_BACKWARD: lp=2; break;
          case DIV_SAMPLE_LOOP_PINGPONG: lp=3; break;
          default: lp=1; break;
        }
      }
    }
    size_t bytes=is8?len:len*2;
    // endereço par (as amostras de 16 bits precisam)
    size_t need=(bytes+1)&~1;
    if (memPos+need>limit) {
      logW("out of SCSP sound RAM for sample %d!",i);
      break;
    }
    if (is8) {
      for (unsigned int j=0; j<len; j++) sampleMem[(memPos+j)^1]=(unsigned char)s->data8[j];
    } else {
      short* d=(short*)(sampleMem+memPos);
      for (unsigned int j=0; j<len; j++) d[j]=s->data16[j];
    }
    sampleOff[i]=memPos;
    sampleLen[i]=len;
    sampleLoopS[i]=ls;
    // sem loop: toca até o fim (LEA = tamanho)
    sampleLoopE[i]=lp?le:len;
    sampleFmt[i]=(is8?1:0)|(lp<<1);
    sampleLoaded[i]=true;
    memCompo.entries.push_back(DivMemoryEntry(DIV_MEMORY_SAMPLE,"Sample",i,memPos,memPos+need));
    memPos+=need;
  }
  sampleMemLen=memPos;
  if (dspOn && dspBase<SCSP_RAM) memCompo.entries.push_back(DivMemoryEntry(DIV_MEMORY_RESERVED,"DSP ring buffer",-1,dspBase,SCSP_RAM));
  memCompo.capacity=SCSP_RAM;
  memCompo.used=sampleMemLen;
}

void DivPlatformSCSP::setFlags(const DivConfig& flags) {
  // DSP: o programa (MPRO), os coeficientes (COEF) e os endereços (MADRS) de uma música importada, em hexadecimal a
  // partir de 700h; o buffer fica no fim da RAM, com o tamanho do RBL (0-3: 16, 32, 64 ou 128KB)
  dspOn=flags.getBool("dsp",false);
  dspRbl=flags.getInt("dspRbl",0)&3;
  mvol=flags.getInt("mvol",15)&15;
  dspRegs.clear();
  String rs=flags.getString("dspRegs","");
  size_t p=0;
  while (p<rs.size() && dspRegs.size()<0x280) {
    size_t q=rs.find(',',p);
    if (q==String::npos) q=rs.size();
    dspRegs.push_back((unsigned short)strtoul(rs.substr(p,q-p).c_str(),NULL,16));
    p=q+1;
  }
  dspBase=SCSP_RAM-(0x4000U<<dspRbl);
  chipClock=44100*32;
  CHECK_CUSTOM_CLOCK;
  rate=44100;
  for (int i=0; i<32; i++) oscBuf[i]->setRate(rate);
  memCompo.capacity=SCSP_RAM;
  notifyPitchTable();
}

int DivPlatformSCSP::init(DivEngine* p, int channels, int sugRate, const DivConfig& flags) {
  parent=p;
  samplePitchTable.init(parent);
  dumpWrites=false;
  skipRegisterWrites=false;
  muteMask=0;
  for (int i=0; i<32; i++) {
    isMuted[i]=false;
    oscBuf[i]=new DivDispatchOscBuffer;
  }
  sampleMem=new unsigned char[SCSP_RAM];
  memset(sampleMem,0,SCSP_RAM);
  sampleMemLen=SCSP_SAMPLES;
  core=scspcore_new(sampleMem);
  setFlags(flags);
  reset();
  return 32;
}

void DivPlatformSCSP::quit() {
  scspcore_free(core);
  core=NULL;
  delete[] sampleMem;
  for (int i=0; i<32; i++) delete oscBuf[i];
}

DivPlatformSCSP::DivPlatformSCSP():
  DivDispatch(),
  muteMask(0),
  core(NULL),
  mvol(15),
  dspOn(false),
  dspRbl(0),
  dspBase(SCSP_RAM-0x4000) {
  sampleOff=new unsigned int[32768];
  sampleLen=new unsigned int[32768];
  sampleFmt=new unsigned char[32768];
  sampleLoopS=new unsigned int[32768];
  sampleLoopE=new unsigned int[32768];
  sampleLoaded=new bool[32768];
}

DivPlatformSCSP::~DivPlatformSCSP() {
  delete[] sampleOff;
  delete[] sampleLen;
  delete[] sampleFmt;
  delete[] sampleLoopS;
  delete[] sampleLoopE;
  delete[] sampleLoaded;
  samplePitchTable.destroy<Channel>(chan,32);
}
