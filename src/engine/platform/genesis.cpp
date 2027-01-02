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

#include "genesis.h"
#include "../engine.h"
#include "../../ta-log.h"
#include <string.h>
#include <math.h>

// RG: MegaSampleDK: lê a amostra na taxa do driver com filtro (seno cardinal com janela de Kaiser, o mesmo que o compilador da ROM
// usa), e não pulando pontos: uma amostra de 44 kHz tocada a 13,3 kHz enchia o som de chiado e notas falsas.
// No console não custa nada: lá o som já vem pronto na ROM
#define RG_FILTRO_Z 10
#define RG_FILTRO_N 256
static double rgFiltra(DivSample* s, int pos, double frac, double passo, bool tras, bool volta) {
  static float tab[RG_FILTRO_Z*RG_FILTRO_N+2];
  static bool pronta=[]() {
    auto i0=[](double x) { double r=1.0, t=1.0; for (int k=1; k<30; k++) { t*=(x/(2.0*k))*(x/(2.0*k)); r+=t; } return r; };
    for (int i=0; i<=RG_FILTRO_Z*RG_FILTRO_N; i++) {
      double x=(double)i/RG_FILTRO_N, w=x/RG_FILTRO_Z;
      tab[i]=((i==0)?1.0:(sin(M_PI*x)/(M_PI*x)))*i0(5.0*sqrt(1.0-w*w))/i0(5.0);
    }
    tab[RG_FILTRO_Z*RG_FILTRO_N+1]=0;
    return true;
  }();
  (void)pronta;
  double fc=(passo>1.0)?(1.0/passo):1.0;
  int meia=MIN(4096,(int)(RG_FILTRO_Z/fc)), n=s->samples;
  bool dezesseis=(s->depth==DIV_SAMPLE_DEPTH_16BIT && s->data16!=NULL);
  bool gira=(!tras && s->isLoopable() && s->loopEnd>s->loopStart);
  int ini=s->loopStart, fim=s->loopEnd, tam=fim-ini;
  double soma=0, peso=0;
  for (int k=-meia; k<=meia+1; k++) {
    double x=fabs(k-frac)*fc*RG_FILTRO_N;
    if (x>=RG_FILTRO_Z*RG_FILTRO_N) continue;
    int xi=(int)x;
    double h=tab[xi]+(tab[xi+1]-tab[xi])*(x-xi);
    peso+=h;
    int p=pos+k;
    if (gira) {
      if (p>=fim) p=ini+(p-ini)%tam;
      else if (volta && p<ini) p=fim-1-(ini-1-p)%tam;
    }
    if (p<0 || p>=n) continue;
    if (tras) p=n-1-p;
    soma+=h*(dezesseis?(s->data16[p]/256.0):s->data8[p]);
  }
  return (peso!=0)?(soma/peso):0.0;
}

#define CHIP_FREQBASE fmFreqBase
#define CHIP_DIVIDER fmDivBase

#define IS_REALLY_MUTED(x) (isMuted[x] && (x<5 || !softPCM || (isMuted[5] && rgPcmMudo())))

void DivOPNInterface::ymfm_set_timer(uint32_t tnum, int32_t duration_in_clocks) {
  if (tnum==1) {
    setB=duration_in_clocks;
  } else if (tnum==0) {
    setA=duration_in_clocks;
  }
}

void DivOPNInterface::clock(int cycles) {
  if (setA>=0) {
    countA-=cycles;
    if (countA<0) {
      m_engine->engine_timer_expired(0);
      countA+=setA;
    }
  }
  if (setB>=0) {
    countB-=cycles;
    if (countB<0) {
      m_engine->engine_timer_expired(1);
      countB+=setB;
    }
  }
}

void DivPlatformGenesis::processDAC(int iRate) {
  if (interruptSim>0) {
    interruptSim--;
    return;
  }
  if (softPCM) {
    softPCMTimer+=rgPcmRate;
    while (softPCMTimer>iRate) {
      softPCMTimer-=iRate;

      // RG: XGM: sem sample tocando, o driver desliga o DAC e o FM 6 volta a soar
      if (rgXgm) {
        if (!rgPcmAtivo()) {
          if (rgMsdk) {   // (o driver nunca desliga o DAC: silêncio)
            if (!rgMsdkQuiet) dacWrite=0x80;
            rgMsdkQuiet=true;
            for (int i=rgPcm0; i<rgPcm1; i++) chan[i].dacOutput=0;
            continue;
          }
          if (pendingWrites[0x2b]>0) {
            dacWrite=0x80;
            rWrite(0x2b,0);
          }
          for (int i=rgPcm0; i<rgPcm1; i++) chan[i].dacOutput=0;
          continue;
        }
      }

      rgMsdkQuiet=false;
      int sample=0;
      double rgSoma=0;   // MegaSampleDK: a soma das vozes, sem arredondar
      for (int i=rgPcm0; i<rgPcm1; i++) {
        if (chan[i].dacSample==-2) {   // MegaSampleDK: onda, em volta
          if (isMuted[i] || !chan[i].active) {
            chan[i].dacOutput=0;
          } else {
            // a média do trecho da onda que cabe nesta amostra (e não um ponto só): bem menos chiado e notas falsas.
            // Custo zero no console: lá o som já vem pronto na ROM
            Channel::PcmWave& w=chan[i].wv;
            double p=chan[i].dacPos+(double)chan[i].dacPeriod/rgPcmRate, larg=MAX(1.0,(double)chan[i].dacRate/rgPcmRate), fim=p+larg, soma=0;
            while (p<fim-1e-9) {
              double q=MIN(fim,floor(p+1e-9)+1.0);
              soma+=(q-p)*(CLAMP(w.ws.output[(unsigned int)(p+1e-9)%w.len],0,255)-127.5);
              p=q;
            }
            double v=soma/larg*rgMsdkVol[chan[i].outVol&127];
            chan[i].dacOutput=(int)round(v);
            rgSoma+=rgMsdk8?chan[i].dacOutput:v;
          }
          chan[i].dacPeriod+=chan[i].dacRate;
          chan[i].dacPos=(chan[i].dacPos+chan[i].dacPeriod/rgPcmRate)%chan[i].wv.len;
          chan[i].dacPeriod%=rgPcmRate;
        } else if (chan[i].dacSample!=-1) {
          DivSample* s=parent->getSample(chan[i].dacSample);
          if (!isMuted[i] && s->samples>0 && chan[i].dacPos<s->samples) {
            if (parent->song.compatFlags.noOPN2Vol) {
              chan[i].dacOutput=s->data8[chan[i].dacDirection?(s->samples-chan[i].dacPos-1):chan[i].dacPos];
            } else {
              chan[i].dacOutput=(s->data8[chan[i].dacDirection?(s->samples-chan[i].dacPos-1):chan[i].dacPos]*dacVolTable[chan[i].outVol])>>7;
            }
            // MegaSampleDK: cada voz já vem no volume final, e a soma nunca satura (o compilador da ROM garante)
            if (rgMsdk) {
              double v=rgFiltra(s,chan[i].dacPos,(double)chan[i].dacPeriod/rgPcmRate,(double)chan[i].dacRate/rgPcmRate,chan[i].dacDirection,chan[i].wv.volta)*rgMsdkVol[chan[i].outVol&127];
              chan[i].dacOutput=(int)round(v);
              rgSoma+=rgMsdk8?chan[i].dacOutput:v;
            } else {
              sample+=chan[i].dacOutput;
            }
            if (rgXgm && !rgMsdk) sample=CLAMP(sample,-128,127);   // RG: o driver satura a cada canal somado
          } else {
            chan[i].dacOutput=0;
          }
          chan[i].dacPeriod+=chan[i].dacRate;
          if (chan[i].dacPeriod>=(rgPcmRate)) {
            if (s->samples>0) {
              while (chan[i].dacPeriod>=(rgPcmRate)) {
                ++chan[i].dacPos;
                if (!chan[i].dacDirection && (s->isLoopable() && chan[i].dacPos>=(unsigned int)s->loopEnd)) {
                  chan[i].dacPos=s->loopStart;
                  chan[i].wv.volta=true;
                } else if (chan[i].dacPos>=s->samples) {
                  chan[i].dacSample=-1;
                  chan[i].dacPeriod=0;
                  break;
                }
                chan[i].dacPeriod-=(rgPcmRate);
              }
            } else {
              chan[i].dacSample=-1;
            }
          }
        }
      }
      if (rgMsdk) sample=(int)round(rgSoma);
      //sample>>=1;
      if (sample<-128) sample=-128;
      if (sample>127) sample=127;
      dacWrite=(unsigned char)(sample+0x80);
    }
  } else {
    if (chan[5].dacMode && chan[5].dacSample!=-1) {
      // artificial limit
      chan[5].dacPeriod+=MIN(192000,chan[5].dacRate);
      while (chan[5].dacPeriod>=iRate) {
        DivSample* s=parent->getSample(chan[5].dacSample);
        if (s->samples>0 && chan[5].dacPos<s->samples) {
          if (!isMuted[5]) {
            int sample;
            if (parent->song.compatFlags.noOPN2Vol) {
              sample=s->data8[chan[5].dacDirection?(s->samples-chan[5].dacPos-1):chan[5].dacPos];
            } else {
              sample=(s->data8[chan[5].dacDirection?(s->samples-chan[5].dacPos-1):chan[5].dacPos]*dacVolTable[chan[5].outVol])>>7;
            }
            dacWrite=(unsigned char)(sample+0x80);
          }
          chan[5].dacPos++;
          chan[5].dacPeriod-=iRate;
          if (!chan[5].dacDirection && (s->isLoopable() && chan[5].dacPos>=(unsigned int)s->loopEnd)) {
            chan[5].dacPos=s->loopStart;
          } else if (chan[5].dacPos>=s->samples) {
            chan[5].dacSample=-1;
            // RG: o VGM Music Maker desliga o DAC no fim da amostra
            if (parent->song.compatFlags.brokenDACMode || rgVge) {
              rWrite(0x2b,0);
            }
            chan[5].dacPeriod=0;
            break;
          }
        } else {
          chan[5].dacSample=-1;
          chan[5].dacPeriod=0;
          break;
        }
      }
    }
  }
}

// RG: congela a onda do canal: algoritmo 7, ataque imediato e sem queda. A 1/4 de volta por 64 amostras do chip o OP4
// (MULT 1) para no pico; o OP2 (MULT 3) anda 3/4 de volta no mesmo tempo e para no fundo. A frequência zero segura os dois ali.
void DivPlatformGenesis::rgFmFreeze(int ch) {
  Channel& c=chan[ch];
  DivInstrumentFM p;
  p.alg=7;
  p.fb=0;
  p.fms=0;
  p.ams=0;
  for (int i=0; i<4; i++) {
    DivInstrumentFM::Operator& op=p.op[i];
    op.enable=false;   // (o TL normal do canal fica em 127; o da amostra é escrito por fora)
    op.am=0; op.ar=31; op.dr=0; op.d2r=0; op.rr=15; op.sl=0; op.rs=0; op.dt=3; op.ssgEnv=0; op.tl=127; op.kvs=0;
    op.mult=(i==2)?3:1;
  }
  c.state=p;
  c.opMask=15;
  for (int i=0; i<4; i++) {
    unsigned short baseAddr=chanOffs[ch]|opOffs[i];
    DivInstrumentFM::Operator& op=c.state.op[i];
    oldWrites[baseAddr+ADDR_TL]=-1;
    rWrite(baseAddr+ADDR_TL,127);
    rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
    rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
    rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
    rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
    rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
    rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
  }
  rWrite(chanOffs[ch]+ADDR_FB_ALG,7);
  rWrite(chanOffs[ch]+ADDR_LRAF,IS_REALLY_MUTED(ch)?0:(c.pan<<6));
  c.keyOn=true;
  c.keyOff=false;
  c.freqChanged=true;
  c.fp.on=true;
  c.fp.force=false;
  c.fp.silent=true;
  c.fp.state=0;
  c.fp.want[0]=c.fp.want[1]=127;
  c.fp.last[0]=c.fp.last[1]=127;
}

// RG: o canal volta a ser de FM: tudo do instrumento é escrito de novo
void DivPlatformGenesis::rgFmLeave(int ch) {
  bool force=chan[ch].fp.force;
  chan[ch].fp=Channel::FmPcm();
  chan[ch].fp.force=force;
  chan[ch].insChanged=true;
  chan[ch].sampleNote=DIV_NOTE_NULL;
  chan[ch].sampleNoteDelta=0;
  for (int i=0; i<4; i++) oldWrites[(chanOffs[ch]|opOffs[i])+ADDR_TL]=-1;
}

void DivPlatformGenesis::rgFmOut(int ch, int amp) {
  Channel::FmPcm& f=chan[ch].fp;
  int tl=127;
  if (!isMuted[ch] && amp!=0) tl=MIN(127,rgFmTL[(amp<0)?-amp:amp]+127-(chan[ch].outVol&127));
  if ((chan[ch].outVol&127)==0) tl=127;
  f.want[0]=(amp>0)?tl:127;
  f.want[1]=(amp<0)?tl:127;
}

void DivPlatformGenesis::rgFmRun(int iRate, std::vector<DivDelayedWrite>* stream, int time) {
  // no VGM os dois lados são escritos a cada passo: a cadência fixa vira data stream
  auto put=[&](int ch) {
    if (stream==NULL) return;
    stream->push_back(DivDelayedWrite(time,0x40000000+ch*4,chanOffs[ch]+0x4c,chan[ch].fp.want[0]));
    stream->push_back(DivDelayedWrite(time,0x40000001+ch*4,chanOffs[ch]+0x48,chan[ch].fp.want[1]));
  };
  for (int i=0; i<5; i++) {
    Channel::FmPcm& f=chan[i].fp;
    if (!f.on || f.state==0) continue;
    if (f.state==1) {
      if (stream==NULL && !writes.empty()) continue;
      f.state=2;
      f.time=0;
    }
    if (f.state==2) {
      f.time+=((double)chipClock/144.0)/(double)iRate;
      if (f.time<64.0) continue;
      if (stream!=NULL) {
        stream->push_back(DivDelayedWrite(time,0x3ffffff0,chanOffs[i]+ADDR_FREQH,0));
        stream->push_back(DivDelayedWrite(time,0x3ffffff1,chanOffs[i]+ADDR_FREQ,0));
      } else {
        immWrite(chanOffs[i]+ADDR_FREQH,0);
        immWrite(chanOffs[i]+ADDR_FREQ,0);
      }
      f.state=3;
      f.first=true;
    }
    DivSample* s=(f.sample>=0 && f.sample<parent->song.sampleLen)?parent->getSample(f.sample):NULL;
    if (s==NULL || s->samples<1 || s->data8==NULL || f.rate<=0) {
      if (!f.silent) {
        rgFmOut(i,0);
        put(i);
        f.silent=true;
      }
      continue;
    }
    // a taxa da própria amostra, até 26,6 kHz (acima disso, pula amostras)
    double step=MIN(f.rate,(double)chipClock/288.0);
    if (f.first) {
      f.first=false;
      f.period=0;
    } else {
      f.period+=step;
      if (f.period<iRate) continue;
      f.period-=iRate;
      if (f.period>=iRate) f.period=0;
      f.pos+=f.rate/step;
      if (!f.dir && s->isLoopable() && f.pos>=s->loopEnd) {
        f.pos-=MAX(1,s->loopEnd-s->loopStart);
        if (f.pos<s->loopStart || f.pos>=s->loopEnd) f.pos=s->loopStart;
      } else if (f.pos>=s->samples) {
        f.sample=-1;
        rgFmOut(i,0);
        put(i);
        f.silent=true;
        continue;
      }
    }
    int p=(int)f.pos;
    if (p>=(int)s->samples) p=s->samples-1;
    rgFmOut(i,s->data8[f.dir?(s->samples-p-1):p]);
    f.silent=false;
    put(i);
  }
}

// RG: põe na frente da fila o próximo TL de amostra, dividindo a vez com as outras escritas
void DivPlatformGenesis::rgFmPump() {
  if (flushFirst || skipRegisterWrites) return;
  if (!writes.empty() && (writes.front().urgent || writes.front().addrOrVal || rgFmTurn)) {
    rgFmTurn=false;
    return;
  }
  for (int k=0; k<10; k++) {
    int n=(rgFmNext+k)%10;
    int ch=n>>1;
    int side=n&1;
    Channel::FmPcm& f=chan[ch].fp;
    if (!f.on || f.state!=3 || f.want[side]==f.last[side]) continue;
    f.last[side]=f.want[side];
    urgentWrite(chanOffs[ch]+(side?0x48:0x4c),f.want[side]);
    rgFmNext=(n+1)%10;
    rgFmTurn=true;
    return;
  }
}

void DivPlatformGenesis::rgFmStream(std::vector<DivDelayedWrite>& stream, int sRate, size_t len) {
  if (!rgFmPcm) return;
  for (size_t i=0; i<len; i++) rgFmRun(sRate,&stream,i);
}

void DivPlatformGenesis::acquire_nuked(short** buf, size_t len) {
  thread_local short o[2];
  thread_local int os[2];

  for (int i=0; i<(rgXgm?(rgPcm1+1):7); i++) {
    oscBuf[i]->begin(len);
  }

  for (size_t h=0; h<len; h++) {
    processDAC(rate);
    if (rgFmPcm) {
      rgFmRun(rate,NULL,0);
      rgFmPump();
    }

    if (delay>0) delay--;

    os[0]=0; os[1]=0;
    for (int i=0; i<6; i++) {
      if (!writes.empty()) {
        QueuedWrite& w=writes.front();
        if (delay<=0 || w.urgent) {
          if (w.addr==0xfffffffe) {
            delay=w.val*3;
            writes.pop_front();
          } else if (w.addrOrVal) {
            //logV("%.3x=%.2x",w.addr,w.val);
            OPN2_Write(&fm,0x1+((w.addr>>8)<<1),w.val);
            regPool[w.addr&0x1ff]=w.val;
            writes.pop_front();

            if (dacWrite>=0) {
              if (!canWriteDAC) {
                canWriteDAC=true;
              } else {
                urgentWrite(0x2a,dacWrite);
                dacWrite=-1;
                canWriteDAC=writes.empty();
              }
            }
          } else {
            if (fm.write_busy==0) {
              OPN2_Write(&fm,0x0+((w.addr>>8)<<1),w.addr);
              w.addrOrVal=true;
            }
          }
        } else {
          if (dacWrite>=0) {
            if (!canWriteDAC) {
              canWriteDAC=true;
            } else {
              urgentWrite(0x2a,dacWrite);
              dacWrite=-1;
              canWriteDAC=writes.empty();
            }
          }
        }
      } else {
        canWriteDAC=true;
        if (dacWrite>=0) {
          urgentWrite(0x2a,dacWrite);
          dacWrite=-1;
        }
        flushFirst=false;
      }
      
      OPN2_Clock(&fm,o);
      if (chipType==2) {
        os[0]+=CLAMP(o[0],-8192,8191);
        os[1]+=CLAMP(o[1],-8192,8191);
      } else {
        os[0]+=o[0];
        os[1]+=o[1];
      }
      //OPN2_Write(&fm,0,0);
      if (i==5) {
        if (fm.dacen) {
          if (softPCM) {
            if (rgXgm) oscBuf[5]->putSample(h,0);
            for (int j=rgPcm0; j<rgPcm1; j++) oscBuf[j]->putSample(h,chan[j].dacOutput<<6);
          } else {
            oscBuf[i]->putSample(h,((fm.dacdata^0x100)-0x100)<<6);
            oscBuf[6]->putSample(h,0);
          }
        } else {
          oscBuf[i]->putSample(h,CLAMP(fm.ch_out[i]<<(chipType==2?1:6),-32768,32767));
          for (int j=6; j<rgPcm1; j++) oscBuf[j]->putSample(h,0);
        }
      } else {
        oscBuf[i]->putSample(h,CLAMP(fm.ch_out[i]<<(chipType==2?1:6),-32768,32767));
      }
    }
    
    if (chipType!=2) os[0]=(os[0]<<5);
    if (os[0]<-32768) os[0]=-32768;
    if (os[0]>32767) os[0]=32767;

    if (chipType!=2) os[1]=(os[1]<<5);
    if (os[1]<-32768) os[1]=-32768;
    if (os[1]>32767) os[1]=32767;
  
    buf[0][h]=os[0];
    buf[1][h]=os[1];
  }

  for (int i=0; i<(rgXgm?(rgPcm1+1):7); i++) {
    oscBuf[i]->end(len);
  }
}

void DivPlatformGenesis::acquire_ymfm(short** buf, size_t len) {
  thread_local int os[2];

  ymfm::ym2612::fm_engine* fme=fm_ymfm->debug_engine();

  for (int i=0; i<(rgXgm?(rgPcm1+1):7); i++) {
    oscBuf[i]->begin(len);
  }

  for (size_t h=0; h<len; h++) {
    processDAC(rate);
    if (rgFmPcm) {
      rgFmRun(rate,NULL,0);
      rgFmPump();
    }

    if (delay>0) delay--;
  
    os[0]=0; os[1]=0;
    if (!writes.empty()) {
      QueuedWrite& w=writes.front();
      if (delay<=0 || w.urgent) {
        if (w.addr==0xfffffffe) {
          delay=w.val;
        } else {
          fm_ymfm->write(0x0+((w.addr>>8)<<1),w.addr);
          fm_ymfm->write(0x1+((w.addr>>8)<<1),w.val);
          if (useYMFM==3) {
            rgvgm_write(&fm_vgm,0x0+((w.addr>>8)<<1),w.addr&0xff);
            rgvgm_write(&fm_vgm,0x1+((w.addr>>8)<<1),w.val);
          }
          regPool[w.addr&0x1ff]=w.val;
        }
        writes.pop_front();

        if (dacWrite>=0) {
          if (!canWriteDAC) {
            canWriteDAC=true;
          } else {
            urgentWrite(0x2a,dacWrite);
            dacWrite=-1;
            canWriteDAC=writes.empty();
          }
        }
      } else {
        if (dacWrite>=0) {
          if (!canWriteDAC) {
            canWriteDAC=true;
          } else {
            urgentWrite(0x2a,dacWrite);
            dacWrite=-1;
            canWriteDAC=writes.empty();
          }
        }
      }
    } else {
      canWriteDAC=true;
      if (dacWrite>=0) {
        urgentWrite(0x2a,dacWrite);
        dacWrite=-1;
      }
      flushFirst=false;
    }
    
    if (chipType==1) {
      fm_ymfm->generate(&out_ymfm);
    } else {
      ((ymfm::ym3438*)fm_ymfm)->generate(&out_ymfm);
    }
    iface.clock();
    os[0]=out_ymfm.data[0];
    os[1]=out_ymfm.data[1];
    if (useYMFM==3 && fm_vgm.data) {   // libvgm: a saída é a dele; o ymfm fica para o osciloscópio
      thread_local int vl[1], vr[1];
      rgvgm_render(&fm_vgm,1,vl,vr);
      os[0]=vl[0]; os[1]=vr[0];
    }
    //OPN2_Write(&fm,0,0);

    for (int i=0; i<6; i++) {
      int chOut=(fme->debug_channel(i)->debug_output(0)+fme->debug_channel(i)->debug_output(1))<<5;
      if (chOut<-32768) chOut=-32768;
      if (chOut>32767) chOut=32767;
      if (i==5) {
        if (fm_ymfm->debug_dac_enable()) {
          if (softPCM) {
            if (rgXgm) oscBuf[5]->putSample(h,0);
            for (int j=rgPcm0; j<rgPcm1; j++) oscBuf[j]->putSample(h,chan[j].dacOutput<<6);
          } else {
            oscBuf[i]->putSample(h,((fm_ymfm->debug_dac_data()^0x100)-0x100)<<6);
            oscBuf[6]->putSample(h,0);
          }
        } else {
          oscBuf[i]->putSample(h,chOut);
          for (int j=6; j<rgPcm1; j++) oscBuf[j]->putSample(h,0);
        }
      } else {
        oscBuf[i]->putSample(h,chOut);
      }
    }
    
    if (os[0]<-32768) os[0]=-32768;
    if (os[0]>32767) os[0]=32767;

    if (os[1]<-32768) os[1]=-32768;
    if (os[1]>32767) os[1]=32767;
  
    buf[0][h]=os[0];
    buf[1][h]=os[1];
  }

  for (int i=0; i<(rgXgm?(rgPcm1+1):7); i++) {
    oscBuf[i]->end(len);
  }
}

const unsigned char chanMap276[6]={
  1, 5, 3, 0, 4, 2
};

// thanks LTVA
inline void DivPlatformGenesis::acquire276OscSub(int h) {
  if (fm_276.fsm_cnt2[1]==0 && llePrevCycle!=0) {
    lleCycle=0;
  }

  llePrevCycle=fm_276.fsm_cnt2[1];

  if (fm_276.flags==fmopn2_flags_ym3438) {
    lleOscData[lleCycle/(24*2)]+=fm_276.out_l+fm_276.out_r;

    lleCycle++;

    if (lleCycle==(144*2)) {
      lleCycle=0;

      for (int i=0; i<6; i++) {
        if ((softPCM && ((chanMap276[i]!=5) || !chan[5].dacMode)) || (!softPCM)) {
          oscBuf[chanMap276[i]]->putSample(h,lleOscData[i]);
        }
        lleOscData[i]=0;
      }

      if (softPCM && (rgXgm || chan[5].dacMode)) {
        for (int j=rgPcm0; j<rgPcm1; j++) oscBuf[j]->putSample(h,chan[j].dacOutput<<6);
      } else {
        oscBuf[6]->putSample(h,0);
      }
    }
  } else {
    for (int i=0; i<6; i++) {
      if (lleCycle==((7+i)*12)) {
        oscBuf[i]->putSample(h,(fm_276.osc_out>>1)*4);
      }
    }

    lleCycle++;

    if (lleCycle==(144*2)) {
      lleCycle=0;

      for (int i=0; i<6; i++) {
        // we cannot do this anymore
        //oscBuf[i]->putSample(h,>>=1);
      }

      if (softPCM && (rgXgm || chan[5].dacMode)) {
        for (int j=rgPcm0; j<rgPcm1; j++) oscBuf[j]->putSample(h,chan[j].dacOutput<<6);
      } else {
        oscBuf[6]->putSample(h,0);
      }
    }
  }
}

// thanks LTVA
void DivPlatformGenesis::acquire_nuked276(short** buf, size_t len) {
  for (int i=0; i<(rgXgm?(rgPcm1+1):7); i++) {
    oscBuf[i]->begin(len);
  }

  for (size_t h=0; h<len; h++) {
    processDAC(rate);
    if (rgFmPcm) {
      rgFmRun(rate,NULL,0);
      rgFmPump();
    }

    int sum_l=0;
    int sum_r=0;

    int sample_l=0;
    int sample_r=0;

    bool was_reg_write=false;

    //lleCycle=0;

    if (delay>0) delay--;

    if (!writes.empty()) {
      QueuedWrite& w=writes.front();
      if (delay<=0 || w.urgent) {
        if (w.addr==0xfffffffe) {
          delay=w.val;
          writes.pop_front();
        } else if (w.addrOrVal) {
          //logV("%.3x=%.2x",w.addr,w.val);
          //OPN2_Write(&fm,0x1+((w.addr>>8)<<1),w.val);
          was_reg_write=true;

          fm_276.input.address=w.addr<0x100?0:2;
          fm_276.input.data=w.addr&0xff;
          fm_276.input.wr=1;
          FMOPN2_Clock(&fm_276,0);
          sum_l+=fm_276.out_l;
          sum_r+=fm_276.out_r;

          acquire276OscSub(h);

          fm_276.input.wr=0;
          FMOPN2_Clock(&fm_276,1);
          sum_l+=fm_276.out_l;
          sum_r+=fm_276.out_r;

          acquire276OscSub(h);

          if (chipType==2) {
            if (!o_bco && fm_276.o_bco) {
              dacShifter=(dacShifter<<1)|fm_276.o_so;

              if (o_lro!=fm_276.o_lro) {
                if (o_lro)
                  sample_l=dacShifter;
                else
                  sample_r=dacShifter;
              }

              o_lro=fm_276.o_lro;
            }
            o_bco=fm_276.o_bco;
          }

          for (int c=0; c<17; c++) {
            FMOPN2_Clock(&fm_276,0);
            sum_l+=fm_276.out_l;
            sum_r+=fm_276.out_r;

            acquire276OscSub(h);

            FMOPN2_Clock(&fm_276,1);
            sum_l+=fm_276.out_l;
            sum_r+=fm_276.out_r;

            acquire276OscSub(h);

            if (chipType==2) {
              if (!o_bco && fm_276.o_bco) {
                dacShifter=(dacShifter<<1)|fm_276.o_so;

                if (o_lro!=fm_276.o_lro) {
                  if (o_lro)
                    sample_l=dacShifter;
                  else
                    sample_r=dacShifter;
                }

                o_lro=fm_276.o_lro;
              }
              o_bco=fm_276.o_bco;
            }
          }

          fm_276.input.address=w.addr<0x100?1:3;
          fm_276.input.data=w.val;
          fm_276.input.wr=1;
          FMOPN2_Clock(&fm_276,0);
          sum_l+=fm_276.out_l;
          sum_r+=fm_276.out_r;
          fm_276.input.wr=0;

          acquire276OscSub(h);

          FMOPN2_Clock(&fm_276,1);
          sum_l+=fm_276.out_l;
          sum_r+=fm_276.out_r;

          acquire276OscSub(h);

          if (chipType==2) {
            if (!o_bco && fm_276.o_bco) {
              dacShifter=(dacShifter<<1)|fm_276.o_so;

              if (o_lro!=fm_276.o_lro) {
                if (o_lro)
                  sample_l=dacShifter;
                else
                  sample_r=dacShifter;
              }

              o_lro=fm_276.o_lro;
            }
            o_bco=fm_276.o_bco;
          }

          for (int c=0; c<83; c++) {
            FMOPN2_Clock(&fm_276,0);
            sum_l+=fm_276.out_l;
            sum_r+=fm_276.out_r;

            acquire276OscSub(h);

            FMOPN2_Clock(&fm_276,1);
            sum_l+=fm_276.out_l;
            sum_r+=fm_276.out_r;

            acquire276OscSub(h);

            if (chipType==2) {
              if (!o_bco && fm_276.o_bco) {
                dacShifter=(dacShifter<<1)|fm_276.o_so;

                if (o_lro!=fm_276.o_lro) {
                  if (o_lro) {
                    sample_l=dacShifter;
                  } else {
                    sample_r=dacShifter;
                  }
                }

                o_lro=fm_276.o_lro;
              }
              o_bco=fm_276.o_bco;
            }
          }

          regPool[w.addr&0x1ff]=w.val;
          writes.pop_front();

          if (dacWrite>=0) {
            if (!canWriteDAC) {
              canWriteDAC=true;
            } else {
              urgentWrite(0x2a,dacWrite);
              dacWrite=-1;
              canWriteDAC=writes.empty();
            }
          }
        } else {
          w.addrOrVal=true;
        }
      } else {
        if (dacWrite>=0) {
          if (!canWriteDAC) {
            canWriteDAC=true;
          } else {
            urgentWrite(0x2a,dacWrite);
            dacWrite=-1;
            canWriteDAC=writes.empty();
          }
        }
      }
    } else {
      canWriteDAC=true;
      if (dacWrite>=0) {
        urgentWrite(0x2a,dacWrite);
        dacWrite=-1;
      }
      flushFirst=false;
    }

    for (int j=0; j<(was_reg_write?(144-83-19):144); j++) {
      FMOPN2_Clock(&fm_276,0);
      sum_l+=fm_276.out_l;
      sum_r+=fm_276.out_r;

      acquire276OscSub(h);

      FMOPN2_Clock(&fm_276,1);
      sum_l+=fm_276.out_l;
      sum_r+=fm_276.out_r;

      acquire276OscSub(h);

      if (chipType==2) {
        if (!o_bco && fm_276.o_bco) {
          dacShifter=(dacShifter<<1)|fm_276.o_so;

          if (o_lro!=fm_276.o_lro) {
            if (o_lro)
              sample_l=dacShifter;
            else
              sample_r=dacShifter;
          }

          o_lro=fm_276.o_lro;
        }
        o_bco=fm_276.o_bco;
      }
    }

    if (chipType==2) {
      buf[0][h]=sample_l;
      buf[1][h]=sample_r;
    } else {
      buf[0][h]=(sum_l*3)>>2;
      buf[1][h]=(sum_r*3)>>2;
    }
  }

  for (int i=0; i<(rgXgm?(rgPcm1+1):7); i++) {
    oscBuf[i]->end(len);
  }
}

void DivPlatformGenesis::acquire(short** buf, size_t len) {
  if (useYMFM==2) {
    acquire_nuked276(buf,len);
  } else if (useYMFM==1 || useYMFM==3) {
    acquire_ymfm(buf,len);
  } else {
    acquire_nuked(buf,len);
  }
}

void DivPlatformGenesis::fillStream(std::vector<DivDelayedWrite>& stream, int sRate, size_t len) {
  writes.clear();
  rgFmStream(stream,sRate,len);
  for (size_t i=0; i<len; i++) {
    processDAC(sRate);

    if (dacWrite>=0) {
      urgentWrite(0x2a,dacWrite);
      dacWrite=-1;
    }

    while (!writes.empty()) {
      QueuedWrite& w=writes.front();
      stream.push_back(DivDelayedWrite(i,w.addr,w.val));
      writes.pop_front();
    }
  }
  regWrites.clear();
}

void DivPlatformGenesis::tick(bool sysTick) {
  if (sysTick) {
    interruptSim=interruptSimCycles*(useYMFM==0?4:1);
  }

  for (int i=0; i<(softPCM?rgPcm1:6); i++) {
    if (i==2 && extMode) continue;
    chan[i].std.next();

    if (chan[i].std.vol.had) {
      int inVol=chan[i].std.vol.val;
      if ((chan[i].dacMode || chan[i].fp.on) && inVol>0) {
        inVol+=63;
      }
      chan[i].outVol=VOL_SCALE_LOG_BROKEN(chan[i].vol,MIN(127,inVol),127);
      if (i<6) for (int j=0; j<4; j++) {
        unsigned short baseAddr=chanOffs[i]|opOffs[j];
        DivInstrumentFM::Operator& op=chan[i].state.op[j];
        if (isMuted[i] || !op.enable) {
          rWrite(baseAddr+ADDR_TL,127);
        } else {
          if (KVS(i,j)) {
            rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[i].outVol&0x7f,127));
          } else {
            rWrite(baseAddr+ADDR_TL,op.tl);
          }
        }
      }
    }

    if (rgSmp(i)) {
      if (NEW_ARP_STRAT) {
        chan[i].handleArp();
      } else if (chan[i].std.arp.had && !chan[i].rawFreq) {
        if (!chan[i].inPorta) {
          chan[i].baseFreq=parent->calcBaseFreq(1,1,parent->calcArp(chan[i].note,chan[i].std.arp.val),false);
        }
        chan[i].freqChanged=true;
      }
    } else {
      if (NEW_ARP_STRAT) {
        chan[i].handleArp();
      } else if (chan[i].std.arp.had && !chan[i].rawFreq) {
        if (!chan[i].inPorta) {
          chan[i].baseFreq=NOTE_FNUM_BLOCK(parent->calcArp(chan[i].note,chan[i].std.arp.val),11,chan[i].state.block);
        }
        chan[i].freqChanged=true;
      }
    }

    if (i>=5 && chan[i].dacMode) {
      if (chan[i].std.panL.had) {
        chan[5].pan&=1;
        chan[5].pan|=chan[i].std.panL.val?2:0;
      }
      if (chan[i].std.panR.had) {
        chan[5].pan&=2;
        chan[5].pan|=chan[i].std.panR.val?1:0;
      }
      if (chan[i].std.panL.had || chan[i].std.panR.had) {
        rWrite(chanOffs[5]+ADDR_LRAF,(IS_REALLY_MUTED(i)?0:(chan[5].pan<<6))|(chan[5].state.fms&7)|((chan[5].state.ams&3)<<4));
      }
    } else if (chan[i].fp.on) {
      if (chan[i].std.panL.had) chan[i].pan=(chan[i].pan&1)|(chan[i].std.panL.val?2:0);
      if (chan[i].std.panR.had) chan[i].pan=(chan[i].pan&2)|(chan[i].std.panR.val?1:0);
      if (chan[i].std.panL.had || chan[i].std.panR.had) rWrite(chanOffs[i]+ADDR_LRAF,IS_REALLY_MUTED(i)?0:(chan[i].pan<<6));
    } else {
      if (chan[i].std.panL.had) {
        chan[i].pan=chan[i].std.panL.val&3;
        if (i<6) {
          rWrite(chanOffs[i]+ADDR_LRAF,(IS_REALLY_MUTED(i)?0:(chan[i].pan<<6))|(chan[i].state.fms&7)|((chan[i].state.ams&3)<<4));
        }
      }
    }

    if (chan[i].std.pitch.had) {
      if (chan[i].std.pitch.mode) {
        chan[i].pitch2+=chan[i].std.pitch.val;
        CLAMP_VAR(chan[i].pitch2,-1048576,1048575);
      } else {
        chan[i].pitch2=chan[i].std.pitch.val;
      }
      chan[i].freqChanged=true;
    }

    if (chan[i].dacSample==-2) {   // RG: onda no canal de PCM
      Channel::PcmWave& w=chan[i].wv;
      if (chan[i].std.wave.had && (w.num!=chan[i].std.wave.val || w.ws.activeChanged())) {
        w.num=chan[i].std.wave.val;
        w.ws.changeWave1(w.num);
      }
      if (chan[i].active) w.ws.tick();
    }

    if (i>=5 && chan[i].std.phaseReset.had) {
      if (chan[i].std.phaseReset.val==1 && chan[i].dacMode) {
        chan[i].dacPos=0;
      }
    }

    if (i>=6) continue;

    if (chan[i].fp.on) {   // RG: amostra: as macros de FM não valem
      if (chan[i].std.phaseReset.had && chan[i].std.phaseReset.val==1) {
        chan[i].fp.pos=0;
        chan[i].fp.first=true;
      }
      continue;
    }

    if (chan[i].std.phaseReset.had) {
      if (chan[i].std.phaseReset.val==1 && chan[i].active) {
        chan[i].keyOn=true;
      }
    }

    if (chan[i].std.alg.had) {
      chan[i].state.alg=chan[i].std.alg.val;
      rWrite(chanOffs[i]+ADDR_FB_ALG,(chan[i].state.alg&7)|(chan[i].state.fb<<3));
      if (!parent->song.compatFlags.algMacroBehavior) for (int j=0; j<4; j++) {
        unsigned short baseAddr=chanOffs[i]|opOffs[j];
        DivInstrumentFM::Operator& op=chan[i].state.op[j];
        if (isMuted[i] || !op.enable) {
          rWrite(baseAddr+ADDR_TL,127);
        } else {
          if (KVS(i,j)) {
            rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[i].outVol&0x7f,127));
          } else {
            rWrite(baseAddr+ADDR_TL,op.tl);
          }
        }
      }
    }
    if (chan[i].std.fb.had) {
      chan[i].state.fb=chan[i].std.fb.val;
      rWrite(chanOffs[i]+ADDR_FB_ALG,(chan[i].state.alg&7)|(chan[i].state.fb<<3));
    }
    if (chan[i].std.fms.had) {
      chan[i].state.fms=chan[i].std.fms.val;
      rWrite(chanOffs[i]+ADDR_LRAF,(IS_REALLY_MUTED(i)?0:(chan[i].pan<<6))|(chan[i].state.fms&7)|((chan[i].state.ams&3)<<4));
    }
    if (chan[i].std.ams.had) {
      chan[i].state.ams=chan[i].std.ams.val;
      rWrite(chanOffs[i]+ADDR_LRAF,(IS_REALLY_MUTED(i)?0:(chan[i].pan<<6))|(chan[i].state.fms&7)|((chan[i].state.ams&3)<<4));
    }
    if (chan[i].std.ex3.had) {
      lfoValue=(chan[i].std.ex3.val>7)?0:(8|(chan[i].std.ex3.val&7));
      rWrite(0x22,lfoValue);
    }
    if (chan[i].std.ex4.had && chan[i].active) {
      chan[i].opMask=chan[i].std.ex4.val&15;
      chan[i].opMaskChanged=true;
    }
    for (int j=0; j<4; j++) {
      unsigned short baseAddr=chanOffs[i]|opOffs[j];
      DivInstrumentFM::Operator& op=chan[i].state.op[j];
      DivMacroInt::IntOp& m=chan[i].std.op[j];
      if (m.am.had) {
        op.am=m.am.val;
        rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      }
      if (m.ar.had) {
        op.ar=m.ar.val;
        rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      }
      if (m.dr.had) {
        op.dr=m.dr.val;
        rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      }
      if (m.mult.had) {
        op.mult=m.mult.val;
        rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      }
      if (m.rr.had) {
        op.rr=m.rr.val;
        rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      }
      if (m.sl.had) {
        op.sl=m.sl.val;
        rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      }
      if (m.tl.had) {
        op.tl=m.tl.val;
        if (isMuted[i] || !op.enable) {
          rWrite(baseAddr+ADDR_TL,127);
        } else {
          if (KVS(i,j)) {
            rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[i].outVol&0x7f,127));
          } else {
            rWrite(baseAddr+ADDR_TL,op.tl);
          }
        }
      }
      if (m.rs.had) {
        op.rs=m.rs.val;
        rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      }
      if (m.dt.had) {
        op.dt=m.dt.val;
        rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      }
      if (m.d2r.had) {
        op.d2r=m.d2r.val;
        rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
      }
      if (m.ssg.had) {
        op.ssgEnv=m.ssg.val;
        rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
      }
    }
  }

  for (int i=0; i<512; i++) {
    if (pendingWrites[i]!=oldWrites[i]) {
      // RG: com nota de FM presa (fmUnder), a tecla fica: o DAC só cobre o canal, como no chip
      if (i==0x2b && pendingWrites[i]!=0 && !parent->song.compatFlags.brokenDACMode && !chan[5].fmUnder && !rgXgm) {
        if (chan[5].keyOn) chan[5].keyOn=false;
        chan[5].keyOff=true;
      }
      immWrite(i,pendingWrites[i]&0xff);
      oldWrites[i]=pendingWrites[i];
    }
  }

  // RG: 2Fxx: ataque da nota por baixo do DAC (o instrumento já saiu nas escritas acima)
  if (chan[5].underKey) {
    chan[5].underKey=false;
    if (chan[5].dacMode && !softPCM) {
      immWrite(0x28,0x00|konOffs[5]);
      immWrite(chanOffs[5]+ADDR_FREQH,chan[5].underFreq>>8);
      immWrite(chanOffs[5]+ADDR_FREQ,chan[5].underFreq&0xff);
      immWrite(0x28,(chan[5].opMask<<4)|konOffs[5]);
    }
  }

  int hardResetElapsed=0;
  bool mustHardReset=false;

  for (int i=0; i<6; i++) {
    if (i==2 && extMode) continue;
    if (chan[i].keyOn || chan[i].keyOff) {
      immWrite(0x28,0x00|konOffs[i]);
      if (chan[i].hardReset && chan[i].keyOn) {
        mustHardReset=true;
        for (int j=0; j<4; j++) {
          unsigned short baseAddr=chanOffs[i]|opOffs[j];
          immWrite(baseAddr+ADDR_SL_RR,0x0f);
          hardResetElapsed++;
        }
      }
      chan[i].keyOff=false;
    }
  }

  for (int i=0; i<csmChan; i++) {
    if (i==2 && extMode) continue;
    if (chan[i].freqChanged && i<6 && chan[i].fp.on) {
      // RG: amostra no canal de FM: a altura é a velocidade da amostra
      double off=1.0;
      Channel::FmPcm& f=chan[i].fp;
      if (f.sample>=0 && f.sample<parent->song.sampleLen) {
        DivSample* s=parent->getSample(f.sample);
        if (s->centerRate>=1) off=(double)s->centerRate/parent->getCenterRate();
      }
      chan[i].freq=parent->calcFreq(chan[i].baseFreq,chan[i].pitch,chan[i].fixedArp?chan[i].baseNoteOverride:chan[i].arpOff,chan[i].fixedArp,false,2,chan[i].pitch2,1,1);
      f.rate=MAX(1.0,chan[i].freq*off);
      if (chan[i].keyOn) {
        immWrite(chanOffs[i]+ADDR_FREQH,0x1c);   // F-Num 0x400, bloco 3
        immWrite(chanOffs[i]+ADDR_FREQ,0);
        hardResetElapsed+=2;
      }
      chan[i].freqChanged=false;
    }
    if (chan[i].freqChanged) {
      if (chan[i].rawFreq) {
        chan[i].freq=(chan[i].baseFreq+chan[i].pitch)&0x3fff;
      } else if (parent->song.compatFlags.linearPitch) {
        chan[i].freq=parent->calcFreq(chan[i].baseFreq,chan[i].pitch,chan[i].fixedArp?chan[i].baseNoteOverride:chan[i].arpOff,chan[i].fixedArp,false,2,chan[i].pitch2,chipClock,CHIP_FREQBASE,11,chan[i].state.block);
      } else {
        int fNum=parent->calcFreq(chan[i].baseFreq&0x7ff,chan[i].pitch,chan[i].fixedArp?chan[i].baseNoteOverride:chan[i].arpOff,chan[i].fixedArp,false,2,chan[i].pitch2,chipClock,CHIP_FREQBASE,11)+chan[i].rgVib;
        int block=(chan[i].baseFreq&0xf800)>>11;
        if (fNum<0) fNum=0;
        if (fNum>2047) {
          while (block<7) {
            fNum>>=1;
            block++;
          }
          if (fNum>2047) fNum=2047;
        }
        chan[i].freq=(block<<11)|fNum;
      }
      if (!chan[i].rawFreq) {
        if (chan[i].freq>0x3fff) chan[i].freq=0x3fff;
      }
      if (i==5 && chan[5].dacMode && chan[5].legacyDac && !softPCM) {
        // RG: batida do modo de sample antigo: não mexe na altura do FM 6, que volta a soar quando o DAC desliga
      } else if (i<6) {
        immWrite(chanOffs[i]+ADDR_FREQH,chan[i].freq>>8);
        immWrite(chanOffs[i]+ADDR_FREQ,chan[i].freq&0xff);
         hardResetElapsed+=2;
      }
      if (chan[i].dacMode) {
        double off=1.0;
        if (chan[i].dacSample>=0 && chan[i].dacSample<parent->song.sampleLen) {
          DivSample* s=parent->getSample(chan[i].dacSample);
          if (s->centerRate<1) {
            off=1.0;
          } else {
            off=(double)s->centerRate/parent->getCenterRate();
          }
        }
        if (chan[i].rawFreq) {
          chan[i].freq=chan[i].baseFreq;
          chan[i].dacRate=chan[i].freq;
        } else {
          chan[i].freq=parent->calcFreq(chan[i].baseFreq,chan[i].pitch,chan[i].fixedArp?chan[i].baseNoteOverride:chan[i].arpOff,chan[i].fixedArp,false,2,chan[i].pitch2,1,1);
          chan[i].dacRate=chan[i].freq*off;
          if (chan[i].dacSample==-2) {   // RG: onda: a mesma altura que ela tem no PSG, com qualquer largura
            if (parent->song.compatFlags.linearPitch) chan[i].freq=parent->calcFreq(chan[i].baseFreq,chan[i].pitch,chan[i].fixedArp?chan[i].baseNoteOverride:chan[i].arpOff,chan[i].fixedArp,false,2,chan[i].pitch2,1,4);
            else chan[i].freq*=4;
            chan[i].dacRate=(long long)chan[i].freq*chan[i].wv.len/32;
          }
          // RG: no modo antigo a taxa era a do sample, sem afinação nem vibrato
          if (chan[i].legacyDac && chan[i].dacSample>=0 && chan[i].dacSample<parent->song.sampleLen) chan[i].dacRate=parent->getSample(chan[i].dacSample)->centerRate;
        }
        if (chan[i].dacRate<1) chan[i].dacRate=1;
        // RG: taxa praticamente igual à da soma (ou à metade): exata, para não pular nem repetir amostra
        if (rgXgm && chan[i].dacSample!=-2) {
          for (int k=1; k<=2; k++) if (abs(chan[i].dacRate-rgPcmRate/k)*300<rgPcmRate) chan[i].dacRate=(rgPcmRate+k-1)/k;
        }
        if (dumpWrites && !isMuted[i]) addWrite(0xffff0001|(rgXgm?((i-rgPcm0)<<8):0),chan[i].dacRate);
      }
      chan[i].freqChanged=false;
    }
    if ((chan[i].keyOn || chan[i].opMaskChanged) && !chan[i].hardReset) {
      if (i<6) {
        immWrite(0x28,(chan[i].opMask<<4)|konOffs[i]);
        hardResetElapsed++;
        if (chan[i].fp.on && chan[i].keyOn) {
          chan[i].fp.state=1;
          chan[i].fp.last[0]=chan[i].fp.last[1]=127;
        }
      }
      chan[i].opMaskChanged=false;
      chan[i].keyOn=false;
    }
  }

  // RG: volume dos samples, para quem exporta (o .xgm não tem volume: ele vai aplicado no sample)
  if (dumpWrites) for (int i=rgPcm0; i<rgPcm1; i++) {
    if (!chan[i].dacMode || chan[i].dacSample<0 || isMuted[i] || rgVolOut[i]==(chan[i].outVol&127)) continue;
    rgVolOut[i]=chan[i].outVol&127;
    addWrite(0xffff0006|(rgXgm?((i-rgPcm0)<<8):0),rgVolOut[i]);
  }

  // hard reset handling
  if (mustHardReset) {
    immWrite(0xfffffffe,hardResetCycles-hardResetElapsed);
    for (int i=0; i<csmChan; i++) {
      if (i==2 && extMode) continue;
      if ((chan[i].keyOn || chan[i].opMaskChanged) && chan[i].hardReset) {
        if (i<6) {
          // restore SL/RR
          for (int j=0; j<4; j++) {
            unsigned short baseAddr=chanOffs[i]|opOffs[j];
            DivInstrumentFM::Operator& op=chan[i].state.op[j];
            immWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
          }
          immWrite(0x28,(chan[i].opMask<<4)|konOffs[i]);
          if (chan[i].fp.on) {
            chan[i].fp.state=1;
            chan[i].fp.last[0]=chan[i].fp.last[1]=127;
          }
        }
        chan[i].opMaskChanged=false;
        chan[i].keyOn=false;
      }
    }
  }
}

// RG: escrita do tocador do VGM Music Maker; o pan (B4-B6) leva o mudo do canal
void DivPlatformGenesis::rgVgeWrite(unsigned short addr, unsigned char val) {
  addr&=0x1ff;
  rgVgeReg[addr]=val;
  unsigned char r=addr&0xff;
  if (r>=0xb4 && r<=0xb6) {
    int ch=((addr>>8)?3:0)+(r-0xb4);
    if (isMuted[ch]) val&=0x3f;
  }
  immWrite(addr,val);
}

// RG: DAC do VGM Music Maker: amostra já convertida na taxa da música (sample<0 = para)
void DivPlatformGenesis::rgVgeDac(int sample, int rate) {
  if (sample<0 || sample>=parent->song.sampleLen || parent->getSample(sample)->samples<1) {
    chan[5].dacSample=-1;
    chan[5].dacPeriod=0;
    // exportação para VGM: parar o stream do DAC
    if (dumpWrites) addWrite(0xffff0002,0);
    return;
  }
  // exportação para VGM: taxa, amostra e sentido do stream do DAC (como no DIV_CMD_NOTE_ON)
  if (dumpWrites && !isMuted[5]) {
    addWrite(0xffff0001,MAX(1,rate));
    addWrite(0xffff0000,sample);
    addWrite(0xffff0003,0);
  }
  chan[5].dacMode=true;
  chan[5].dacSample=sample;
  chan[5].dacPos=0;
  chan[5].dacPeriod=0;
  chan[5].dacRate=MAX(1,rate);
  chan[5].dacDirection=false;
  chan[5].outVol=127;
  immWrite(0x2b,0x80);
}

// RG: depois de regravar os níveis (tocar do meio, tirar o mudo), repõe os que um efeito do DefleMask tinha deixado crus
void DivPlatformGenesis::rgPoeTLfx() {
  for (int i=0; i<6; i++) {
    if (isMuted[i] || (i==2 && extMode)) continue;
    for (int j=0; j<4; j++) if (rgTLfx[i][j]>=0) rWrite((chanOffs[i]|opOffs[j])+ADDR_TL,rgTLfx[i][j]);
  }
}

void DivPlatformGenesis::muteChannel(int ch, bool mute) {
  if (rgVge) {
    isMuted[ch]=mute;
    if (ch<6) {
      unsigned short a=((ch>=3)?0x100:0)|(0xb4+(ch%3));
      immWrite(a,mute?(rgVgeReg[a]&0x3f):rgVgeReg[a]);
    }
    return;
  }
  isMuted[ch]=mute;
  if (ch>=(rgXgm?rgPcm1:7)) return;
  if (ch<6) {
    if (ch==5 && !rgXgm) immWrite(0x2a,0x80);
    for (int j=0; j<4; j++) {
      unsigned short baseAddr=chanOffs[ch]|opOffs[j];
      DivInstrumentFM::Operator& op=chan[ch].state.op[j];
      if (isMuted[ch] || !op.enable) {
        rWrite(baseAddr+ADDR_TL,127);
      } else {
        if (KVS(ch,j)) {
          rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[ch].outVol&0x7f,127));
        } else {
          rWrite(baseAddr+ADDR_TL,op.tl);
        }
      }
    }
  } else {
    ch=5;
  }
  rWrite(chanOffs[ch]+ADDR_LRAF,(IS_REALLY_MUTED(ch)?0:(chan[ch].pan<<6))|(chan[ch].state.fms&7)|((chan[ch].state.ams&3)<<4));
  rgPoeTLfx();
}

void DivPlatformGenesis::commitState(int ch, DivInstrument* ins) {
  if (chan[ch].insChanged) {
    chan[ch].state=ins->fm;
    chan[ch].opMask=
      (chan[ch].state.op[0].enable?1:0)|
      (chan[ch].state.op[2].enable?2:0)|
      (chan[ch].state.op[1].enable?4:0)|
      (chan[ch].state.op[3].enable?8:0);
  }
  
  for (int i=0; i<4; i++) {
    unsigned short baseAddr=chanOffs[ch]|opOffs[i];
    DivInstrumentFM::Operator& op=chan[ch].state.op[i];
    if (isMuted[ch] || !op.enable) {
      rWrite(baseAddr+ADDR_TL,127);
    } else {
      if (KVS(ch,i)) {
        if (!chan[ch].active || chan[ch].insChanged) {
          // RG: DefleMask: a nota depois de um corte volta ao nível do instrumento (o 12xx-15xx valia só até ali)
          rgTLfx[ch][i]=-1;
          rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[ch].outVol&0x7f,127));
        }
      } else {
        if (chan[ch].insChanged) {
          rgTLfx[ch][i]=-1;
          rWrite(baseAddr+ADDR_TL,op.tl);
        }
      }
    }
    if (chan[ch].insChanged) {
      rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
      rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
    }
  }
  if (chan[ch].insChanged) {
    rWrite(chanOffs[ch]+ADDR_FB_ALG,(chan[ch].state.alg&7)|(chan[ch].state.fb<<3));
    rWrite(chanOffs[ch]+ADDR_LRAF,(IS_REALLY_MUTED(ch)?0:(chan[ch].pan<<6))|(chan[ch].state.fms&7)|((chan[ch].state.ams&3)<<4));
  }
}

int DivPlatformGenesis::dispatch(DivCommand c) {
  if (c.chan<5 && chan[c.chan].fp.on) {   // RG: amostra num canal de FM
    Channel::FmPcm& f=chan[c.chan].fp;
    switch (c.cmd) {
      case DIV_CMD_NOTE_OFF:
      case DIV_CMD_NOTE_OFF_ENV:   // a onda continua congelada, em silêncio
        f.sample=-1;
        chan[c.chan].active=false;
        chan[c.chan].keyOff=false;
        if (c.cmd==DIV_CMD_NOTE_OFF_ENV) chan[c.chan].std.release();
        return 1;
      case DIV_CMD_SAMPLE_POS:
        f.pos=c.value;
        f.setPos=true;
        return 1;
      case DIV_CMD_SAMPLE_DIR:
        f.dir=c.value;
        return 1;
      case DIV_CMD_FM_ALG: case DIV_CMD_FM_FB: case DIV_CMD_FM_FMS: case DIV_CMD_FM_AMS: case DIV_CMD_FM_MULT:
      case DIV_CMD_FM_TL: case DIV_CMD_FM_AR: case DIV_CMD_FM_RS: case DIV_CMD_FM_AM: case DIV_CMD_FM_DR:
      case DIV_CMD_FM_SL: case DIV_CMD_FM_RR: case DIV_CMD_FM_D2R: case DIV_CMD_FM_DT: case DIV_CMD_FM_SSG:
      case DIV_CMD_FM_OPMASK:
        return 1;
      default:
        break;
    }
  }
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(chan[c.chan].ins,DIV_INS_FM);
      if (c.chan==csmChan && extMode) { // CSM
        chan[c.chan].macroInit(ins);
        chan[c.chan].insChanged=false;

        if (c.value!=DIV_NOTE_NULL) {
          chan[c.chan].baseFreq=chan[c.chan].calcBaseFreq(c.value);
          chan[c.chan].portaPause=false;
          chan[c.chan].rgVibC=false;
          chan[c.chan].note=c.value;
          chan[c.chan].freqChanged=true;
        }
        chan[c.chan].keyOn=true;
        chan[c.chan].active=true;
        break;
      }
      // RG: amostra num canal de FM
      if (rgFmCan(c.chan)) {
        Channel::FmPcm& f=chan[c.chan].fp;
        if (ins->type==DIV_INS_AMIGA) {
          if (c.value!=DIV_NOTE_NULL) {
            f.sample=ins->amiga.getSample(c.value);
            chan[c.chan].sampleNote=c.value;
            c.value=ins->amiga.getFreq(c.value);
            chan[c.chan].sampleNoteDelta=c.value-chan[c.chan].sampleNote;
          } else if (chan[c.chan].sampleNote!=DIV_NOTE_NULL) {
            f.sample=ins->amiga.getSample(chan[c.chan].sampleNote);
            c.value=ins->amiga.getFreq(chan[c.chan].sampleNote);
          }
          if (f.sample>=parent->song.sampleLen) f.sample=-1;
          if (f.setPos) {
            f.setPos=false;
          } else {
            f.pos=0;
          }
          f.first=true;
          if (!f.on || f.force) rgFmFreeze(c.chan);
          if (c.value!=DIV_NOTE_NULL) {
            chan[c.chan].baseFreq=parent->calcBaseFreq(1,1,c.value,false);
            chan[c.chan].rawFreq=false;
            chan[c.chan].portaPause=false;
            chan[c.chan].rgVibC=false;
            chan[c.chan].note=c.value;
            chan[c.chan].freqChanged=true;
          }
          chan[c.chan].macroInit(ins);
          if (!chan[c.chan].std.vol.will) chan[c.chan].outVol=chan[c.chan].vol;
          chan[c.chan].active=true;
          break;
        }
        if (f.on) rgFmLeave(c.chan);
      }
      // RG: 2Fxx: a nota de FM entra por baixo da batida: o DAC, o sample, a taxa e o volume dele não mudam
      if (c.chan==5 && chan[5].underNext) {
        chan[5].underNext=false;
        if (!softPCM && chan[5].dacMode && ins->type==DIV_INS_FM && c.value!=DIV_NOTE_NULL) {
          commitState(5,ins);
          int baseF=NOTE_FNUM_BLOCK(c.value,11,chan[5].state.block);
          if (c.value&DIV_NOTE_RAW_FLAG) {
            chan[5].underFreq=baseF&0x3fff;
          } else if (parent->song.compatFlags.linearPitch) {
            chan[5].underFreq=parent->calcFreq(baseF,chan[5].pitch,0,false,false,2,0,chipClock,CHIP_FREQBASE,11,chan[5].state.block);
          } else {
            chan[5].underFreq=(baseF&0xf800)|MIN(2047,MAX(0,parent->calcFreq(baseF&0x7ff,chan[5].pitch,0,false,false,2,0,chipClock,CHIP_FREQBASE,11)));
          }
          if (chan[5].underFreq>0x3fff) chan[5].underFreq=0x3fff;
          chan[5].underKey=true;
          chan[5].fmUnder=true;
          chan[5].active=true;
          chan[5].vol=chan[5].outVol=chan[5].dacVol;
          chan[5].pitch=chan[5].dacPitch;
          chan[5].freqChanged=false;
          chan[5].insChanged=true;
          break;
        }
      }
      if (rgXgm && rgIsPcm(c.chan)) {
        if (ins->type!=DIV_INS_AMIGA) break;   // (só samples nestes canais)
        chan[c.chan].legacyDac=false;
        chan[c.chan].dacMode=1;
      } else if (c.chan>=5 && !rgXgm) {
        // RG: a tecla do FM 6 continua presa enquanto o DAC toca por cima (como no chip); um legato para um instrumento de
        // FM religa a nota (ver DIV_CMD_LEGATO)
        if (ins->type!=DIV_INS_AMIGA) {
          chan[c.chan].fmUnder=false;
        } else if (!chan[c.chan].dacMode && chan[c.chan].active) {
          chan[c.chan].fmUnder=true;
        }
        chan[c.chan].legacyDac=(ins->type==DIV_INS_AMIGA && ins->amiga.useNoteMap && ins->name.compare(0,14,"Legacy Samples")==0);
        if (ins->type==DIV_INS_AMIGA) {
          chan[c.chan].dacMode=1;
          rWrite(0x2b,1<<7);
        } else {
          chan[c.chan].dacMode=0;
          rWrite(0x2b,0<<7);
          chan[c.chan].sampleNote=DIV_NOTE_NULL;
          chan[c.chan].sampleNoteDelta=0;
        }
      }
      if (c.chan>=rgPcm0 && chan[c.chan].dacMode) {
        //if (skipRegisterWrites) break;
        if (rgMsdk && ins->amiga.useWave) {   // RG: onda no canal de PCM: a nota nova continua de onde a onda está
          Channel::PcmWave& w=chan[c.chan].wv;
          if (chan[c.chan].dacSample!=-2) {
            chan[c.chan].dacPos=0;
            chan[c.chan].dacPeriod=0;
          }
          chan[c.chan].dacSample=-2;
          rWrite(0x2b,1<<7);
          if (w.num<0) {
            w.num=0;
            w.ws.changeWave1(0);
          }
          if (c.value!=DIV_NOTE_NULL) {
            chan[c.chan].baseFreq=parent->calcBaseFreq(1,1,c.value,false);
            chan[c.chan].portaPause=false;
            chan[c.chan].rgVibC=false;
            chan[c.chan].note=c.value;
            chan[c.chan].freqChanged=true;
          }
          chan[c.chan].sampleNote=DIV_NOTE_NULL;
          chan[c.chan].sampleNoteDelta=0;
          chan[c.chan].macroInit(ins);
          w.len=CLAMP(ins->amiga.waveLen+1,2,256);
          w.ws.init(ins,w.len,255,chan[c.chan].insChanged);
          chan[c.chan].insChanged=false;
          if (!chan[c.chan].std.vol.will) chan[c.chan].outVol=chan[c.chan].vol;
          chan[c.chan].active=true;
          break;
        }
        if (chan[c.chan].dacSample==-2) chan[c.chan].dacSample=-1;
        if (c.value!=DIV_NOTE_NULL) {
          chan[c.chan].dacSample=ins->amiga.getSample(c.value);
          chan[c.chan].sampleNote=c.value;
          c.value=ins->amiga.getFreq(c.value);
          chan[c.chan].sampleNoteDelta=c.value-chan[c.chan].sampleNote;
        } else if (chan[c.chan].sampleNote!=DIV_NOTE_NULL) {
          chan[c.chan].dacSample=ins->amiga.getSample(chan[c.chan].sampleNote);
          c.value=ins->amiga.getFreq(chan[c.chan].sampleNote);
        }
        if (chan[c.chan].dacSample<0 || chan[c.chan].dacSample>=parent->song.sampleLen) {
          chan[c.chan].dacSample=-1;
          if (dumpWrites && !isMuted[c.chan]) addWrite(0xffff0002|(rgXgm?((c.chan-rgPcm0)<<8):0),0);
          break;
        } else {
          rWrite(0x2b,1<<7);
          if (dumpWrites && !isMuted[c.chan]) {
            addWrite(0xffff0000|(rgXgm?((c.chan-rgPcm0)<<8):0),chan[c.chan].dacSample);
            addWrite(0xffff0003|(rgXgm?((c.chan-rgPcm0)<<8):0),chan[c.chan].dacDirection);
          }
        }
        if (chan[c.chan].setPos) {
          chan[c.chan].setPos=false;
        } else {
          chan[c.chan].dacPos=0;
          chan[c.chan].wv.volta=false;
          chan[c.chan].wv.nota++;
        }
        chan[c.chan].dacPeriod=0;
        if (c.value!=DIV_NOTE_NULL) {
          chan[c.chan].baseFreq=parent->calcBaseFreq(1,1,c.value,false);
          chan[c.chan].portaPause=false;
          chan[c.chan].rgVibC=false;
          chan[c.chan].note=c.value;
          chan[c.chan].freqChanged=true;
        }

        chan[c.chan].macroInit(ins);
        if (!chan[c.chan].std.vol.will) {
          chan[c.chan].outVol=chan[c.chan].vol;
        }
        chan[c.chan].dacVol=chan[c.chan].outVol;
        chan[c.chan].dacPitch=chan[c.chan].pitch;
        chan[c.chan].underKey=false;

        // ???
        //chan[c.chan].keyOn=true;
        chan[c.chan].active=true;
        break;
      }
      if (c.chan>=6) break;

      chan[c.chan].macroInit(ins);
      if (!chan[c.chan].std.vol.will) {
        chan[c.chan].outVol=chan[c.chan].vol;
      }

      commitState(c.chan,ins);
      chan[c.chan].insChanged=false;

      if (c.value!=DIV_NOTE_NULL) {
        chan[c.chan].baseFreq=NOTE_FNUM_BLOCK(c.value,11,chan[c.chan].state.block);
        chan[c.chan].rawFreq=c.value&DIV_NOTE_RAW_FLAG;
        chan[c.chan].portaPause=false;
        chan[c.chan].rgVibC=false;
        chan[c.chan].note=c.value;
        chan[c.chan].freqChanged=true;
      }
      chan[c.chan].keyOn=true;
      chan[c.chan].active=true;
      break;
    }
    case DIV_CMD_NOTE_OFF:
      if (c.chan>=rgPcm0 && c.chan<csmChan) {
        chan[c.chan].fmUnder=false;
        chan[c.chan].dacSample=-1;
        if (dumpWrites && !isMuted[c.chan]) addWrite(0xffff0002|(rgXgm?((c.chan-rgPcm0)<<8):0),0);
        if (rgXgm) {
          chan[c.chan].active=false;
          break;
        }
        if (parent->song.compatFlags.brokenDACMode) {
          rWrite(0x2b,0);
          if (chan[c.chan].dacMode) break;
        }
      }
      chan[c.chan].keyOff=true;
      chan[c.chan].keyOn=false;
      chan[c.chan].active=false;
      break;
    case DIV_CMD_NOTE_OFF_ENV:
      if (chan[c.chan].dacSample==-2) {   // RG: onda: solta as macros e continua soando
        chan[c.chan].std.release();
        break;
      }
      if (c.chan>=rgPcm0) {
        chan[c.chan].fmUnder=false;
        chan[c.chan].dacSample=-1;
        if (dumpWrites && !isMuted[c.chan]) addWrite(0xffff0002|(rgXgm?((c.chan-rgPcm0)<<8):0),0);
      }
      chan[c.chan].keyOff=true;
      chan[c.chan].keyOn=false;
      chan[c.chan].active=false;
      chan[c.chan].std.release();
      break;
    case DIV_CMD_ENV_RELEASE:
      chan[c.chan].std.release();
      break;
    case DIV_CMD_VOLUME: {
      chan[c.chan].vol=c.value;
      if (!chan[c.chan].std.vol.has) {
        chan[c.chan].outVol=c.value;
      }
      if (c.chan>=6) break;
      for (int i=0; i<4; i++) {
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
        if (isMuted[c.chan] || !op.enable) {
          rWrite(baseAddr+ADDR_TL,127);
        } else {
          if (KVS(c.chan,i)) {
            rgTLfx[c.chan][i]=-1;
            rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[c.chan].outVol&0x7f,127));
          } else {
            rWrite(baseAddr+ADDR_TL,op.tl);
          }
        }
      }
      break;
    }
    case DIV_CMD_GET_VOLUME: {
      return chan[c.chan].vol;
      break;
    }
    case DIV_CMD_INSTRUMENT:
      if (chan[c.chan].ins!=c.value || c.value2==1) {
        chan[c.chan].insChanged=true;
      }
      chan[c.chan].ins=c.value;
      break;
    case DIV_CMD_PANNING: {
      if (c.chan>5) c.chan=5;
      if (c.value==0 && c.value2==0) {
        chan[c.chan].pan=3;
      } else {
        chan[c.chan].pan=(c.value2>0)|((c.value>0)<<1);
      }
      rWrite(chanOffs[c.chan]+ADDR_LRAF,(IS_REALLY_MUTED(c.chan)?0:(chan[c.chan].pan<<6))|(chan[c.chan].state.fms&7)|((chan[c.chan].state.ams&3)<<4));
      break;
    }
    case DIV_CMD_PITCH: {
      chan[c.chan].pitch=c.value;
      RG_DEFLE_VIB(chan[c.chan]);
      chan[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_NOTE_PORTA: {
      if (parent->song.compatFlags.linearPitch) {
        // TODO: use DivPitchTable.
        int destFreq=(c.value2+chan[c.chan].sampleNoteDelta)<<7;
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
      if (c.chan==csmChan) {
        int destFreq=chan[c.chan].calcBaseFreq(c.value2);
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
      if (rgSmp(c.chan)) {
        int destFreq=parent->calcBaseFreq(1,1,c.value2+chan[c.chan].sampleNoteDelta,false);
        bool return2=false;
        if (destFreq>chan[c.chan].baseFreq) {
          chan[c.chan].baseFreq+=c.value*16;
          if (chan[c.chan].baseFreq>=destFreq) {
            chan[c.chan].baseFreq=destFreq;
            return2=true;
          }
        } else {
          chan[c.chan].baseFreq-=c.value*16;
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
      PLEASE_HELP_ME(chan[c.chan],chan[c.chan].state.block);
      break;
    }
    case DIV_CMD_SAMPLE_MODE: {
      if (c.value2==7) { // RG: 2Fxx
        if (rgXgm) break;
        if (c.chan==5 && (c.value==0x10 || c.value==0x11)) { // RG: 2F10/2F11: desliga/liga o DAC na hora (17xx antigo)
          chan[5].dacMode=c.value&1;
          rWrite(0x2b,(c.value&1)<<7);
        } else if (c.chan==5) chan[5].underNext=true;
        break;
      }
      if (rgXgm) break;   // (canais fixos)
      if (c.chan<5) c.chan=5;
      chan[c.chan].dacMode=c.value;
      rWrite(0x2b,c.value<<7);
      break;
    }
    case DIV_CMD_SAMPLE_DIR: {
      if (c.chan<rgPcm0) c.chan=rgPcm0;
      chan[c.chan].dacDirection=c.value;
      if (dumpWrites && !isMuted[c.chan]) addWrite(0xffff0003|(rgXgm?((c.chan-rgPcm0)<<8):0),chan[c.chan].dacDirection);
      break;
    }
    case DIV_CMD_WAVE:   // RG: onda do canal de PCM (MegaSampleDK)
      if (!rgMsdk || !rgIsPcm(c.chan)) break;
      chan[c.chan].wv.num=c.value;
      chan[c.chan].wv.ws.changeWave1(c.value);
      break;
    case DIV_CMD_SAMPLE_POS:
      if (c.chan<rgPcm0) c.chan=rgPcm0;
      chan[c.chan].dacPos=c.value;
      chan[c.chan].setPos=true;
      chan[c.chan].wv.nota++;
      if (dumpWrites && !isMuted[c.chan]) addWrite(0xffff0005|(rgXgm?((c.chan-rgPcm0)<<8):0),chan[c.chan].dacPos);
      break;
    case DIV_CMD_LEGATO: {
      // RG: a nota de FM que ficou presa por baixo do DAC volta a soar, sem ataque novo
      if (c.chan==5 && c.chan!=csmChan && !softPCM && chan[5].dacMode && chan[5].fmUnder && chan[5].insChanged) {
        DivInstrument* ins=parent->getIns(chan[5].ins,DIV_INS_FM);
        if (ins->type==DIV_INS_FM) {
          chan[5].dacMode=0;
          chan[5].fmUnder=false;
          chan[5].dacSample=-1;
          chan[5].sampleNote=DIV_NOTE_NULL;
          chan[5].sampleNoteDelta=0;
          if (dumpWrites && !isMuted[5]) addWrite(0xffff0002,0);
          rWrite(0x2b,0);
          chan[5].macroInit(ins);
          chan[5].outVol=chan[5].vol;
        }
      }
      if (c.chan==csmChan) {
        chan[c.chan].baseFreq=chan[c.chan].calcBaseFreq(c.value);
      } else if (rgSmp(c.chan)) {
        chan[c.chan].baseFreq=parent->calcBaseFreq(1,1,c.value+chan[c.chan].sampleNoteDelta,false);
      } else {
        if (chan[c.chan].insChanged) {
          DivInstrument* ins=parent->getIns(chan[c.chan].ins,DIV_INS_FM);
          commitState(c.chan,ins);
          chan[c.chan].insChanged=false;
        }
        chan[c.chan].baseFreq=NOTE_FNUM_BLOCK(c.value,11,chan[c.chan].state.block);
        chan[c.chan].rawFreq=c.value&DIV_NOTE_RAW_FLAG;
      }
      chan[c.chan].note=c.value;
      chan[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_FM_EXTCH: {
      if (extSys) {
        if (extMode==(bool)c.value) break;
        extMode=c.value;
        immWrite(0x27,extMode?0x40:0);
      }
      break;
    }
    case DIV_CMD_FM_LFO: {
      if (c.chan>=6) break;
      lfoValue=(c.value&7)|((c.value>>4)<<3);
      rWrite(0x22,lfoValue);
      break;
    }
    case DIV_CMD_FM_ALG: {
      if (c.chan>=6) break;
      chan[c.chan].state.alg=c.value&7;
      rWrite(ADDR_FB_ALG+chanOffs[c.chan],(chan[c.chan].state.alg&7)|(chan[c.chan].state.fb<<3));
      for (int i=0; i<4; i++) {
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
        if (isMuted[c.chan] || !op.enable) {
          rWrite(baseAddr+ADDR_TL,127);
        } else {
          if (KVS(c.chan,i)) {
            rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[c.chan].outVol&0x7f,127));
          } else {
            rWrite(baseAddr+ADDR_TL,op.tl);
          }
        }
      }
      break;
    }
    case DIV_CMD_FM_FB: {
      if (c.chan>=6) break;
      chan[c.chan].state.fb=c.value&7;
      rWrite(chanOffs[c.chan]+ADDR_FB_ALG,(chan[c.chan].state.alg&7)|(chan[c.chan].state.fb<<3));
      break;
    }
    case DIV_CMD_FM_FMS: {
      if (c.chan>=6) break;
      chan[c.chan].state.fms=c.value&7;
      rWrite(chanOffs[c.chan]+ADDR_LRAF,(IS_REALLY_MUTED(c.chan)?0:(chan[c.chan].pan<<6))|(chan[c.chan].state.fms&7)|((chan[c.chan].state.ams&3)<<4));
      break;
    }
    case DIV_CMD_FM_AMS: {
      if (c.chan>=6) break;
      chan[c.chan].state.ams=c.value&3;
      rWrite(chanOffs[c.chan]+ADDR_LRAF,(IS_REALLY_MUTED(c.chan)?0:(chan[c.chan].pan<<6))|(chan[c.chan].state.fms&7)|((chan[c.chan].state.ams&3)<<4));
      break;
    }
    case DIV_CMD_FM_MULT: {
      if (c.chan>=6) break;
      unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
      DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
      op.mult=c.value2&15;
      rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      break;
    }
    case DIV_CMD_FM_TL: {
      if (c.chan>=6) break;
      unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
      DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
      // RG: no DefleMask o 12xx-15xx de uma portadora grava o nível cru, sem o volume da linha, e não muda o do instrumento
      if (parent->song.compatFlags.rgDefle() && KVS(c.chan,orderedOps[c.value])) {
        rgTLfx[c.chan][orderedOps[c.value]]=c.value2;
        rWrite(baseAddr+ADDR_TL,(isMuted[c.chan] || !op.enable)?127:c.value2);
        break;
      }
      op.tl=c.value2;
      if (isMuted[c.chan] || !op.enable) {
        rWrite(baseAddr+ADDR_TL,127);
      } else {
        if (KVS(c.chan,orderedOps[c.value])) {
          rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[c.chan].outVol&0x7f,127));
        } else {
          rWrite(baseAddr+ADDR_TL,op.tl);
        }
      }
      break;
    }
    case DIV_CMD_FM_AR: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.ar=c.value2&31;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.ar=c.value2&31;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      }
      break;
    }
    case DIV_CMD_FM_RS: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.rs=c.value2&3;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.rs=c.value2&3;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      }
      break;
    }
    case DIV_CMD_FM_AM: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.am=c.value2&1;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.am=c.value2&1;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      }
      break;
    }
    case DIV_CMD_FM_DR: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.dr=c.value2&31;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.dr=c.value2&31;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      }
      break;
    }
    case DIV_CMD_FM_SL: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.sl=c.value2&15;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.sl=c.value2&15;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      }
      break;
    }
    case DIV_CMD_FM_RR: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.rr=c.value2&15;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.rr=c.value2&15;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      }
      break;
    }
    case DIV_CMD_FM_D2R: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.d2r=c.value2&31;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.d2r=c.value2&31;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
      }
      break;
    }
    case DIV_CMD_FM_DT: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.dt=c.value&7;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.dt=c.value2&7;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      }
      break;
    }
    case DIV_CMD_FM_SSG: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.ssgEnv=8^(c.value2&15);
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.ssgEnv=8^(c.value2&15);
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
      }
      break;
    }
    case DIV_CMD_FM_OPMASK:
      if (c.chan>=psgChanOffs) break;
      switch (c.value>>4) {
        case 1:
        case 2:
        case 3:
        case 4:
          chan[c.chan].opMask&=~(1<<((c.value>>4)-1));
          if (c.value&15) {
            chan[c.chan].opMask|=(1<<((c.value>>4)-1));
          }
          break;
        default:
          chan[c.chan].opMask=c.value&15;
          break;
      }
      if (chan[c.chan].active) {
        chan[c.chan].opMaskChanged=true;
      }
      break;
    case DIV_CMD_FM_HARD_RESET:
      if (c.chan>=6) break;
      chan[c.chan].hardReset=c.value;
      break;
    case DIV_CMD_TEST_REG:
      rWrite(c.value,c.value2);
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
    case DIV_CMD_GET_VOLMAX:
      return 127;
      break;
    case DIV_CMD_PRE_PORTA:
      chan[c.chan].inPorta=c.value;
      break;
    case DIV_CMD_PRE_NOTE:
      break;
    default:
      //printf("WARNING: unimplemented command %d\n",c.cmd);
      break;
  }
  return 1;
}

#define DRSLD2R(x) \
  if (chan[i].state.op[x].dr<dr) dr=chan[i].state.op[x].dr; \
  if (chan[i].state.op[x].sl<sl) sl=chan[i].state.op[x].sl; \
  if (chan[i].state.op[x].d2r<d2r) d2r=chan[i].state.op[x].d2r;

void DivPlatformGenesis::forceIns() {
  for (int i=0; i<6; i++) {
    if (chan[i].fp.on) {   // RG: congela de novo (na hora, se está tocando; senão, na próxima nota)
      if (chan[i].active) rgFmFreeze(i); else chan[i].fp.force=true;
      continue;
    }
    for (int j=0; j<4; j++) {
      unsigned short baseAddr=chanOffs[i]|opOffs[j];
      DivInstrumentFM::Operator& op=chan[i].state.op[j];
      if (isMuted[i] || !op.enable) {
        rWrite(baseAddr+ADDR_TL,127);
      } else {
        if (KVS(i,j)) {
          rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[i].outVol&0x7f,127));
        } else {
          rWrite(baseAddr+ADDR_TL,op.tl);
        }
      }
      rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
      rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
    }
    rWrite(chanOffs[i]+ADDR_FB_ALG,(chan[i].state.alg&7)|(chan[i].state.fb<<3));
    rWrite(chanOffs[i]+ADDR_LRAF,(IS_REALLY_MUTED(i)?0:(chan[i].pan<<6))|(chan[i].state.fms&7)|((chan[i].state.ams&3)<<4));
    if (chan[i].active) {
      bool sustained=false;
      unsigned char dr=chan[i].state.op[3].dr;
      unsigned char sl=chan[i].state.op[3].sl;
      unsigned char d2r=chan[i].state.op[3].d2r;

      switch (chan[i].state.alg&7) {
        case 4:
          DRSLD2R(2);
          break;
        case 5:
        case 6:
          DRSLD2R(2);
          DRSLD2R(1);
          break;
        case 7:
          DRSLD2R(2);
          DRSLD2R(1);
          DRSLD2R(3);
          break;
      }

      if (dr<2 || (sl<15 && d2r<2)) sustained=true;
      if ((i<5 || !chan[i].dacMode) && sustained) {
        chan[i].keyOn=true;
        chan[i].freqChanged=true;
      }
    }
  }
  immWrite(0x2b,0x00);
  //rWrite(0x2a,0x00);
  if (rgXgm) {
    for (int i=rgPcm0; i<rgPcm1; i++) chan[i].dacSample=-1;
  } else if (chan[5].dacMode) {
    chan[5].dacSample=-1;
    chan[6].dacSample=-1;
  }
  immWrite(0x22,lfoValue);
  flushFirst=true;
  rgPoeTLfx();
}

void DivPlatformGenesis::toggleRegisterDump(bool enable) {
  DivDispatch::toggleRegisterDump(enable);
}

SharedChannel* DivPlatformGenesis::getChanState(int ch) {
  return &chan[ch];
}

DivMacroInt* DivPlatformGenesis::getChanMacroInt(int ch) {
  return &chan[ch].std;
}

unsigned short DivPlatformGenesis::getPan(int ch) {
  if (ch>5) ch=5;
  return ((chan[ch].pan&2)<<7)|(chan[ch].pan&1);
}

DivSamplePos DivPlatformGenesis::getSamplePos(int ch) {
  if (extSys && ch>=6) ch-=3;   // RG: (faltava descontar os operadores do canal 3)
  if (ch>=0 && ch<5 && chan[ch].fp.on) return DivSamplePos(chan[ch].fp.sample,(int)chan[ch].fp.pos,(int)chan[ch].fp.rate);
  if (rgXgm) {
    if (ch<rgPcm0 || ch>=rgPcm1 || chan[ch].dacSample<0) return DivSamplePos();
    return DivSamplePos(chan[ch].dacSample,chan[ch].dacPos,chan[ch].dacRate);
  }
  if (!chan[5].dacMode) return DivSamplePos();
  if (ch<5) return DivSamplePos();
  if (ch>5 && !softPCM) return DivSamplePos();
  return DivSamplePos(
    chan[ch].dacSample,
    chan[ch].dacPos,
    chan[ch].dacRate
  );
}

DivDispatchOscBuffer* DivPlatformGenesis::getOscBuffer(int ch) {
  return oscBuf[ch];
}

int DivPlatformGenesis::mapVelocity(int ch, float vel) {
  if (ch==csmChan) return DivPlatformOPN::mapVelocity(ch,vel);
  if (ch>5) return DivPlatformOPN::mapVelocity(5,vel);
  return DivPlatformOPN::mapVelocity(ch,vel);
}

unsigned char* DivPlatformGenesis::getRegisterPool() {
  return regPool;
}

int DivPlatformGenesis::getRegisterPoolSize() {
  return 512;
}

float DivPlatformGenesis::getPostAmp() {
  return 2.0f;
}

void DivPlatformGenesis::softReset() {
  // reset OPN
  for (int i=0; i<3; i++) { // set SL and RR to highest
    immWrite(0x80+i,0xff);
    immWrite(0x84+i,0xff);
    immWrite(0x88+i,0xff);
    immWrite(0x8c+i,0xff);
  }
  for (int i=0; i<3; i++) { // note off
    immWrite(0x28,i);
  }

  // reset OPN2
  for (int i=0; i<3; i++) { // set SL and RR to highest
    immWrite(0x180+i,0xff);
    immWrite(0x184+i,0xff);
    immWrite(0x188+i,0xff);
    immWrite(0x18c+i,0xff);
  }
  for (int i=0; i<3; i++) { // note off
    immWrite(0x28,4+i);
  }

  immWrite(0x2b,0); // disable DAC
}

void DivPlatformGenesis::reset() {
  writes.clear();
  // RG: música do modo de altura antigo (.dmf, .fur até a 0.6.8.3): a mesma constante de afinação da época
  fmFreqBase=parent->song.compatFlags.rgPartialPitch?9440540.0:9437184.0;
  memset(regPool,0,512);
  memset(rgVgeReg,0,512);
  memset(rgTLfx,-1,sizeof(rgTLfx));
  for (int i=0; i<3; i++) {
    rgVgeReg[0xb4+i]=0xc0;
    rgVgeReg[0x1b4+i]=0xc0;
  }
  if (useYMFM==2) {
    dacShifter=0;
    o_bco=0;
    o_lro=0;

    lleCycle=0;
    llePrevCycle=0;

    for (int i=0; i<6; i++) {
      lleOscData[i]=0;
    }

    memset(&fm_276,0,sizeof(fmopn2_t));

    fm_276.input.cs=1;
    fm_276.input.rd=0;
    fm_276.input.wr=0;
    fm_276.input.address=0;
    fm_276.input.data=0;

    if (chipType==2) {
      fm_276.flags=0;
    } else {
      fm_276.flags=fmopn2_flags_ym3438;
    }

    fm_276.input.ic=0;
    for (int i=0; i<288; i++) {
      FMOPN2_Clock(&fm_276,0);
      FMOPN2_Clock(&fm_276,1);
    }

    fm_276.input.ic=1;
    for (int i=0; i<288*2; i++) {
      FMOPN2_Clock(&fm_276,0);
      FMOPN2_Clock(&fm_276,1);
    }

    fm_276.input.ic=0;
    for (int i=0; i<288*2; i++) {
      FMOPN2_Clock(&fm_276,0);
      FMOPN2_Clock(&fm_276,1);
    }
  } else if (useYMFM==1 || useYMFM==3) {
    fm_ymfm->reset();
    if (useYMFM==3) {
      rgvgm_stop(&fm_vgm);
      rgvgm_start(&fm_vgm,RGVGM_YM2612,chipClock);
    }
  }
  OPN2_Reset(&fm);
  switch (chipType) {
    case 1: // YM2612
      OPN2_SetChipType(&fm,ym3438_mode_ym2612);
      break;
    case 2: // YMF276
      OPN2_SetChipType(&fm,ym3438_mode_opn);
      break;
    default: // YM3438
      OPN2_SetChipType(&fm,0);
      break;
  }
  OPN2_SetMSW(&fm,msw?1:0);
  if (dumpWrites) {
    softReset();
  }
  for (int i=0; i<16; i++) {
    chan[i]=DivPlatformGenesis::Channel(parent->song.compatFlags.linearPitch);
    if (i==csmChan) chan[i].pitchTable=&csmPitchTable;
    chan[i].std.setEngine(parent);
    chan[i].wv.ws.setEngine(parent);
    chan[i].wv.ws.init(NULL,32,255,false);
    chan[i].vol=0x7f;
    chan[i].outVol=0x7f;
  }

  for (int i=0; i<512; i++) {
    oldWrites[i]=-1;
    pendingWrites[i]=-1;
  }

  lfoValue=8;
  softPCMTimer=0;
  extMode=false;
  flushFirst=false;
  dacWrite=-1;
  canWriteDAC=true;
  interruptSim=0;
  delay=0;

  if (softPCM) {
    for (int i=rgPcm0; i<rgPcm1; i++) chan[i].dacMode=true;
  }
  for (int i=0; i<16; i++) rgVolOut[i]=-1;

  // normal sample direction
  if (dumpWrites) addWrite(0xffff0003,0);

  // LFO
  immWrite(0x22,lfoValue);
}

int DivPlatformGenesis::getOutputCount() {
  return 2;
}

bool DivPlatformGenesis::keyOffAffectsArp(int ch) {
  return (ch>5);
}

bool DivPlatformGenesis::keyOffAffectsPorta(int ch) {
  return (ch>5);
}

void DivPlatformGenesis::notifyInsChange(int ins) {
  for (int i=0; i<16; i++) {
    if (chan[i].ins==ins) {
      chan[i].insChanged=true;
    }
  }
}

void DivPlatformGenesis::notifyInsDeletion(void* ins) {
  for (int i=0; i<16; i++) {
    chan[i].std.notifyInsDeletion((DivInstrument*)ins);
  }
}

DivPlatformGenesis::RgVoz DivPlatformGenesis::rgVoz(int v) {
  RgVoz r;
  Channel& c=chan[rgPcm0+v];
  r.modo=(isMuted[rgPcm0+v] || c.dacSample==-1)?0:((c.dacSample==-2)?2:1);
  r.som=c.dacSample;
  r.taxa=c.dacRate;
  r.vol=(r.modo==2 && !c.active)?0:(c.outVol&127);
  r.tras=c.dacDirection?1:0;
  r.pos=c.dacPos;
  r.nota=c.wv.nota;
  r.len=c.wv.len;
  r.onda=c.wv.ws.output;
  return r;
}

void DivPlatformGenesis::notifyWaveChange(int wave) {
  for (int i=rgPcm0; i<rgPcm1; i++) if (chan[i].dacSample==-2 && chan[i].wv.num==wave) chan[i].wv.ws.changeWave1(wave);
}

void DivPlatformGenesis::notifyPitchTable(int sample) {
  csmPitchTable.init(parent->song.tuning,chipClock,CHIP_DIVIDER,0x400,true,parent->song.compatFlags.linearPitch);
  samplePitchTable.update<Channel>(chan,16,parent->song.tuning,1,1,0x3ffff,false,parent->song.compatFlags.linearPitch,sample);
}

unsigned int DivPlatformGenesis::getMaxFreq(int ch) {
  if (ch==csmChan) return 0x3ff;
  // DAC mode maximum
  if (ch>=rgPcm0 || (ch>=0 && ch<5 && chan[ch].fp.on)) return 0x3ffff;
  return 0x3fff;
}

void DivPlatformGenesis::poke(unsigned int addr, unsigned short val) {
  immWrite(addr,val);
}

void DivPlatformGenesis::poke(std::vector<DivRegWrite>& wlist) {
  for (DivRegWrite& i: wlist) immWrite(i.addr,i.val);
}

int DivPlatformGenesis::getPortaFloor(int ch) {
  return 60;
}

void DivPlatformGenesis::setYMFM(unsigned char use) {
  useYMFM=use;
}

void DivPlatformGenesis::setSoftPCM(bool value) {
  softPCM=value;
}

// RG: canais do driver XGM (SGDK): FM 1 a 6 e 4 canais de PCM, somados por software no DAC
void DivPlatformGenesis::setXgm(bool value) {
  rgXgm=value;
  softPCM=value;
  rgPcm0=value?6:5;
  rgPcm1=value?10:7;
  csmChan=value?10:7;
}

// RG: driver MegaSampleDK: 5 canais de FM e 5 amostras somadas no DAC (até 8, nos projetos antigos), a 17,8 ou 13,3 kHz. Por dentro é o XGM com mais canais de PCM;
// o FM 6 não existe para quem usa (o DAC fica sempre ligado), então os canais de fora a partir do 6º andam uma casa
void DivPlatformGenesis::setMsdk() {
  setXgm(true);
  rgMsdk=true;
  rgPcm1=14;
  csmChan=14;
}

#define MSDK_CH(x) (((x)>=5)?((x)+1):(x))
int DivPlatformGenesisMsdk::dispatch(DivCommand c) { c.chan=MSDK_CH(c.chan); return DivPlatformGenesis::dispatch(c); }
SharedChannel* DivPlatformGenesisMsdk::getChanState(int ch) { return DivPlatformGenesis::getChanState(MSDK_CH(ch)); }
DivMacroInt* DivPlatformGenesisMsdk::getChanMacroInt(int ch) { return DivPlatformGenesis::getChanMacroInt(MSDK_CH(ch)); }
unsigned short DivPlatformGenesisMsdk::getPan(int ch) { return DivPlatformGenesis::getPan(MSDK_CH(ch)); }
DivSamplePos DivPlatformGenesisMsdk::getSamplePos(int ch) { return DivPlatformGenesis::getSamplePos(MSDK_CH(ch)); }
DivDispatchOscBuffer* DivPlatformGenesisMsdk::getOscBuffer(int ch) { return DivPlatformGenesis::getOscBuffer(MSDK_CH(ch)); }
int DivPlatformGenesisMsdk::mapVelocity(int ch, float vel) { return DivPlatformGenesis::mapVelocity(MSDK_CH(ch),vel); }
float DivPlatformGenesisMsdk::getGain(int ch, int vol) { return DivPlatformGenesis::getGain((ch>=5)?5:ch,vol); }
void DivPlatformGenesisMsdk::muteChannel(int ch, bool mute) { DivPlatformGenesis::muteChannel(MSDK_CH(ch),mute); }
bool DivPlatformGenesisMsdk::keyOffAffectsArp(int ch) { return DivPlatformGenesis::keyOffAffectsArp(MSDK_CH(ch)); }
bool DivPlatformGenesisMsdk::keyOffAffectsPorta(int ch) { return DivPlatformGenesis::keyOffAffectsPorta(MSDK_CH(ch)); }
int DivPlatformGenesisMsdk::getPortaFloor(int ch) { return DivPlatformGenesis::getPortaFloor(MSDK_CH(ch)); }
unsigned int DivPlatformGenesisMsdk::getMaxFreq(int ch) { return DivPlatformGenesis::getMaxFreq(MSDK_CH(ch)); }

void DivPlatformGenesis::setFlags(const DivConfig& flags) {
  switch (flags.getInt("clockSel",0)) {
    case 1:
      chipClock=COLOR_PAL*12.0/7.0;
      break;
    case 2:
      chipClock=8000000.0;
      break;
    case 3:
      chipClock=COLOR_NTSC*12.0/7.0;
      break;
    case 4:
      chipClock=COLOR_NTSC*9.0/4.0;
      break;
    default:
      chipClock=COLOR_NTSC*15.0/7.0;
      break;
  }
  if (flags.has("chipType")) {
    chipType=flags.getInt("chipType",1);
  } else if (flags.has("ladderEffect")) {
    chipType=flags.getBool("ladderEffect",false)?1:0;
  } else {
    chipType=1;
  }
  noExtMacros=flags.getBool("noExtMacros",false);
  rgFmPcm=flags.getBool("rgFmPcm",false);
  if (!rgFmPcm) for (int i=0; i<5; i++) if (chan[i].fp.on) rgFmLeave(i);
  sharedExtBlock=flags.getBool("sharedExtBlock",false);
  fbAllOps=flags.getBool("fbAllOps",false);
  msw=flags.getBool("msw",false);
  interruptSimCycles=flags.getInt("interruptSimCycles",0);
  // RG: taxa da soma: XGM 14000 Hz; XGM2 a do Timer A do driver (a mesma do DualPCM, 13317 Hz)
  rgXgm2=flags.getBool("xgm2",false);
  switch (chipType) {
    case 1: // YM2612
      OPN2_SetChipType(&fm,ym3438_mode_ym2612);
      break;
    case 2: // YMF276
      OPN2_SetChipType(&fm,ym3438_mode_opn);
      break;
    default: // YM3438
      OPN2_SetChipType(&fm,0);
      break;
  }
  OPN2_SetMSW(&fm,msw?1:0);
  CHECK_CUSTOM_CLOCK;
  rgMsdkTaxa=flags.getBool("msdk27k",false)?2:(flags.getBool("msdk17k",false)?1:0);   // 2: a 26,6 kHz (Timer A de 2 em 2), ainda sem teste no console. 1:   // 5 canais em vez de 8: sobra tempo para somar a 17,8 kHz (Timer A de 3 em 3)
  rgPcmRate=(rgXgm && !rgXgm2 && !rgMsdk)?14000:(chipClock/(rgMsdk?(576-144*rgMsdkTaxa):576));
  rgMsdkGain=flags.getInt("msdkGain",70);
  rgMsdk8=flags.getBool("msdk8",false);
  for (int i=0; i<128; i++) rgMsdkVol[i]=(i==0)?0.0:(rgMsdkGain/100.0*pow(10.0,-(127-i)*0.75/20.0));
  if (useYMFM==1 || useYMFM==3) {
    if (fm_ymfm!=NULL) delete fm_ymfm;
    if (chipType==1) {
      fm_ymfm=new ymfm::ym2612(iface);
    } else {
      fm_ymfm=new ymfm::ym3438(iface);
    }
    rate=chipClock/144;
  } else if (useYMFM==2) {
    rate=chipClock/144;
  } else {
    rate=chipClock/36;
  }
  for (int i=0; i<16; i++) {
    oscBuf[i]->setRate(rate);
  }

  notifyPitchTable();
}

int DivPlatformGenesis::init(DivEngine* p, int channels, int sugRate, const DivConfig& flags) {
  parent=p;
  samplePitchTable.init(parent);
  dumpWrites=false;
  chipType=0;
  skipRegisterWrites=false;
  flushFirst=false;
  for (int i=0; i<16; i++) {
    isMuted[i]=false;
    oscBuf[i]=new DivDispatchOscBuffer;
  }
  fm_ymfm=NULL;
  setFlags(flags);

  for (int i=0; i<128; i++) {
    dacVolTable[127-i]=128*pow(10.0f,(float)(-i)*0.75f/20.0f);
  }
  dacVolTable[0]=0;
  rgFmTL[0]=127;
  for (int i=1; i<=128; i++) rgFmTL[i]=(unsigned char)round(-20.0*log10((double)i/128.0)/0.75);

  reset();
  return 10;
}

void DivPlatformGenesis::quit() {
  for (int i=0; i<16; i++) {
    delete oscBuf[i];
  }
  if (fm_ymfm!=NULL) delete fm_ymfm;
  rgvgm_stop(&fm_vgm);
  samplePitchTable.destroy<Channel>(chan,16);
}

DivPlatformGenesis::~DivPlatformGenesis() {
}
