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

// Registro Gamer: Sega Dreamcast AICA (64 channels of PCM samples in 2MB of sound RAM).
// the sound itself comes from the AICA of Highly Theoretical (Neill Corlett, extern/ht-yam).

#ifndef _AICA_H
#define _AICA_H

#include "../dispatch.h"
#include "../../fixedQueue.h"
#include "scsp.h"
#include <vector>

// RAM do som: 0-FFFFh reservados (o programa do ARM7 numa exportação), amostras a partir de 10000h
#define AICA_RAM 0x200000
#define AICA_SAMPLES 0x10000

// parâmetros dos efeitos: os mesmos do SCSP (DIV_CMD_SCSP_PARAM) e mais os do filtro, que só o AICA tem
enum DivAICAParam {
  AICA_P_Q=SCSP_P_MAX, AICA_P_LPOFF, AICA_P_FLV0, AICA_P_FLV4, AICA_P_FAR, AICA_P_FRR,
  AICA_P_MAX
};

class DivPlatformAICA: public DivDispatch {
  struct Channel: public SharedChannel {
    int sample;
    int panL, panR;
    int macroVolMul;
    // envelope (registradores +10 e +14, com os mesmos bits do SCSP): o do instrumento (macros EX1/EX2) ou o padrão
    unsigned short env1, env2;
    unsigned char lfof, plfows, plfos, alfows, alfos, lfore;
    unsigned char disdl, dipan, isel, imxl;
    signed char lpctl; // -1 = o do loop da amostra
    unsigned char ssctl;
    // filtro passa-baixa (+28 a +44): desligado por padrão
    unsigned char q, lpoff;
    unsigned short flv0, flv4;
    unsigned char far, frr;
    bool kyonb;
    Channel(bool linear=true):
      SharedChannel(255,linear),
      sample(-1),
      panL(255),
      panR(255),
      macroVolMul(64),
      env1(0x001f),
      env2(0x3c0e),
      lfof(0), plfows(0), plfos(0), alfows(0), alfos(0), lfore(0),
      disdl(15), dipan(0), isel(0), imxl(0),
      lpctl(-1),
      ssctl(0),
      q(4), lpoff(1),
      flv0(0x1ff8), flv4(0x1ff8),
      far(0x1f), frr(0x1f),
      kyonb(false) {}
  };
  Channel chan[64];
  DivDispatchOscBuffer* oscBuf[64];
  bool isMuted[64];
  unsigned long long muteMask;
  struct QueuedWrite {
    unsigned short addr;
    unsigned short val;
    QueuedWrite(): addr(0), val(0) {}
    QueuedWrite(unsigned short a, unsigned short v): addr(a), val(v) {}
  };
  FixedQueue<QueuedWrite,8192> writes;
  DivPitchTableManager samplePitchTable;

  unsigned char* sampleMem;
  size_t sampleMemLen;
  unsigned int* sampleOff;
  unsigned int* sampleLen;
  unsigned char* sampleFmt; // bit 0: 8 bits; bit 1: loop
  unsigned int* sampleLoopS;
  unsigned int* sampleLoopE;
  bool* sampleLoaded;
  void* core;
  std::vector<short> oscTmp;
  std::vector<short> outTmp;
  DivMemoryComposition memCompo;
  unsigned short regPool[0x1600];
  unsigned char mvol;
  friend void putDispatchChip(void*,int);
  friend void putDispatchChan(void*,int,int);

  void writeSlot(int ch, int reg);
  void writeAllSlot(int ch);
  unsigned short slotReg(int ch, int reg);
  void panToDipan(int ch);

  public:
    void acquire(short** buf, size_t len) override;
    int dispatch(DivCommand c) override;
    SharedChannel* getChanState(int chan) override;
    DivMacroInt* getChanMacroInt(int ch) override;
    unsigned short getPan(int chan) override;
    DivDispatchOscBuffer* getOscBuffer(int chan) override;
    unsigned char* getRegisterPool() override;
    int getRegisterPoolSize() override;
    int getRegisterPoolDepth() override;
    void reset() override;
    void forceIns() override;
    void tick(bool sysTick=true) override;
    void muteChannel(int ch, bool mute) override;
    int getOutputCount() override;
    bool hasSoftPan(int ch) override;
    void setFlags(const DivConfig& flags) override;
    void notifyInsChange(int ins) override;
    void notifyInsDeletion(void* ins) override;
    void notifyPitchTable(int sample=-1) override;
    unsigned int getMaxFreq(int ch) override;
    void poke(unsigned int addr, unsigned short val) override;
    void poke(std::vector<DivRegWrite>& wlist) override;
    const char** getRegisterSheet() override;
    const void* getSampleMem(int index=0) override;
    size_t getSampleMemCapacity(int index=0) override;
    size_t getSampleMemUsage(int index=0) override;
    bool isSampleLoaded(int index, int sample) override;
    const DivMemoryComposition* getMemCompo(int index) override;
    void renderSamples(int chipID) override;
    int init(DivEngine* parent, int channels, int sugRate, const DivConfig& flags) override;
    void quit() override;
    DivPlatformAICA();
    ~DivPlatformAICA();
};

#endif
