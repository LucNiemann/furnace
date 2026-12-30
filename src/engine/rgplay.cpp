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

// Registro Gamer: headless playback used by the Chiptune Player build (rgplayer.cpp).

#include "engine.h"

bool DivEngine::rgPlayStart(int rate) {
  stop();
  repeatPattern=false;
  setOrder(0);
  remainingLoops=-1;
  got.rate=rate;
  quitDispatch();
  initDispatch(true);
  renderSamplesP();
  playSub(false);
  freelance=false;
  return playing;
}

bool DivEngine::rgHasOriginal() {
  return song.systemFlags[0].getString("rgVgeData","")!="" || song.systemFlags[0].getString("rgBTData","")!="";
}

void DivEngine::rgSetOriginalPlayer(bool on) {
  bool vge=song.systemFlags[0].getString("rgVgeData","")!="";
  bool bt=song.systemFlags[0].getString("rgBTData","")!="";
  if (!vge && !bt) return;
  bool wasPlaying=isPlaying();
  if (wasPlaying) stop();
  BUSY_BEGIN;
  if (vge) song.compatFlags.rgVGMMM=on;
  if (bt) {
    song.compatFlags.rgBT=on;
    song.compatFlags.rgBTNative=!on;
  }
  // as escritas do tocador original e as do Furnace usam o chip de jeitos diferentes: recomeça o chip
  quitDispatch();
  initDispatch();
  renderSamples();
  reset();
  BUSY_END;
  calcSongTimestamps();
}

bool DivEngine::rgPlayRender(float* l, float* r, unsigned int n) {
  float* out[2]={l,r};
  for (unsigned int i=0; i<n; i++) {
    l[i]=0;
    r[i]=0;
  }
  if (!playing) return false;
  nextBuf(NULL,out,0,2,n,true);
  return playing;
}

// a onda de cada canal vem do osciloscópio do chip (65536 amostras por segundo, -1 = repete a anterior). a escala dele muda de
// chip para chip: o volume certo sai da comparação entre a soma dos canais e o que o chip tocou de verdade.
bool DivEngine::rgPlayScope(RGScope& s, float* l, float* r, float* out, unsigned int n) {
  int chans=song.chans;
  if (!s.ready || (int)s.pos.size()!=chans || (int)s.eChip.size()!=song.systemLen) {
    s.pos.assign(chans,0);
    s.last.assign(chans,0.0f);
    s.eChip.assign(song.systemLen,0.0);
    s.eOsc.assign(song.systemLen,0.0);
    s.eCross.assign(song.systemLen,0.0);
    for (int i=0; i<chans; i++) {
      if (song.dispatchChanOfChan[i]<0) continue;
      DivDispatchOscBuffer* buf=getOscBuffer(i);
      if (buf!=NULL) s.pos[i]=buf->needle>>16;
    }
    s.ready=true;
  }
  memset(out,0,sizeof(float)*(size_t)chans*n);
  if (n<1 || n>8192) return false;
  if (!rgPlayRender(l,r,n)) return false;

  std::vector<float> sum(n);
  for (int sys=0; sys<song.systemLen; sys++) {
    std::fill(sum.begin(),sum.end(),0.0f);
    bool any=false;
    bool ym=false;   // YM2612: no osciloscópio do chip, as amostras saem com metade da escala do FM
    switch (song.system[sys]) {
      case DIV_SYSTEM_YM2612: case DIV_SYSTEM_YM2612_EXT: case DIV_SYSTEM_YM2612_CSM:
      case DIV_SYSTEM_YM2612_DUALPCM: case DIV_SYSTEM_YM2612_DUALPCM_EXT:
      case DIV_SYSTEM_YM2612_XGM: case DIV_SYSTEM_YM2612_XGM_EXT: case DIV_SYSTEM_YM2612_MSDK: case DIV_SYSTEM_YM2612_MSDK_EXT: case DIV_SYSTEM_YM2612_MSDK_CSM:
        ym=true;
        break;
      default:
        break;
    }
    for (int i=0; i<chans; i++) {
      if (song.dispatchOfChan[i]!=sys || song.dispatchChanOfChan[i]<0) continue;
      DivDispatchOscBuffer* buf=getOscBuffer(i);
      if (buf==NULL) continue;
      float* o=out+(size_t)i*n;
      unsigned short start=s.pos[i];
      unsigned short count=(unsigned short)((buf->needle>>16)-start);
      float v=s.last[i];
      float w=(ym && disCont[sys].dispatch->getSamplePos(song.dispatchChanOfChan[i]).sample>=0)?2.0f:1.0f;
      unsigned int k=0;
      for (unsigned int j=0; j<n; j++) {
        unsigned int upTo=(unsigned int)(((unsigned long long)(j+1)*count)/n);
        for (; k<upTo; k++) {
          short x=buf->data[(unsigned short)(start+k)];
          if (x!=-1) v=(float)x/32768.0f;
        }
        o[j]=v*w;
        sum[j]+=v*w;
      }
      s.last[i]=v;
      s.pos[i]=start+count;
      any=true;
    }
    if (!any) continue;

    // energia sem o nível contínuo, dos dois lados
    double m=0.0, q=0.0;
    for (unsigned int j=0; j<n; j++) {
      m+=sum[j];
      q+=(double)sum[j]*sum[j];
    }
    double eo=q-m*m/n, ec=0.0, ex=0.0, mo=m/n;
    int outs=0;
    for (int p=0; p<disCont[sys].dispatch->getOutputCount() && p<DIV_MAX_OUTPUTS; p++) {
      short* b=disCont[sys].bbOut[p];
      if (b==NULL) continue;
      m=q=0.0;
      for (unsigned int j=0; j<n; j++) {
        double x=(double)b[j]/32768.0;
        m+=x;
        q+=x*x;
      }
      ec+=q-m*m/n;
      // (o som do chip sai umas 8 amostras depois do osciloscópio)
      for (unsigned int j=8; j<n; j++) ex+=((double)b[j]/32768.0-m/n)*(sum[j-8]-mo);
      outs++;
      if (outs==2) break;
    }
    if (outs>0 && eo>1e-7*n) {
      s.eChip[sys]=s.eChip[sys]*0.999+ec/outs;
      s.eOsc[sys]=s.eOsc[sys]*0.999+eo;
      s.eCross[sys]=s.eCross[sys]*0.999+ex/outs;
    }
    float g=(s.eOsc[sys]>0.0)?(float)sqrt(s.eChip[sys]/s.eOsc[sys]):1.0f;
    g=CLAMP(g,0.02f,20.0f)*fabs(song.systemVol[sys])*disCont[sys].dispatch->getPostAmp()*song.masterVol;
    if (s.eCross[sys]<-0.3*sqrt(s.eChip[sys]*s.eOsc[sys])) g=-g;   // chip que sai de cabeça para baixo
    for (int i=0; i<chans; i++) {
      if (song.dispatchOfChan[i]!=sys) continue;
      float* o=out+(size_t)i*n;
      for (unsigned int j=0; j<n; j++) o[j]*=g;
    }
  }
  return true;
}

double DivEngine::rgPlaySeek(double sec) {
  if (!rgPlayStart(got.rate)) return 0;
  if (sec<=0) return 0;
  // RG: VGM Music Maker: o tocador do VGMMM começa direto na linha (como o "tocar daqui" do programa)
  if (rgVgeOn || rgBTOn) {
    calcSongTimestamps();
    DivSongTimestamps& ts=curSubSong->ts;
    int bo=0, br=0;
    double bt=-1;
    for (int o=0; o<curSubSong->ordersLen; o++) {
      for (int r=0; r<DIV_MAX_ROWS; r++) {
        TimeMicros t=ts.getTimes(o,r);
        if (t.seconds<0) continue;
        double d=t.toDouble();
        if (d<=sec && d>bt) {
          bt=d;
          bo=o;
          br=r;
        }
      }
    }
    curOrder=bo;
    playSub(false,br);
    return totalTime.toDouble();
  }
  // like playSub(): run the ticks with the chips' register writes muted, then make them write everything again
  skipping=true;
  for (int i=0; i<song.systemLen; i++) disCont[i].dispatch->setSkipRegisterWrites(true);
  while (playing && totalTime.toDouble()<sec) {
    if (nextTick(false)) break;
  }
  skipping=false;
  cmdStream.clear();
  for (int i=0; i<song.systemLen; i++) {
    disCont[i].dispatch->setSkipRegisterWrites(false);
    disCont[i].dispatch->forceIns();
  }
  return totalTime.toDouble();
}

void DivEngine::rgPlayTimes(double& total, double& loopStart, bool& loops) {
  calcSongTimestamps();
  DivSongTimestamps& ts=curSubSong->ts;
  total=ts.totalTime.toDouble();
  loops=ts.isLoopable;
  loopStart=loops?ts.loopStartTime.toDouble():total;
}
