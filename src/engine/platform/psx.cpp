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

// Registro Gamer: Sony PlayStation SPU.
// the core follows the hardware description in psx-spx (ADPCM blocks of 28 samples,
// ADSR envelope, 14-bit pitch where 1000h = 44100Hz). samples are encoded to the
// SPU ADPCM format when rendered, with the loop aligned to a block.

#include "psx.h"
#include "../engine.h"
#include "../../ta-log.h"
#include <math.h>

#define CHIP_FREQBASE 131072

#define PSX_RAM 0x80000
#define PSX_SILENCE 0x1000
#define PSX_SAMPLES 0x1010

#define rWrite(a,v) if (!skipRegisterWrites) {writes.push(QueuedWrite(a,v)); regPool[((a)>>1)&0x1ff]=(v); if (dumpWrites) {addWrite(a,v);} }
#define vWrite(c,a,v) rWrite(((c)<<4)+(a),v)

static const int psxF0[5]={0,60,115,98,122};
static const int psxF1[5]={0,0,-52,-55,-60};

// reverb: os exemplos do psx-spx ("SPU Reverb Examples"; os mesmos da biblioteca da Sony): tamanho da área em bytes e os
// 32 registradores 1C0h-1FEh (dAPF1 dAPF2 vIIR vCOMB1-4 vWALL vAPF1 vAPF2 mLSAME mRSAME mLCOMB1 mRCOMB1 mLCOMB2 mRCOMB2
// dLSAME dRSAME mLDIFF mRDIFF mLCOMB3 mRCOMB3 mLCOMB4 mRCOMB4 dLDIFF dRDIFF mLAPF1 mRAPF1 mLAPF2 mRAPF2 vLIN vRIN)
static const unsigned int psxReverbSize[10]={0x26c0,0x1f40,0x4840,0x6fe0,0xade0,0x3c00,0xf6c0,0x18040,0x18040,0x10};
static const unsigned short psxReverbPreset[10][32]={
  {0x007D,0x005B,0x6D80,0x54B8,0xBED0,0x0000,0x0000,0xBA80,0x5800,0x5300,0x04D6,0x0333,0x03F0,0x0227,0x0374,0x01EF,
   0x0334,0x01B5,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x01B4,0x0136,0x00B8,0x005C,0x8000,0x8000},
  {0x0033,0x0025,0x70F0,0x4FA8,0xBCE0,0x4410,0xC0F0,0x9C00,0x5280,0x4EC0,0x03E4,0x031B,0x03A4,0x02AF,0x0372,0x0266,
   0x031C,0x025D,0x025C,0x018E,0x022F,0x0135,0x01D2,0x00B7,0x018F,0x00B5,0x00B4,0x0080,0x004C,0x0026,0x8000,0x8000},
  {0x00B1,0x007F,0x70F0,0x4FA8,0xBCE0,0x4510,0xBEF0,0xB4C0,0x5280,0x4EC0,0x0904,0x076B,0x0824,0x065F,0x07A2,0x0616,
   0x076C,0x05ED,0x05EC,0x042E,0x050F,0x0305,0x0462,0x02B7,0x042F,0x0265,0x0264,0x01B2,0x0100,0x0080,0x8000,0x8000},
  {0x00E3,0x00A9,0x6F60,0x4FA8,0xBCE0,0x4510,0xBEF0,0xA680,0x5680,0x52C0,0x0DFB,0x0B58,0x0D09,0x0A3C,0x0BD9,0x0973,
   0x0B59,0x08DA,0x08D9,0x05E9,0x07EC,0x04B0,0x06EF,0x03D2,0x05EA,0x031D,0x031C,0x0238,0x0154,0x00AA,0x8000,0x8000},
  {0x01A5,0x0139,0x6000,0x5000,0x4C00,0xB800,0xBC00,0xC000,0x6000,0x5C00,0x15BA,0x11BB,0x14C2,0x10BD,0x11BC,0x0DC1,
   0x11C0,0x0DC3,0x0DC0,0x09C1,0x0BC4,0x07C1,0x0A00,0x06CD,0x09C2,0x05C1,0x05C0,0x041A,0x0274,0x013A,0x8000,0x8000},
  {0x0017,0x0013,0x70F0,0x4FA8,0xBCE0,0x4510,0xBEF0,0x8500,0x5F80,0x54C0,0x0371,0x02AF,0x02E5,0x01DF,0x02B0,0x01D7,
   0x0358,0x026A,0x01D6,0x011E,0x012D,0x00B1,0x011F,0x0059,0x01A0,0x00E3,0x0058,0x0040,0x0028,0x0014,0x8000,0x8000},
  {0x033D,0x0231,0x7E00,0x5000,0xB400,0xB000,0x4C00,0xB000,0x6000,0x5400,0x1ED6,0x1A31,0x1D14,0x183B,0x1BC2,0x16B2,
   0x1A32,0x15EF,0x15EE,0x1055,0x1334,0x0F2D,0x11F6,0x0C5D,0x1056,0x0AE1,0x0AE0,0x07A2,0x0464,0x0232,0x8000,0x8000},
  {0x0001,0x0001,0x7FFF,0x7FFF,0x0000,0x0000,0x0000,0x8100,0x0000,0x0000,0x1FFF,0x0FFF,0x1005,0x0005,0x0000,0x0000,
   0x1005,0x0005,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x1004,0x1002,0x0004,0x0002,0x8000,0x8000},
  {0x0001,0x0001,0x7FFF,0x7FFF,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x1FFF,0x0FFF,0x1005,0x0005,0x0000,0x0000,
   0x1005,0x0005,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x1004,0x1002,0x0004,0x0002,0x8000,0x8000},
  {0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x0001,0x0001,0x0001,0x0001,0x0001,0x0001,
   0x0000,0x0000,0x0001,0x0001,0x0001,0x0001,0x0001,0x0001,0x0000,0x0000,0x0001,0x0001,0x0001,0x0001,0x0000,0x0000}
};

const char* regCheatSheetPSX[]={
  "VxVolL", "x*10+0",
  "VxVolR", "x*10+2",
  "VxPitch", "x*10+4",
  "VxStart", "x*10+6",
  "VxADSR1", "x*10+8",
  "VxADSR2", "x*10+A",
  "VxLevel", "x*10+C",
  "VxRepeat", "x*10+E",
  "MainVolL", "180",
  "MainVolR", "182",
  "KeyOn", "188",
  "KeyOff", "18C",
  "Noise", "194",
  "ReverbVolL", "184",
  "ReverbVolR", "186",
  "Reverb", "198",
  "EndX", "19C",
  "ReverbBase", "1A2",
  "Control", "1AA",
  "ReverbRegs", "1C0-1FE",
  NULL
};

const char** DivPlatformPSX::getRegisterSheet() {
  return regCheatSheetPSX;
}

// ---------------- SPU core ----------------

void PSXSPUCore::reset() {
  memset(regs,0,sizeof(regs));
  memset(v,0,sizeof(v));
  endx=0;
  rvAddr=0;
  rvInL=rvInR=rvOutL=rvOutR=0;
  rvOdd=false;
}

// área do reverb: endereços relativos ao endereço atual, dando a volta dentro de ESA*8..7FFFFh
static inline unsigned int psxRvWrap(unsigned int base, unsigned int a) {
  unsigned int size=0x80000-base;
  if (size==0) return base;
  return base+((a-base)%size);
}

int PSXSPUCore::rvRead(unsigned int off) {
  unsigned int base=((unsigned int)regs[0x1a2>>1]<<3)&0x7fffe;
  unsigned int a=psxRvWrap(base,base+((rvAddr-base+off)&0x7ffff))&0x7fffe;
  return (short)(ram[a]|(ram[a+1]<<8));
}

void PSXSPUCore::rvWrite(unsigned int off, int val) {
  if (val>32767) val=32767;
  if (val<-32768) val=-32768;
  unsigned int base=((unsigned int)regs[0x1a2>>1]<<3)&0x7fffe;
  unsigned int a=psxRvWrap(base,base+((rvAddr-base+off)&0x7ffff))&0x7fffe;
  ram[a]=val&0xff;
  ram[a+1]=(val>>8)&0xff;
}

// um passo do reverb (22050Hz), as duas metades juntas (no chip: esquerda num ciclo de 44100Hz e direita no seguinte)
void PSXSPUCore::reverb(int inL, int inR) {
  const unsigned short* r=&regs[0x1c0>>1];
  #define RA(k) ((unsigned int)r[k]<<3)
  #define RV(k) ((int)(short)r[k])
  bool master=regs[0x1aa>>1]&0x80;
  int vIIR=RV(2), vWALL=RV(7), vAPF1=RV(8), vAPF2=RV(9);
  int Lin=(RV(30)*inL)>>15;
  int Rin=(RV(31)*inR)>>15;
  if (master) {
    // reflexão do mesmo lado e do outro lado
    int lsP=rvRead(RA(10)-2), rsP=rvRead(RA(11)-2), ldP=rvRead(RA(18)-2), rdP=rvRead(RA(19)-2);
    rvWrite(RA(10),(((Lin+((rvRead(RA(16))*vWALL)>>15)-lsP)*vIIR)>>15)+lsP);
    rvWrite(RA(11),(((Rin+((rvRead(RA(17))*vWALL)>>15)-rsP)*vIIR)>>15)+rsP);
    rvWrite(RA(18),(((Lin+((rvRead(RA(25))*vWALL)>>15)-ldP)*vIIR)>>15)+ldP);
    rvWrite(RA(19),(((Rin+((rvRead(RA(24))*vWALL)>>15)-rdP)*vIIR)>>15)+rdP);
  }
  // eco inicial (pente) e os dois passa-tudo
  int Lout=(RV(3)*rvRead(RA(12))+RV(4)*rvRead(RA(14))+RV(5)*rvRead(RA(20))+RV(6)*rvRead(RA(22)))>>15;
  int Rout=(RV(3)*rvRead(RA(13))+RV(4)*rvRead(RA(15))+RV(5)*rvRead(RA(21))+RV(6)*rvRead(RA(23)))>>15;
  int t=rvRead(RA(26)-RA(0));
  Lout-=(vAPF1*t)>>15; if (master) rvWrite(RA(26),Lout); Lout=((Lout*vAPF1)>>15)+t;
  t=rvRead(RA(27)-RA(0));
  Rout-=(vAPF1*t)>>15; if (master) rvWrite(RA(27),Rout); Rout=((Rout*vAPF1)>>15)+t;
  t=rvRead(RA(28)-RA(1));
  Lout-=(vAPF2*t)>>15; if (master) rvWrite(RA(28),Lout); Lout=((Lout*vAPF2)>>15)+t;
  t=rvRead(RA(29)-RA(1));
  Rout-=(vAPF2*t)>>15; if (master) rvWrite(RA(29),Rout); Rout=((Rout*vAPF2)>>15)+t;
  if (Lout>32767) Lout=32767;
  if (Lout<-32768) Lout=-32768;
  if (Rout>32767) Rout=32767;
  if (Rout<-32768) Rout=-32768;
  rvOutL=(Lout*(int)(short)regs[0x184>>1])>>15;
  rvOutR=(Rout*(int)(short)regs[0x186>>1])>>15;
  // próximo endereço
  unsigned int base=((unsigned int)regs[0x1a2>>1]<<3)&0x7fffe;
  rvAddr=(rvAddr+2)&0x7fffe;
  if (rvAddr<base) rvAddr=base;
  #undef RA
  #undef RV
}

void PSXSPUCore::decode(Voice& vo) {
  unsigned int a=vo.addr&(PSX_RAM-16);
  unsigned char hdr=ram[a];
  int shift=hdr&15;
  int filter=(hdr>>4)&7;
  if (shift>12) shift=9;
  if (filter>4) filter=4;
  vo.flags=ram[a+1];
  if (vo.flags&4) vo.repeat=a;
  for (int i=0; i<28; i++) {
    int nib=(ram[a+2+(i>>1)]>>((i&1)<<2))&15;
    int t=((short)(nib<<12))>>shift;
    int s=t+((vo.s1*psxF0[filter]+vo.s2*psxF1[filter]+32)>>6);
    if (s>32767) s=32767;
    if (s<-32768) s=-32768;
    vo.s2=vo.s1;
    vo.s1=s;
    vo.dec[i]=s;
  }
}

void PSXSPUCore::keyOn(int i) {
  Voice& vo=v[i];
  vo.addr=(unsigned int)regs[(i<<3)+3]<<3;
  vo.repeat=vo.addr;
  vo.counter=0;
  vo.pos=0;
  vo.s1=0;
  vo.s2=0;
  vo.phase=1;
  vo.level=0;
  vo.wait=0;
  vo.on=true;
  endx&=~(1<<i);
  decode(vo);
  vo.hist[0]=vo.hist[1]=vo.hist[2]=0;
  vo.hist[3]=vo.dec[0];
}

void PSXSPUCore::keyOff(int i) {
  if (v[i].phase!=0) {
    v[i].phase=4;
    v[i].wait=0;
  }
}

void PSXSPUCore::write(unsigned short addr, unsigned short val) {
  unsigned short r=(addr>>1)&0x1ff;
  regs[r]=val;
  switch (addr&0x3fe) {
    case 0x188: for (int i=0; i<16; i++) if (val&(1<<i)) keyOn(i); break;
    case 0x18a: for (int i=0; i<8; i++) if (val&(1<<i)) keyOn(16+i); break;
    case 0x18c: for (int i=0; i<16; i++) if (val&(1<<i)) keyOff(i); break;
    case 0x18e: for (int i=0; i<8; i++) if (val&(1<<i)) keyOff(16+i); break;
    case 0x1a2: rvAddr=((unsigned int)val<<3)&0x7fffe; break;
    default: break;
  }
}

void PSXSPUCore::advance(int i) {
  Voice& vo=v[i];
  vo.pos++;
  if (vo.pos>=28) {
    vo.pos=0;
    if (vo.flags&1) {
      endx|=(1<<i);
      if (vo.flags&2) {
        vo.addr=vo.repeat;
      } else {
        // end without repeat: the voice goes silent
        vo.phase=0;
        vo.level=0;
        vo.on=false;
        vo.addr=vo.repeat;
      }
    } else {
      vo.addr=(vo.addr+16)&(PSX_RAM-1);
    }
    decode(vo);
  }
  vo.hist[0]=vo.hist[1];
  vo.hist[1]=vo.hist[2];
  vo.hist[2]=vo.hist[3];
  vo.hist[3]=vo.dec[vo.pos];
}

// one step of the ADSR envelope (psx-spx "SPU ADSR Envelope")
void PSXSPUCore::envelope(int i) {
  Voice& vo=v[i];
  if (vo.phase==0) return;
  unsigned short a1=regs[(i<<3)+4];
  unsigned short a2=regs[(i<<3)+5];
  bool expo=false, decrease=false;
  int shift=0, step=0;
  switch (vo.phase) {
    case 1: // attack
      expo=a1&0x8000;
      shift=(a1>>10)&31;
      step=7-((a1>>8)&3);
      break;
    case 2: // decay
      expo=true;
      decrease=true;
      shift=((a1>>4)&15)<<2;
      step=-8;
      break;
    case 3: // sustain
      expo=a2&0x8000;
      decrease=a2&0x4000;
      shift=(a2>>8)&31;
      step=decrease?(-8+((a2>>6)&3)):(7-((a2>>6)&3));
      break;
    case 4: // release
      expo=a2&0x20;
      decrease=true;
      shift=a2&31;
      step=-8;
      break;
  }
  if (vo.wait>0) {
    vo.wait--;
  } else {
    int cycles=1<<MAX(0,shift-11);
    int stepv=step<<MAX(0,11-shift);
    if (expo && !decrease && vo.level>0x6000) cycles*=4;
    if (expo && decrease) stepv=(stepv*vo.level)>>15;
    vo.wait=cycles-1;
    vo.level+=stepv;
    if (vo.level>0x7fff) vo.level=0x7fff;
    if (vo.level<0) vo.level=0;
  }
  switch (vo.phase) {
    case 1:
      if (vo.level>=0x7fff) {
        vo.phase=2;
        vo.wait=0;
      }
      break;
    case 2:
      if (vo.level<=(int)(((a1&15)+1)<<11)) {
        vo.phase=3;
        vo.wait=0;
      }
      break;
    case 4:
      if (vo.level<=0) {
        vo.phase=0;
        vo.on=false;
      }
      break;
  }
}

static inline int psxVol(unsigned short r) {
  // fixed volume: bit 15 clear, 15-bit signed value (only the fixed mode is used here)
  if (r&0x8000) return 0x3fff;
  return ((short)(r<<1))>>1;
}

void PSXSPUCore::tick(int& outL, int& outR, int* chOut) {
  int mixL=0, mixR=0, revL=0, revR=0;
  unsigned int eon=regs[0x198>>1]|((unsigned int)(regs[0x19a>>1]&0xff)<<16);
  for (int i=0; i<24; i++) {
    Voice& vo=v[i];
    if (!vo.on) {
      chOut[i]=0;
      continue;
    }
    // linear interpolation between the last two samples
    int frac=vo.counter&0xfff;
    int smp=vo.hist[2]+(((vo.hist[3]-vo.hist[2])*frac)>>12);
    envelope(i);
    smp=(smp*vo.level)>>15;
    chOut[i]=smp;
    int sl=(smp*psxVol(regs[(i<<3)+0]))>>14;
    int sr=(smp*psxVol(regs[(i<<3)+1]))>>14;
    mixL+=sl;
    mixR+=sr;
    if (eon&(1<<i)) {
      revL+=sl;
      revR+=sr;
    }
    int pitch=regs[(i<<3)+2];
    if (pitch>0x3fff) pitch=0x3fff;
    vo.counter+=pitch;
    while (vo.counter>=0x1000) {
      vo.counter-=0x1000;
      advance(i);
      if (!vo.on) break;
    }
  }
  // reverb a 22050Hz: entra a média de dois quadros, a saída fica valendo nos dois
  if (revL>32767) revL=32767;
  if (revL<-32768) revL=-32768;
  if (revR>32767) revR=32767;
  if (revR<-32768) revR=-32768;
  if (rvOdd) {
    reverb((rvInL+revL)>>1,(rvInR+revR)>>1);
  } else {
    rvInL=revL;
    rvInR=revR;
  }
  rvOdd=!rvOdd;
  mixL+=rvOutL;
  mixR+=rvOutR;
  if (!(regs[0x1aa>>1]&0x4000)) {
    mixL=0;
    mixR=0;
  }
  // the level measured against Highly Experimental/aopsf playing the same registers
  outL=(((mixL*psxVol(regs[0x180>>1]))>>14)*177)>>7;
  outR=(((mixR*psxVol(regs[0x182>>1]))>>14)*177)>>7;
}

// ---------------- dispatch ----------------

void DivPlatformPSX::acquire(short** buf, size_t len) {
  for (int i=0; i<24; i++) oscBuf[i]->begin(len);
  while (!writes.empty()) {
    QueuedWrite w=writes.front();
    spu.write(w.addr,w.val);
    writes.pop();
  }
  int chOut[24];
  for (size_t h=0; h<len; h++) {
    int l, r;
    spu.tick(l,r,chOut);
    if (l>32767) l=32767;
    if (l<-32768) l=-32768;
    if (r>32767) r=32767;
    if (r<-32768) r=-32768;
    buf[0][h]=l;
    buf[1][h]=r;
    for (int i=0; i<24; i++) oscBuf[i]->putSample(h,chOut[i]>>1);
  }
  for (int i=0; i<24; i++) oscBuf[i]->end(len);
}

void DivPlatformPSX::writeOutVol(int ch) {
  int v=isMuted[ch]?0:(chan[ch].outVol*0x3fff/127);
  vWrite(ch,0,(v*chan[ch].panL/255)&0x3fff);
  vWrite(ch,2,(v*chan[ch].panR/255)&0x3fff);
}

void DivPlatformPSX::tick(bool sysTick) {
  konMask=0;
  koffMask=0;
  for (int i=0; i<24; i++) {
    chan[i].std.next();
    if (chan[i].std.vol.had) {
      chan[i].outVol=((chan[i].vol&0x7f)*MIN(chan[i].macroVolMul,chan[i].std.vol.val))/chan[i].macroVolMul;
      writeOutVol(i);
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
    if (chan[i].std.panL.had) {
      chan[i].panL=chan[i].std.panL.val&255;
      writeOutVol(i);
    }
    if (chan[i].std.ex1.had) {
      chan[i].adsr1=chan[i].std.ex1.val&0xffff;
      if (!chan[i].keyOn) vWrite(i,8,chan[i].adsr1);
    }
    if (chan[i].std.ex2.had) {
      chan[i].adsr2=chan[i].std.ex2.val&0xffff;
      if (!chan[i].keyOn) vWrite(i,10,chan[i].adsr2);
    }
    if (chan[i].std.panR.had) {
      chan[i].panR=chan[i].std.panR.val&255;
      writeOutVol(i);
    }
    // EX3: reverb desta voz (1 = liga, 0 = desliga)
    if (chan[i].std.ex3.had) {
      chan[i].reverb=chan[i].std.ex3.val&1;
    }
    if (chan[i].freqChanged || chan[i].keyOn || chan[i].keyOff) {
      chan[i].freq=chan[i].calcFreq();
      if (chan[i].freq<0) chan[i].freq=0;
      if (chan[i].freq>0x3fff) chan[i].freq=0x3fff;
      if (chan[i].keyOn) {
        unsigned int start=PSX_SILENCE;
        if (chan[i].sample>=0 && chan[i].sample<parent->song.sampleLen && sampleLoaded[chan[i].sample]) {
          start=sampleOff[chan[i].sample];
        }
        vWrite(i,6,start>>3);
        // envelope: o do instrumento (macros EX1/EX2) ou o padrão (ataque instantâneo, sustentação cheia, soltura curta)
        vWrite(i,8,chan[i].adsr1);
        vWrite(i,10,chan[i].adsr2);
        writeOutVol(i);
        konMask|=1<<i;
        chan[i].keyOn=false;
      }
      if (chan[i].keyOff) {
        koffMask|=1<<i;
        chan[i].keyOff=false;
      }
      if (chan[i].freqChanged) {
        vWrite(i,4,chan[i].freq);
        chan[i].freqChanged=false;
      }
    }
  }
  // vozes que vão para o reverb (EON)
  rvMask=0;
  for (int i=0; i<24; i++) if (chan[i].reverb) rvMask|=1U<<i;
  if (rvMask!=rvMaskWritten) {
    if ((rvMask^rvMaskWritten)&0xffff) rWrite(0x198,rvMask&0xffff);
    if ((rvMask^rvMaskWritten)>>16) rWrite(0x19a,rvMask>>16);
    rvMaskWritten=rvMask;
  }
  if (koffMask&0xffff) rWrite(0x18c,koffMask&0xffff);
  if (koffMask>>16) rWrite(0x18e,koffMask>>16);
  if (konMask&0xffff) rWrite(0x188,konMask&0xffff);
  if (konMask>>16) rWrite(0x18a,konMask>>16);
}

int DivPlatformPSX::dispatch(DivCommand c) {
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(chan[c.chan].ins,DIV_INS_AMIGA);
      chan[c.chan].macroVolMul=ins->type==DIV_INS_AMIGA?64:127;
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
      if (!ins->std.ex1Macro.len) chan[c.chan].adsr1=0x000f;
      if (!ins->std.ex2Macro.len) chan[c.chan].adsr2=0x1fc8;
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
          writeOutVol(c.chan);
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
      writeOutVol(c.chan);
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
      return 127;
      break;
    // reverb: 12xx por voz, 18xx liga/desliga a escrita no buffer, 19xx troca o tipo, 1Axx/1Bxx volume de saída
    case DIV_CMD_SNES_ECHO:
      chan[c.chan].reverb=c.value;
      break;
    // ADSR no meio da nota, um byte por vez; vale até a próxima nota (que volta ao envelope do instrumento)
    case DIV_CMD_PSX_ADSR1_HI:
      chan[c.chan].adsr1=(chan[c.chan].adsr1&0x00ff)|((c.value&0xff)<<8);
      vWrite(c.chan,8,chan[c.chan].adsr1);
      break;
    case DIV_CMD_PSX_ADSR1_LO:
      chan[c.chan].adsr1=(chan[c.chan].adsr1&0xff00)|(c.value&0xff);
      vWrite(c.chan,8,chan[c.chan].adsr1);
      break;
    case DIV_CMD_PSX_ADSR2_HI:
      chan[c.chan].adsr2=(chan[c.chan].adsr2&0x00ff)|((c.value&0xff)<<8);
      vWrite(c.chan,10,chan[c.chan].adsr2);
      break;
    case DIV_CMD_PSX_ADSR2_LO:
      chan[c.chan].adsr2=(chan[c.chan].adsr2&0xff00)|(c.value&0xff);
      vWrite(c.chan,10,chan[c.chan].adsr2);
      break;
    case DIV_CMD_SNES_ECHO_ENABLE:
      rvMaster=c.value;
      rWrite(0x1aa,rvMaster?0xc080:0xc000);
      break;
    case DIV_CMD_SNES_ECHO_DELAY:
      if (c.value<10) {
        reverbApplyPreset(c.value);
        for (int i=0; i<32; i++) rWrite(0x1c0+i*2,rvRegs[i]);
      }
      break;
    case DIV_CMD_SNES_ECHO_VOL_LEFT:
      rvVolL=(short)((signed char)c.value*256);
      rWrite(0x184,(unsigned short)rvVolL);
      break;
    case DIV_CMD_SNES_ECHO_VOL_RIGHT:
      rvVolR=(short)((signed char)c.value*256);
      rWrite(0x186,(unsigned short)rvVolR);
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

void DivPlatformPSX::muteChannel(int ch, bool mute) {
  isMuted[ch]=mute;
  writeOutVol(ch);
}

void DivPlatformPSX::forceIns() {
  for (int i=0; i<24; i++) {
    chan[i].insChanged=true;
    chan[i].freqChanged=true;
    writeOutVol(i);
  }
}

SharedChannel* DivPlatformPSX::getChanState(int ch) {
  return &chan[ch];
}

DivMacroInt* DivPlatformPSX::getChanMacroInt(int ch) {
  return &chan[ch].std;
}

unsigned short DivPlatformPSX::getPan(int ch) {
  return (chan[ch].panL<<8)|chan[ch].panR;
}

DivDispatchOscBuffer* DivPlatformPSX::getOscBuffer(int ch) {
  return oscBuf[ch];
}

void DivPlatformPSX::reset() {
  writes.clear();
  memset(regPool,0,sizeof(regPool));
  spu.ram=sampleMem;
  spu.reset();
  for (int i=0; i<24; i++) {
    chan[i]=DivPlatformPSX::Channel(parent->song.compatFlags.linearPitch);
    chan[i].std.setEngine(parent);
  }
  rvMaskWritten=0;
  rvMask=0;
  // reverb: área de trabalho zerada (sem lixo no começo) e a configuração do sistema
  if (rvOn && rvBase*8<PSX_RAM) memset(sampleMem+rvBase*8,0,PSX_RAM-rvBase*8);
  rWrite(0x1aa,(rvOn && rvMaster)?0xc080:0xc000); // SPU on, unmuted (+ reverb)
  rWrite(0x180,0x3fff); // main volume
  rWrite(0x182,0x3fff);
  rWrite(0x184,rvOn?(unsigned short)rvVolL:0); // reverb out
  rWrite(0x186,rvOn?(unsigned short)rvVolR:0);
  rWrite(0x190,0); // pitch modulation
  rWrite(0x192,0);
  rWrite(0x194,0); // noise
  rWrite(0x196,0);
  rWrite(0x198,0); // reverb
  rWrite(0x19a,0);
  if (rvOn) {
    rWrite(0x1a2,rvBase);
    for (int i=0; i<32; i++) rWrite(0x1c0+i*2,rvRegs[i]);
  }
  for (int i=0; i<24; i++) {
    vWrite(i,0,0);
    vWrite(i,2,0);
    vWrite(i,4,0x1000);
    vWrite(i,6,PSX_SILENCE>>3);
    vWrite(i,8,0x000f);
    vWrite(i,10,0x1fc8);
  }
  rWrite(0x18c,0xffff);
  rWrite(0x18e,0x00ff);
}

int DivPlatformPSX::getOutputCount() {
  return 2;
}

bool DivPlatformPSX::hasSoftPan(int ch) {
  return true;
}

void DivPlatformPSX::notifyInsChange(int ins) {
  for (int i=0; i<24; i++) {
    if (chan[i].ins==ins) chan[i].insChanged=true;
  }
}

void DivPlatformPSX::notifyInsDeletion(void* ins) {
  for (int i=0; i<24; i++) chan[i].std.notifyInsDeletion((DivInstrument*)ins);
}

void DivPlatformPSX::notifyPitchTable(int sample) {
  samplePitchTable.update<Channel>(chan,24,parent->song.tuning,chipClock,CHIP_FREQBASE,0x3fff,false,parent->song.compatFlags.linearPitch,sample);
}

unsigned int DivPlatformPSX::getMaxFreq(int ch) {
  return 0x3fff;
}

void DivPlatformPSX::poke(unsigned int addr, unsigned short val) {
  rWrite(addr&0x3fe,val);
}

void DivPlatformPSX::poke(std::vector<DivRegWrite>& wlist) {
  for (DivRegWrite& i: wlist) rWrite(i.addr&0x3fe,i.val);
}

unsigned char* DivPlatformPSX::getRegisterPool() {
  return (unsigned char*)regPool;
}

int DivPlatformPSX::getRegisterPoolSize() {
  return 0x200;
}

int DivPlatformPSX::getRegisterPoolDepth() {
  return 16;
}

const void* DivPlatformPSX::getSampleMem(int index) {
  return index==0?sampleMem:NULL;
}

size_t DivPlatformPSX::getSampleMemCapacity(int index) {
  return index==0?PSX_RAM:0;
}

size_t DivPlatformPSX::getSampleMemUsage(int index) {
  return index==0?sampleMemLen:0;
}

bool DivPlatformPSX::isSampleLoaded(int index, int sample) {
  if (index!=0) return false;
  if (sample<0 || sample>=32768) return false;
  return sampleLoaded[sample];
}

const DivMemoryComposition* DivPlatformPSX::getMemCompo(int index) {
  if (index!=0) return NULL;
  return &memCompo;
}

// encodes 28 samples into one SPU ADPCM block, trying every filter and shift
static void psxEncodeBlock(const short* in, unsigned char* out, int& s1, int& s2, unsigned char flags) {
  long long bestErr=-1;
  int bestF=0, bestS=0;
  for (int f=0; f<5; f++) {
    for (int sh=0; sh<=12; sh++) {
      int t1=s1, t2=s2;
      long long err=0;
      for (int i=0; i<28; i++) {
        int pred=(t1*psxF0[f]+t2*psxF1[f]+32)>>6;
        int diff=in[i]-pred;
        int nib=(int)floor(((double)diff*(double)(1<<sh))/4096.0+0.5);
        if (nib>7) nib=7;
        if (nib<-8) nib=-8;
        int s=(((short)(nib<<12))>>sh)+pred;
        if (s>32767) s=32767;
        if (s<-32768) s=-32768;
        long long d=in[i]-s;
        err+=d*d;
        t2=t1;
        t1=s;
        if (bestErr>=0 && err>=bestErr) break;
      }
      if (bestErr<0 || err<bestErr) {
        bestErr=err;
        bestF=f;
        bestS=sh;
      }
    }
  }
  memset(out,0,16);
  out[0]=(bestS&15)|(bestF<<4);
  out[1]=flags;
  for (int i=0; i<28; i++) {
    int pred=(s1*psxF0[bestF]+s2*psxF1[bestF]+32)>>6;
    int diff=in[i]-pred;
    int nib=(int)floor(((double)diff*(double)(1<<bestS))/4096.0+0.5);
    if (nib>7) nib=7;
    if (nib<-8) nib=-8;
    int s=(((short)(nib<<12))>>bestS)+pred;
    if (s>32767) s=32767;
    if (s<-32768) s=-32768;
    s2=s1;
    s1=s;
    out[2+(i>>1)]|=(nib&15)<<((i&1)<<2);
  }
}

static int psxGcd(int a, int b) {
  while (b) {
    int t=a%b;
    a=b;
    b=t;
  }
  return a;
}

void DivPlatformPSX::renderSamples(int sysID) {
  memset(sampleMem,0,PSX_RAM);
  memset(sampleOff,0,32768*sizeof(unsigned int));
  memset(sampleLoaded,0,32768*sizeof(bool));

  memCompo=DivMemoryComposition();
  memCompo.name="SPU RAM";
  memCompo.entries.push_back(DivMemoryEntry(DIV_MEMORY_RESERVED,"Capture buffers",-1,0,PSX_SILENCE));
  memCompo.entries.push_back(DivMemoryEntry(DIV_MEMORY_RESERVED,"Silence",-1,PSX_SILENCE,PSX_SAMPLES));
  // silent block that loops on itself (idle voices point here)
  sampleMem[PSX_SILENCE+1]=7;

  size_t memPos=PSX_SAMPLES;
  for (int i=0; i<parent->song.sampleLen; i++) {
    DivSample* s=parent->song.sample[i];
    if (!s->renderOn[0][sysID]) continue;
    if (s->data16==NULL || s->samples<1) continue;

    // build the data with the loop on a 28-sample boundary
    std::vector<short> d;
    int loopIdx=-1;
    bool loop=s->isLoopable();
    if (loop) {
      int ls=s->loopStart, le=s->loopEnd;
      if (le>(int)s->samples) le=s->samples;
      int ll=le-ls;
      if (ll<1) {
        loop=false;
      } else {
        int pre=(28-(ls%28))%28;
        int reps=28/psxGcd(ll,28);
        if ((long long)reps*ll>(1<<20)) reps=1;
        d.assign(pre,0);
        d.insert(d.end(),s->data16,s->data16+ls);
        loopIdx=(int)d.size();
        for (int r=0; r<reps; r++) d.insert(d.end(),s->data16+ls,s->data16+le);
        while (d.size()%28) d.push_back(s->data16[ls]);
      }
    }
    if (!loop) {
      d.assign(s->data16,s->data16+s->samples);
      while (d.size()%28) d.push_back(0);
    }
    size_t blocks=d.size()/28;
    if (memPos+blocks*16>(rvOn?rvBase*8:PSX_RAM)) {
      logW("out of PlayStation SPU memory for sample %d!",i);
      break;
    }
    int s1=0, s2=0;
    for (size_t b=0; b<blocks; b++) {
      unsigned char flags=0;
      if (loop && (int)(b*28)==loopIdx) flags|=4;
      if (b==blocks-1) flags|=loop?3:1;
      psxEncodeBlock(&d[b*28],&sampleMem[memPos+b*16],s1,s2,flags);
    }
    sampleOff[i]=memPos;
    sampleLoaded[i]=true;
    memCompo.entries.push_back(DivMemoryEntry(DIV_MEMORY_SAMPLE,"Sample",i,memPos,memPos+blocks*16));
    memPos+=blocks*16;
  }
  sampleMemLen=memPos;
  if (rvOn && rvBase*8<PSX_RAM) memCompo.entries.push_back(DivMemoryEntry(DIV_MEMORY_RESERVED,"Reverb",-1,rvBase*8,PSX_RAM));
  memCompo.capacity=PSX_RAM;
  memCompo.used=sampleMemLen;
}

void DivPlatformPSX::reverbApplyPreset(int preset) {
  if (preset<0 || preset>9) return;
  memcpy(rvRegs,psxReverbPreset[preset],sizeof(rvRegs));
}

void DivPlatformPSX::setFlags(const DivConfig& flags) {
  // reverb: tipo (0-9 os exemplos da Sony; -1 = registradores próprios, vindos de uma música importada)
  rvOn=flags.getBool("reverb",false);
  rvMaster=flags.getBool("reverbMaster",true);
  rvPreset=flags.getInt("reverbPreset",0);
  rvVolL=(short)flags.getInt("reverbVolL",0x3000);
  rvVolR=(short)flags.getInt("reverbVolR",0x3000);
  if (rvPreset>=0 && rvPreset<10) {
    reverbApplyPreset(rvPreset);
    rvBase=(PSX_RAM-psxReverbSize[rvPreset])>>3;
  } else {
    reverbApplyPreset(9);
    String rs=flags.getString("reverbRegs","");
    int k=0;
    size_t p=0;
    while (k<32 && p<rs.size()) {
      size_t q=rs.find(',',p);
      if (q==String::npos) q=rs.size();
      rvRegs[k++]=(unsigned short)strtoul(rs.substr(p,q-p).c_str(),NULL,16);
      p=q+1;
    }
    rvBase=flags.getInt("reverbBase",0xfffe)&0xffff;
  }
  if (rvBase*8<PSX_SAMPLES) rvBase=PSX_SAMPLES>>3;
  chipClock=44100*32;
  CHECK_CUSTOM_CLOCK;
  rate=44100;
  for (int i=0; i<24; i++) oscBuf[i]->setRate(rate);
  memCompo.capacity=PSX_RAM;
  notifyPitchTable();
}

int DivPlatformPSX::init(DivEngine* p, int channels, int sugRate, const DivConfig& flags) {
  parent=p;
  samplePitchTable.init(parent);
  dumpWrites=false;
  skipRegisterWrites=false;
  for (int i=0; i<24; i++) {
    isMuted[i]=false;
    oscBuf[i]=new DivDispatchOscBuffer;
  }
  sampleMem=new unsigned char[PSX_RAM];
  memset(sampleMem,0,PSX_RAM);
  sampleMem[PSX_SILENCE+1]=7;
  sampleMemLen=PSX_SAMPLES;
  spu.ram=sampleMem;
  setFlags(flags);
  reset();
  return 24;
}

void DivPlatformPSX::quit() {
  delete[] sampleMem;
  for (int i=0; i<24; i++) delete oscBuf[i];
}

DivPlatformPSX::DivPlatformPSX():
  DivDispatch(),
  rvOn(false),
  rvMaster(true),
  rvPreset(0),
  rvBase(0xfffe),
  rvVolL(0),
  rvVolR(0),
  rvMask(0),
  rvMaskWritten(0) {
  memset(rvRegs,0,sizeof(rvRegs));
  sampleOff=new unsigned int[32768];
  sampleLoaded=new bool[32768];
}

DivPlatformPSX::~DivPlatformPSX() {
  delete[] sampleOff;
  delete[] sampleLoaded;
  samplePitchTable.destroy<Channel>(chan,24);
}
