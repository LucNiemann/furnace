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

#ifndef _GENESISEXT_H
#define _GENESISEXT_H

#include "../dispatch.h"

#include "genesis.h"

class DivPlatformGenesisExt: public DivPlatformGenesis {
  OPNOpChannelStereo opChan[4];
  bool isOpMuted[4];
  int rgNormOwner=0; // RG: canal de operador que tocou a nota no modo normal
  friend void putDispatchChip(void*,int);
  friend void putDispatchChan(void*,int,int);
  inline void commitStateExt(int ch, DivInstrument* ins);
  public:
    int dispatch(DivCommand c);
    SharedChannel* getChanState(int chan);
    DivMacroInt* getChanMacroInt(int ch);
    unsigned short getPan(int chan);
    DivDispatchOscBuffer* getOscBuffer(int chan);
    int mapVelocity(int ch, float vel);
    void reset();
    void forceIns();
    void tick(bool sysTick=true);
    void muteChannel(int ch, bool mute);
    bool keyOffAffectsArp(int ch);
    bool keyOffAffectsPorta(int ch);
    void notifyInsChange(int ins);
    void notifyInsDeletion(void* ins);
    unsigned int getMaxFreq(int ch);
    int getPortaFloor(int ch);
    void setCSMChannel(unsigned char ch);
    int init(DivEngine* parent, int channels, int sugRate, const DivConfig& flags);
    void quit();
    ~DivPlatformGenesisExt();
};

// Registro Gamer: MegaSampleDK com o canal 3 estendido: o FM 6 não existe para quem usa, os canais a partir do 9º andam uma casa
class DivPlatformGenesisMsdkExt: public DivPlatformGenesisExt {
  static inline int in(int ch) { return (ch>=8)?(ch+1):ch; }
  public:
    int dispatch(DivCommand c) { c.chan=in(c.chan); return DivPlatformGenesisExt::dispatch(c); }
    SharedChannel* getChanState(int ch) { return DivPlatformGenesisExt::getChanState(in(ch)); }
    DivMacroInt* getChanMacroInt(int ch) { return DivPlatformGenesisExt::getChanMacroInt(in(ch)); }
    unsigned short getPan(int ch) { return DivPlatformGenesisExt::getPan(in(ch)); }
    DivSamplePos getSamplePos(int ch) { return DivPlatformGenesisExt::getSamplePos(in(ch)); }
    DivDispatchOscBuffer* getOscBuffer(int ch) { return DivPlatformGenesisExt::getOscBuffer(in(ch)); }
    int mapVelocity(int ch, float vel) { return DivPlatformGenesisExt::mapVelocity(in(ch),vel); }
    float getGain(int ch, int vol) { return DivPlatformGenesisExt::getGain((ch>=8)?8:ch,vol); }
    void muteChannel(int ch, bool mute) { DivPlatformGenesisExt::muteChannel(in(ch),mute); }
    bool keyOffAffectsArp(int ch) { return DivPlatformGenesisExt::keyOffAffectsArp(in(ch)); }
    bool keyOffAffectsPorta(int ch) { return DivPlatformGenesisExt::keyOffAffectsPorta(in(ch)); }
    int getPortaFloor(int ch) { return DivPlatformGenesisExt::getPortaFloor(in(ch)); }
    unsigned int getMaxFreq(int ch) { return DivPlatformGenesisExt::getMaxFreq(in(ch)); }
};

#endif
