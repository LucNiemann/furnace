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

// Registro Gamer: Sega Saturn SCSP (32 slots of PCM samples in 512KB of sound RAM).
// the sound itself comes from the SCSP of Highly Theoretical (Neill Corlett, extern/ht-yam).

#ifndef _SCSP_H
#define _SCSP_H

#include "../dispatch.h"
#include "../../fixedQueue.h"
#include <vector>

// RAM do som: 0-FFFh reservados (vetores e o programa do 68000 na exportação SSF), amostras a partir de 1000h
#define SCSP_RAM 0x80000
#define SCSP_SAMPLES 0x1000

// parâmetros dos efeitos (DIV_CMD_SCSP_PARAM: value = parâmetro, value2 = valor)
enum DivSCSPParam {
  SCSP_P_AR=0, SCSP_P_D1R, SCSP_P_D2R, SCSP_P_RR, SCSP_P_DL, SCSP_P_KRS, SCSP_P_EGHOLD, SCSP_P_LPSLNK,
  SCSP_P_LFOF, SCSP_P_PLFOWS, SCSP_P_PLFOS, SCSP_P_ALFOWS, SCSP_P_ALFOS, SCSP_P_LFORE,
  SCSP_P_MDL, SCSP_P_MDXSL, SCSP_P_MDYSL,
  SCSP_P_DISDL, SCSP_P_DIPAN, SCSP_P_EFSDL, SCSP_P_EFPAN, SCSP_P_ISEL, SCSP_P_IMXL,
  SCSP_P_LPCTL, SCSP_P_SSCTL, SCSP_P_SBCTL, SCSP_P_STWINH, SCSP_P_SDIR,
  SCSP_P_MVOL,
  SCSP_P_MAX
};

class DivPlatformSCSP: public DivDispatch {
  struct Channel: public SharedChannel {
    int sample;
    int panL, panR;
    int macroVolMul;
    // envelope (registradores +8 e +A): o do instrumento (macros EX1/EX2) ou o padrão; os efeitos 10-17 trocam até a
    // próxima nota
    unsigned short env1, env2;
    // o resto dos registradores do slot fica como o último efeito deixou
    unsigned char lfof, plfows, plfos, alfows, alfos, lfore;
    unsigned char mdl, mdxsl, mdysl;
    unsigned char disdl, dipan, efsdl, efpan, isel, imxl;
    signed char lpctl; // -1 = o do loop da amostra
    unsigned char ssctl, sbctl, stwinh, sdir;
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
      mdl(0), mdxsl(0), mdysl(0),
      disdl(7), dipan(0), efsdl(0), efpan(0), isel(0), imxl(0),
      lpctl(-1),
      ssctl(0), sbctl(0), stwinh(0), sdir(0),
      kyonb(false) {}
  };
  Channel chan[32];
  DivDispatchOscBuffer* oscBuf[32];
  bool isMuted[32];
  unsigned int muteMask;
  struct QueuedWrite {
    unsigned short addr;
    unsigned short val;
    QueuedWrite(): addr(0), val(0) {}
    QueuedWrite(unsigned short a, unsigned short v): addr(a), val(v) {}
  };
  FixedQueue<QueuedWrite,4096> writes;
  DivPitchTableManager samplePitchTable;

  unsigned char* sampleMem;
  size_t sampleMemLen;
  unsigned int* sampleOff;
  unsigned int* sampleLen;
  unsigned char* sampleFmt; // bit 0: 8 bits; bits 1-2: loop (LPCTL)
  unsigned int* sampleLoopS;
  unsigned int* sampleLoopE;
  bool* sampleLoaded;
  void* core;
  std::vector<short> oscTmp;
  std::vector<short> outTmp;
  DivMemoryComposition memCompo;
  unsigned short regPool[0x800];
  unsigned char mvol;
  // DSP do SCSP (efeitos/reverb): o programa e os coeficientes vêm de uma música importada (configuração do sistema)
  bool dspOn;
  int dspRbl;
  std::vector<unsigned short> dspRegs; // 700h em diante
  unsigned int dspBase;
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
    void setFlags(const DivConfig& flags) override;
    int init(DivEngine* parent, int channels, int sugRate, const DivConfig& flags) override;
    void quit() override;
    // exportação SSF: onde fica o buffer do DSP (0 = sem DSP)
    unsigned int getDspBase() { return dspOn?dspBase:0; }
    DivPlatformSCSP();
    ~DivPlatformSCSP();
};

#endif
