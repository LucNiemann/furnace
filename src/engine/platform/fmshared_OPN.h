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

#ifndef _FMSHARED_OPN_H
#define _FMSHARED_OPN_H

#include "fmsharedbase.h"
#include "../../../extern/opn/ym3438.h"
#include "sound/ymfm/ymfm_opn.h"

// RG: vibrato do DefleMask: o 2º valor do DIV_CMD_PITCH traz (vibrato<<1)|1 em unidades de F-Num (0: sem vibrato).
// com ele ligado, o dó (limite da oitava) passa para a oitava de baixo, e a oscilação cai pela metade (rgVibC: menos se o dó
// foi alcançado num deslize subindo)
#define RG_DEFLE_VIB(_targetChan) \
  _targetChan.rgVib=0; \
  if (c.value2&1) { \
    _targetChan.rgVib=(c.value2-1)/2; \
    if (!_targetChan.rgVibC && (_targetChan.baseFreq&0xf800)>0 && (_targetChan.baseFreq&0x7ff)<=(int)parent->calcBaseFreq(chipClock,CHIP_FREQBASE,60,false)) { \
      _targetChan.baseFreq=((int)parent->calcBaseFreq(chipClock,CHIP_FREQBASE,72,false)-1)|((_targetChan.baseFreq-0x800)&0xf800); \
    } \
  }

#define PLEASE_HELP_ME(_targetChan,blk) \
  int boundaryBottom=parent->calcBaseFreq(chipClock,CHIP_FREQBASE,60,false); \
  int boundaryTop=parent->calcBaseFreq(chipClock,CHIP_FREQBASE,72,false); \
  int destFreq=NOTE_FNUM_BLOCK(c.value2,11,blk); \
  int newFreq; \
  bool return2=false; \
  if (_targetChan.portaPause) { \
    if (parent->song.compatFlags.oldOctaveBoundary) { \
      if ((_targetChan.portaPauseFreq&0xf800)>(_targetChan.baseFreq&0xf800)) { \
        _targetChan.baseFreq=((_targetChan.baseFreq&0x7ff)>>1)|(_targetChan.portaPauseFreq&0xf800); \
      } else { \
        _targetChan.baseFreq=((_targetChan.baseFreq&0x7ff)<<1)|(_targetChan.portaPauseFreq&0xf800); \
      } \
      c.value*=2; \
    } else { \
      _targetChan.baseFreq=_targetChan.portaPauseFreq; \
    } \
  } else if (parent->song.compatFlags.rgDefle()) { \
    /* RG: DefleMask: o dó já está no limite da oitava. subindo, espera um tick; descendo, troca de oitava na hora. */ \
    /* no fundo da oitava 0 o passo que passaria do limite não é dado */ \
    if (destFreq>_targetChan.baseFreq) { \
      if ((_targetChan.baseFreq&0x7ff)==boundaryBottom) { \
        _targetChan.portaPauseFreq=_targetChan.baseFreq; \
        _targetChan.portaPause=true; \
        break; \
      } \
    } else if (destFreq<_targetChan.baseFreq) { \
      if ((_targetChan.baseFreq&0xf800)==0) { \
        if (destFreq<=boundaryBottom && _targetChan.baseFreq-c.value<=boundaryBottom) { \
          _targetChan.baseFreq-=c.value; /* o passo é dado, mas só chega ao chip se algo regravar a altura (vibrato) */ \
          if (_targetChan.baseFreq<0) _targetChan.baseFreq=0; \
          _targetChan.inPorta=false; \
          return 3; \
        } \
      } else if ((_targetChan.baseFreq&0x7ff)<=boundaryBottom) { \
        _targetChan.baseFreq=(boundaryTop-1)|((_targetChan.baseFreq-0x800)&0xf800); \
      } \
    } \
  } \
  if (destFreq>_targetChan.baseFreq) { \
    newFreq=_targetChan.baseFreq+c.value; \
    if (newFreq>=destFreq) { \
      newFreq=destFreq; \
      return2=true; \
    } \
  } else { \
    newFreq=_targetChan.baseFreq-c.value; \
    if (newFreq<=destFreq) { \
      newFreq=destFreq; \
      return2=true; \
    } \
  } \
  /* check for octave boundary */ \
  /* what the heck! */ \
  if (!_targetChan.portaPause) { \
    /* RG: DefleMask: no alto da oitava 7 também para sem gravar */ \
    if ((newFreq&0x7ff)>=boundaryTop && (newFreq&0xf800)>=0x3800 && parent->song.compatFlags.rgDefle()) { \
      _targetChan.baseFreq=newFreq; \
      _targetChan.inPorta=false; \
      return 3; \
    } \
    if ((newFreq&0x7ff)>boundaryTop && (newFreq&0xf800)<0x3800) { \
      if (parent->song.compatFlags.fbPortaPause) { \
        _targetChan.portaPauseFreq=(boundaryBottom)|((newFreq+0x800)&0xf800); \
        _targetChan.portaPause=true; \
        if (parent->song.compatFlags.rgDefle()) { \
          _targetChan.baseFreq=_targetChan.portaPauseFreq; \
          _targetChan.rgVibC=true; \
        } \
        break; \
      } else { \
        newFreq=((newFreq&0x7ff)>>1)|((newFreq+0x800)&0xf800); \
      } \
    } \
    if (((newFreq&0x7ff)<boundaryBottom || ((newFreq&0x7ff)==boundaryBottom && !return2 && parent->song.compatFlags.rgDefle())) && (newFreq&0xf800)>0) { \
      if (parent->song.compatFlags.fbPortaPause) { \
        _targetChan.portaPauseFreq=newFreq=(boundaryTop-1)|((newFreq-0x800)&0xf800); \
        _targetChan.portaPause=true; \
        if (parent->song.compatFlags.rgDefle()) _targetChan.baseFreq=_targetChan.portaPauseFreq; \
        break; \
      } else { \
        newFreq=((newFreq&0x7ff)<<1)|((newFreq-0x800)&0xf800); \
      } \
    } \
  } \
  _targetChan.portaPause=false; \
  _targetChan.freqChanged=true; \
  _targetChan.baseFreq=newFreq; \
  if (return2) { \
    _targetChan.inPorta=false; \
    return 2; \
  }

#define IS_EXTCH_MUTED (isOpMuted[0] && isOpMuted[1] && isOpMuted[2] && isOpMuted[3])

class DivOPNInterface: public ymfm::ymfm_interface {
  int setA, setB;
  int countA, countB;

  public:
    void clock(int cycles=144);
    void ymfm_set_timer(uint32_t tnum, int32_t duration_in_clocks);
    DivOPNInterface():
      ymfm::ymfm_interface(),
      countA(0),
      countB(0) {}
};

class DivPlatformOPN: public DivPlatformFMBase {
  protected:
    const unsigned short ADDR_MULT_DT=0x30;
    const unsigned short ADDR_TL=0x40;
    const unsigned short ADDR_RS_AR=0x50;
    const unsigned short ADDR_AM_DR=0x60;
    const unsigned short ADDR_DT2_D2R=0x70;
    const unsigned short ADDR_SL_RR=0x80;
    const unsigned short ADDR_SSG=0x90;
    const unsigned short ADDR_FREQ=0xa0;
    const unsigned short ADDR_FREQH=0xa4;
    const unsigned short ADDR_FB_ALG=0xb0;
    const unsigned short ADDR_LRAF=0xb4;

    const unsigned short opOffs[4]={
      0x00, 0x04, 0x08, 0x0c
    };

    struct OPNChannel: public FMChannel {
      unsigned char psgMode, autoEnvNum, autoEnvDen;
      int sample, macroVolMul;

      OPNChannel(bool linear=true):
        FMChannel(linear),
        psgMode(1),
        autoEnvNum(0),
        autoEnvDen(0),
        sample(-1),
        macroVolMul(255) {}
    };

    struct OPNChannelStereo: public OPNChannel {
      unsigned char pan;
      OPNChannelStereo(bool linear=true):
        OPNChannel(linear),
        pan(3) {}
    };

    struct OPNOpChannel: public SharedChannel {
      unsigned char freqH, freqL;
      int rgVib;   // RG: vibrato do DefleMask (unidades de F-Num)
      bool rgVibC;
      int portaPauseFreq;
      signed char konCycles;
      unsigned char block;
      bool mask, hardReset;
      OPNOpChannel(bool linear=true):
        SharedChannel(0,linear),
        freqH(0),
        freqL(0),
        rgVib(0),
        rgVibC(false),
        portaPauseFreq(0),
        konCycles(0),
        block(0),
        mask(true),
        hardReset(false) {}
    };

    struct OPNOpChannelStereo: public OPNOpChannel {
    unsigned char pan;
      OPNOpChannelStereo(bool linear=true):
        OPNOpChannel(linear),
        pan(3) {}
    };

    int extChanOffs, psgChanOffs, adpcmAChanOffs, adpcmBChanOffs, chanNum; // i really wanted to keep this constant...

    double fmFreqBase;
    unsigned int fmDivBase;
    unsigned int ayDiv;
    int tfxRate;
    unsigned char csmChan;
    unsigned char lfoValue;
    unsigned char lastExtChPan;
    unsigned short ssgVol;
    unsigned short fmVol;
    bool extSys, fbAllOps;
    unsigned char useCombo;

    DivConfig ayFlags;

    DivPitchTable csmPitchTable;

    friend void putDispatchChip(void*,int);
    friend void putDispatchChan(void*,int,int);
    DivPlatformOPN(int ext, int psg, int adpcmA, int adpcmB, int chanCount, double f=9437184.0, unsigned int d=72, unsigned int a=32, bool isExtSys=false, unsigned char cc=255):
      DivPlatformFMBase(),
      extChanOffs(ext),
      psgChanOffs(psg),
      adpcmAChanOffs(adpcmA),
      adpcmBChanOffs(adpcmB),
      chanNum(chanCount),
      fmFreqBase(f),
      fmDivBase(d),
      ayDiv(a),
      csmChan(cc),
      lfoValue(0),
      lastExtChPan(3),
      ssgVol(128),
      fmVol(256),
      extSys(isExtSys),
      fbAllOps(false),
      useCombo(0) {}
    virtual ~DivPlatformOPN() {}
  public:
    void setCombo(unsigned char combo) {
      useCombo=combo;
    }
    virtual unsigned int getMaxFreq(int ch) {
      return 0x3fff;
    }
    virtual int mapVelocity(int ch, float vel) {
      if (ch==csmChan) return vel*127.0;
      if (ch==adpcmBChanOffs) return vel*255.0;
      if (ch>=adpcmAChanOffs) {
        if (vel==0) return 0;
        if (vel>=1.0) return 31;
        return CLAMP(round(32.0-(56.0-log2(vel*127.0)*8.0)),0,31);
      }
      if (ch>=psgChanOffs) return round(15.0*pow(vel,0.33));
      return DivPlatformFMBase::mapVelocity(ch,vel);
    }
    virtual float getGain(int ch, int vol) {
      if (extSys) {
        if (ch>=extChanOffs+4) {
          ch-=4;
        } else if (ch>=extChanOffs) {
          ch=extChanOffs;
        }
      }
      if (vol==0) return 0;
      if (ch==csmChan) return 1;
      if (ch==adpcmBChanOffs) return (float)vol/255.0;
      if (ch>=adpcmAChanOffs) {
        return 1.0/pow(10.0,(float)(31-vol)*0.75/20.0);
      }
      if (ch>=psgChanOffs) {
        return 1.0/pow(10.0,(float)(15-vol)*1.5/20.0);
      }
      return DivPlatformFMBase::getGain(ch,vol);
    }

};

#endif
