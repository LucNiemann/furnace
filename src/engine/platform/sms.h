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

#ifndef _SMS_H
#define _SMS_H

#include "../dispatch.h"
#include "sound/sn76496.h"
extern "C" {
  #include "../../../extern/Nuked-PSG/ympsg.h"
}
#include "../../fixedQueue.h"
#include "../waveSynth.h"

// RG: o que um canal tocando pelo volume está fazendo (a exportação em VGM usa "streams" em vez de escrita por escrita)
struct DivSmsDacState {
  bool on, wave, restart;
  int sample, pos, vol;
  int part;   // -1: canal sozinho; 0 a 2: parte da amostra dividida nos três canais
  double frac, rate;
  unsigned char out[32];
};

class DivPlatformSMS: public DivDispatch {
  struct Channel: public SharedChannel {
    bool rgVib;   // RG: vibrato do DefleMask ligado
    int actualNote;
    bool writeVol;
    // RG: amostras e wavetable no registro de volume (rgDac)
    struct RgDac {
      bool on, wave, setPos, dirty, restart;
      int sample, pos, out, waveNum;
      double rate, period;
      DivWaveSynth ws;
      RgDac():
        on(false),
        wave(false),
        setPos(false),
        dirty(false),
        restart(false),
        sample(-1),
        pos(0),
        out(-1),
        waveNum(-1),
        rate(0),
        period(0) {}
    } dac;
    Channel(bool linear=true):
      SharedChannel(15,linear),
      rgVib(false),
      actualNote(0),
      writeVol(false) {}
  };
  Channel chan[4];
  DivDispatchOscBuffer* oscBuf[4];
  bool isMuted[4];
  unsigned char lastPan;
  unsigned char oldValue; 
  unsigned char snNoiseMode;
  unsigned char regPool[16];
  unsigned char chanLatch;
  int lastOut[2];
  int divider=16;
  double toneDivider=64.0;
  double noiseDivider=64.0;
  bool updateSNMode;
  bool resetPhase;
  bool isRealSN;
  bool stereo;
  bool nuked;
  bool easyNoise;
  sn76496_base_device* sn;
  ympsg_t sn_nuked;
  struct QueuedWrite {
    unsigned short addr;
    unsigned char val;
    bool addrOrVal;
    QueuedWrite(): addr(0), val(0), addrOrVal(false) {}
    QueuedWrite(unsigned short a, unsigned char v): addr(a), val(v), addrOrVal(false) {}
  };
  FixedQueue<QueuedWrite,128> writes;
  DivPitchTable tonePitchTable, noisePitchTable;
  // RG: tocar amostra/wavetable nos 4 canais pelo volume (como o SnoozeTracker, de Erik Thomasson Forsberg)
  bool rgDac=false;
  bool rgNcr=false;
  bool rgTriple=false;   // a amostra do canal 1 usa os volumes dos três canais de tom somados
  bool rgTriRestart=false;
  bool rgTri() { return rgDac && rgTriple && chan[0].dac.on; }
  bool rgNoiseFlip=false;
  double rgNoiseReset=0;
  std::vector<unsigned char> rgDacWrites;
  DivPitchTable dacPitchTable;
  void rgRunDAC(double runRate, int advance);
  int rgDacAdvance(int advance);
  void rgDacStop(int ch);
  friend void putDispatchChip(void*,int);
  friend void putDispatchChan(void*,int,int);

  double NOTE_SN(int ch, int note);
  int snCalcFreq(int ch);
  void poolWrite(unsigned short a, unsigned char v);

  void acquire_nuked(short** buf, size_t len);
  void acquire_mame(blip_buffer_t** bb, size_t len);
  public:
    void acquire(short** buf, size_t len);
    void acquireDirect(blip_buffer_t** bb, size_t len);
    int dispatch(DivCommand c);
    SharedChannel* getChanState(int chan);
    DivMacroInt* getChanMacroInt(int ch);
    unsigned short getPan(int chan);
    DivSamplePos getSamplePos(int ch);
    bool rgDacEnabled() { return rgDac; }
    bool rgDacIsNcr() { return rgNcr; }
    double rgDacNoiseRate() { return (double)chipClock/(1024.0*divider); }
    void rgDacState(int ch, DivSmsDacState& st);   // lê (e apaga o aviso de recomeço)
    void rgDacSkip(int runRate, int len);          // anda sem escrever nada
    static int rgDacLevel(unsigned char amp, int vol, int part=-1);   // 0 a 15
    void fillStream(std::vector<DivDelayedWrite>& stream, int sRate, size_t len);
    void notifyWaveChange(int wave);
    void getPaired(int ch, std::vector<DivChannelPair>& ret);
    DivDispatchOscBuffer* getOscBuffer(int chan);
    int mapVelocity(int ch, float vel);
    float getGain(int ch, int vol);
    unsigned char* getRegisterPool();
    int getRegisterPoolSize();
    void softReset();
    void reset();
    void forceIns();
    void tick(bool sysTick=true);
    void muteChannel(int ch, bool mute);
    int getOutputCount();
    bool keyOffAffectsArp(int ch);
    bool keyOffAffectsPorta(int ch);
    bool hasAcquireDirect();
    bool getLegacyAlwaysSetVolume();
    float getPostAmp();
    // RG: modo VGM Music Maker: bytes do SN76489 vindos do tocador do VGMMM (rgVge.cpp)
    bool rgVge=false;
    unsigned char rgVgeVol[4]={15,15,15,15};
    int rgVgeLatch=0;
    void rgVgeWrite(unsigned char val);
    void rgVgeStereo(unsigned char val);
    // RG: volume fino (conversão do VGMMM): nível = teto(envelope fino * volume fino do canal / 15)
    bool rgFineVol=false;
    int rgFineEnv[4]={15<<8,15<<8,15<<8,15<<8};
    int getPortaFloor(int ch);
    void setFlags(const DivConfig& flags);
    void notifyInsDeletion(void* ins);
    void notifyPitchTable(int sample=-1);
    unsigned int getMaxFreq(int ch);
    void poke(unsigned int addr, unsigned short val);
    void poke(std::vector<DivRegWrite>& wlist);
    const char** getRegisterSheet();
    void setNuked(bool value);
    int init(DivEngine* parent, int channels, int sugRate, const DivConfig& flags);
    void quit();
    ~DivPlatformSMS();
};

#endif
