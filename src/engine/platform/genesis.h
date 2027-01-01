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

#ifndef _GENESIS_H
#define _GENESIS_H

#include "../waveSynth.h"
#include "fmshared_OPN.h"
#include "sound/ymfm/ymfm_opn.h"
#include "sound/rgvgm/rgvgm.h"
extern "C" {
#include "../../../extern/YMF276-LLE/fmopn2.h"
}

class DivPlatformGenesis: public DivPlatformOPN {
  protected:
    // RG: DefleMask: nível cru posto por 12xx-15xx (-1: nenhum); vale até o canal regravar o nível do instrumento
    short rgTLfx[6][4];
    void rgPoeTLfx();
    const unsigned short chanOffs[6]={
      0x00, 0x01, 0x02, 0x100, 0x101, 0x102
    };

    const unsigned char konOffs[6]={
      0, 1, 2, 4, 5, 6
    };

    struct Channel: public FMChannelStereo {
      bool dacMode;
      int dacPeriod;
      int dacRate;
      unsigned int dacPos;
      int dacSample;
      int dacDelay;
      bool dacDirection;
      bool setPos;
      bool fmUnder; // RG: FM6 note still held under the DAC
      bool legacyDac; // RG: drum from the old sample mode (17xx)
      bool underNext, underKey; // RG: 2Fxx
      int underFreq, dacVol, dacPitch;
      signed char dacOutput;
      // RG: amostra num canal de FM (rgFmPcm): dois operadores com a onda congelada, um no topo e outro no fundo, e o
      // volume (TL) deles desenha o som, como no PSG
      struct FmPcm {
        bool on, first, force, silent, setPos, dir;
        int state;             // 0: esperando a tecla; 1: escritas na fila; 2: a onda anda até o pico; 3: tocando
        int sample;
        double pos, period, rate, time;
        short want[2], last[2];   // TL: 0 = lado positivo (OP4), 1 = negativo (OP2)
        FmPcm():
          on(false), first(false), force(false), silent(true), setPos(false), dir(false),
          state(0), sample(-1), pos(0), period(0), rate(0), time(0) {
          want[0]=want[1]=127;
          last[0]=last[1]=-1;
        }
      } fp;
      // RG: MegaSampleDK: onda (wavetable) num canal de PCM; dacSample=-2 enquanto ela toca
      struct PcmWave {
        int num;
        unsigned int len;
        bool volta;   // a amostra em loop já deu uma volta
        unsigned int nota;   // conta os recomeços da amostra (para exportar)
        DivWaveSynth ws;
        PcmWave(): num(-1), len(32), volta(false), nota(0) {}
      } wv;
      Channel(bool linear=true):
        FMChannelStereo(linear),
        dacMode(false),
        dacPeriod(0),
        dacRate(0),
        dacPos(0),
        dacSample(-1),
        dacDelay(0),
        dacDirection(false),
        setPos(false),
        fmUnder(false),
        legacyDac(false),
        underNext(false),
        underKey(false),
        underFreq(0),
        dacVol(127),
        dacPitch(0),
        dacOutput(0) {}
    };
    // RG: 12: o sistema XGM tem FM 1 a 6 (0 a 5) e PCM 1 a 4 (6 a 9)
    Channel chan[16];
    DivDispatchOscBuffer* oscBuf[16];
    bool isMuted[16];
    // RG: canais de PCM somados por software: DualPCM = 5 e 6; XGM = 6 a 9 (o FM 6 fica com coluna própria)
    bool rgXgm, rgXgm2;
    bool rgMsdk=false, rgMsdkQuiet=false;   // MegaSampleDK: 6 a 13 (8 PCM)
    int rgMsdkGain=70;
    double rgMsdkVol[128];
    bool rgMsdkRapido=false;   // MegaSampleDK: DAC a 17,8 kHz em vez de 13,3
    bool rgMsdk8=false;   // MegaSampleDK: cada voz arredondada em 8 bits antes da soma, como na ROM
    int rgPcm0, rgPcm1, rgPcmRate;
    int rgVolOut[16]; // (registro para exportar: volume de sample já avisado)
    bool rgIsPcm(int ch) { return ch>=rgPcm0; }
    bool rgPcmAtivo() { for (int i=rgPcm0; i<rgPcm1; i++) if (chan[i].dacSample!=-1) return true; return false; }
    bool rgPcmMudo() { for (int i=rgPcm0; i<rgPcm1; i++) if (!isMuted[i]) return false; return true; }
    ym3438_t fm;
    fmopn2_t fm_276;

    ymfm::ym2612* fm_ymfm;
    ymfm::ym2612::output_data out_ymfm;
    DivOPNInterface iface;

    DivPitchTableManager samplePitchTable;

    int softPCMTimer;
    bool rgFmPcm, rgFmTurn;
    int rgFmNext;
    unsigned char rgFmTL[129];
    bool rgFmCan(int ch) { return rgFmPcm && ch>=0 && ch<5 && !(extSys && ch==2); }
    bool rgSmp(int ch) { return (ch>=5 && chan[ch].dacMode) || (ch<6 && chan[ch].fp.on); }
    void rgFmFreeze(int ch);
    void rgFmLeave(int ch);
    void rgFmOut(int ch, int amp);
    void rgFmRun(int iRate, std::vector<DivDelayedWrite>* stream, int time);
    void rgFmPump();

    bool extMode, softPCM, noExtMacros, sharedExtBlock, canWriteDAC, msw;
    unsigned char useYMFM;
    RGVgmChip fm_vgm; // Registro Gamer: núcleo do libvgm (useYMFM==3), o mesmo do Chiptune Player
    unsigned char chipType;
    short dacWrite;

    int lleCycle;
    int llePrevCycle;
    int lleOscData[6];
    int dacShifter, o_lro, o_bco;

    int interruptSim;
    int interruptSimCycles;
  
    unsigned char dacVolTable[128];
  
    friend void putDispatchChip(void*,int);
    friend void putDispatchChan(void*,int,int);

    inline void processDAC(int iRate);
    inline void commitState(int ch, DivInstrument* ins);
    inline void acquire276OscSub(int h);
    void acquire_nuked(short** buf, size_t len);
    void acquire_nuked276(short** buf, size_t len);
    void acquire_ymfm(short** buf, size_t len);
  
    friend void putDispatchChip(void*,int);
    friend void putDispatchChan(void*,int,int);
  public:
    void acquire(short** buf, size_t len);
    void fillStream(std::vector<DivDelayedWrite>& stream, int sRate, size_t len);
    // RG: escritas das amostras nos canais de FM, para o VGM (a cada passo da amostra, os dois lados)
    void rgFmStream(std::vector<DivDelayedWrite>& stream, int sRate, size_t len);
    void rgFmForce() { for (int i=0; i<5; i++) chan[i].fp.force=true; }
    bool rgFmEnabled() { return rgFmPcm; }
    int dispatch(DivCommand c);
    SharedChannel* getChanState(int chan);
    DivMacroInt* getChanMacroInt(int ch);
    virtual unsigned short getPan(int chan);
    DivSamplePos getSamplePos(int ch);
    DivDispatchOscBuffer* getOscBuffer(int chan);
    virtual int mapVelocity(int ch, float vel);
    unsigned char* getRegisterPool();
    int getRegisterPoolSize();
    void softReset();
    void reset();
    void forceIns();
    void tick(bool sysTick=true);
    void muteChannel(int ch, bool mute);
    int getOutputCount();
    void setYMFM(unsigned char use);
    bool keyOffAffectsArp(int ch);
    bool keyOffAffectsPorta(int ch);
    float getPostAmp();
    void toggleRegisterDump(bool enable);
    void setFlags(const DivConfig& flags);
    void notifyInsChange(int ins);
    virtual void notifyInsDeletion(void* ins);
    void notifyWaveChange(int wave);
    // RG: MegaSampleDK: o que cada canal de PCM está fazendo agora (para o exportador .msdk)
    struct RgVoz {
      int modo;   // 0: parado, 1: amostra, 2: onda
      int som, taxa, vol, tras;
      unsigned int pos, nota, len;
      const int* onda;
    };
    RgVoz rgVoz(int v);
    double rgGanho() { return rgMsdkGain/100.0; }
    bool rgOito() { return rgMsdk8; }
    bool rgRapido() { return rgMsdkRapido; }
    void notifyPitchTable(int sample=-1);
    unsigned int getMaxFreq(int ch);
    void setSoftPCM(bool value);
    void setXgm(bool value);
    void setMsdk();
    virtual int getPortaFloor(int ch);
    void poke(unsigned int addr, unsigned short val);
    void poke(std::vector<DivRegWrite>& wlist);
    // RG: modo VGM Music Maker: o tocador do VGMMM escreve direto nos registradores (rgVge.cpp)
    bool rgVge;
    unsigned char rgVgeReg[512];
    void rgVgeWrite(unsigned short addr, unsigned char val);
    void rgVgeDac(int sample, int rate);
    int init(DivEngine* parent, int channels, int sugRate, const DivConfig& flags);
    void quit();
    DivPlatformGenesis():
      rgXgm(false), rgXgm2(false), rgPcm0(5), rgPcm1(7), rgPcmRate(0),
      rgFmPcm(false), rgFmTurn(false), rgFmNext(0),
      rgVge(false),
      DivPlatformOPN(2, 6, 6, 6, 6, 9437184.0, 72, 32, false, 7) {}
    ~DivPlatformGenesis();
};

class DivPlatformGenesisMsdk: public DivPlatformGenesis {
  public:
    int dispatch(DivCommand c);
    SharedChannel* getChanState(int chan);
    DivMacroInt* getChanMacroInt(int ch);
    unsigned short getPan(int chan);
    DivSamplePos getSamplePos(int ch);
    DivDispatchOscBuffer* getOscBuffer(int chan);
    int mapVelocity(int ch, float vel);
    float getGain(int ch, int vol);
    void muteChannel(int ch, bool mute);
    bool keyOffAffectsArp(int ch);
    bool keyOffAffectsPorta(int ch);
    int getPortaFloor(int ch);
    unsigned int getMaxFreq(int ch);
};
#endif
