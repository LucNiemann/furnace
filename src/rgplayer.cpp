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

// Registro Gamer: Furnace's engine as a module player for the blog's Chiptune Player.
// plays everything Furnace opens: .fur, .dmf, .ftm, .0cc, .dnm, .eft, .tfm, .tfe, .fc, .mod, .s3m, .xm, .it...
// built with -DRG_PLAYER=ON (no interface, no audio backend: the page asks for audio with rgf_render).

#include "engine/engine.h"
#include "ta-log.h"
#include <fmt/printf.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <vector>
#include <algorithm>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define RGF_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#elif defined(RGF_SHARED) && defined(_WIN32)
#define RGF_EXPORT extern "C" __declspec(dllexport)
#elif defined(RGF_SHARED)
#define RGF_EXPORT extern "C" __attribute__((visibility("default")))
#else
#define RGF_EXPORT extern "C"
#endif

// main.cpp is not part of this build
void reportError(String what) {
  logE("%s",what);
}

static DivEngine* e=NULL;
static int sampleRate=44100;
static String strBuf;

// RG: volume por canal no player. os chips não têm um volume por canal que sirva para isso, então o canal com volume
// diferente de 1 fica mudo no motor principal e toca numa cópia do motor, no mesmo ponto da música, multiplicada pelo
// volume. canais com o mesmo volume dividem a mesma cópia (no máximo 6: passou disso, os mais parecidos se juntam).
// sem volume mexido não existe cópia nenhuma.
struct RGCopy {
  DivEngine* e;
  float gain;
  std::vector<bool> chans;
  // nível parado do chip no começo (o AY, por exemplo): sai aos poucos, para a cópia não entrar com um estalo
  bool fresh;
  float dcL, dcR;
};
static std::vector<RGCopy> copies;
static std::vector<float> chanGain;
static std::vector<bool> chanMute;
static bool gainDirty=false;
static std::vector<unsigned char> songData;
static String songName;
static int songSub=0;
static double framesDone=0;
static int idleFrames=0;
static std::vector<float> tmpL, tmpR;

static DivEngine::RGScope scope;

static DivEngine* newEngine() {
  DivEngine* n=new DivEngine;
  n->setAudio(DIV_AUDIO_DUMMY);
  n->setView(DIV_STATUS_NOTHING);
  n->preInit(true);
  if (!n->init()) {
    delete n;
    return NULL;
  }
#ifdef RGF_SHARED
  finishLogFile();
#endif
  return n;
}

static void dropCopies() {
  for (RGCopy& i: copies) {
    i.e->quit(false);
    delete i.e;
  }
  copies.clear();
  gainDirty=false;
  idleFrames=0;
}

// depois de carregar ou trocar de música: volumes e mudos do começo
static void resetGains() {
  dropCopies();
  int n=(e==NULL)?0:e->getTotalChannelCount();
  chanGain.assign(n,1.0f);
  chanMute.assign(n,false);
  scope.ready=false;
  framesDone=0;
}

static void muteMain() {
  // (só o que mudou: calar ou soltar um canal reescreve registradores do chip)
  for (int i=0; i<(int)chanGain.size(); i++) {
    bool m=chanMute[i] || chanGain[i]!=1.0f;
    if (m!=e->isChannelMuted(i)) e->muteChannel(i,m);
  }
}

// leva a cópia até o ponto: pula para 1 s antes e toca sem som, para as notas já chegarem soando
static void placeCopy(DivEngine* c) {
  double at=framesDone/sampleRate;
  double pre=MIN(at,1.0);
  double got=c->rgPlaySeek(at-pre);
  int left=(int)((at-got)*sampleRate+0.5);
  tmpL.resize(1024);
  tmpR.resize(1024);
  while (left>0) {
    int k=MIN(left,1024);
    c->rgPlayRender(tmpL.data(),tmpR.data(),k);
    left-=k;
  }
}

static void updateGains() {
  if (!gainDirty) return;
  gainDirty=false;
  std::vector<float> g;
  for (size_t i=0; i<chanGain.size(); i++) if (!chanMute[i] && chanGain[i]!=1.0f && chanGain[i]>0.0f) g.push_back(chanGain[i]);
  std::sort(g.begin(),g.end());
  g.erase(std::unique(g.begin(),g.end()),g.end());
  while (g.size()>6) {
    size_t m=0;
    for (size_t i=1; i+1<g.size(); i++) if (g[i+1]/g[i]<g[m+1]/g[m]) m=i;
    g[m]=(g[m]+g[m+1])/2.0f;
    g.erase(g.begin()+m+1);
  }
  while (copies.size()<g.size()) {
    RGCopy c;
    c.e=newEngine();
    if (c.e==NULL) break;
    unsigned char* buf=new unsigned char[songData.size()];
    memcpy(buf,songData.data(),songData.size());
    if (!c.e->load(buf,songData.size(),songName.c_str())) {
      delete c.e;
      break;
    }
    if (songSub>0) c.e->changeSongP(songSub);
    c.e->rgPlayStart(sampleRate);
    placeCopy(c.e);
    c.fresh=true;
    copies.push_back(c);
  }
  size_t used=MIN(copies.size(),g.size());
  for (size_t i=0; i<copies.size(); i++) {
    copies[i].gain=(i<used)?g[i]:0.0f;
    copies[i].chans.assign(chanGain.size(),false);
  }
  for (size_t i=0; i<chanGain.size() && used>0; i++) {
    if (chanMute[i] || chanGain[i]==1.0f || chanGain[i]<=0.0f) continue;
    size_t m=0;
    for (size_t j=1; j<used; j++) if (fabs(copies[j].gain-chanGain[i])<fabs(copies[m].gain-chanGain[i])) m=j;
    copies[m].chans[i]=true;
  }
  for (RGCopy& c: copies) for (size_t i=0; i<c.chans.size(); i++) c.e->muteChannel(i,!c.chans[i]);
  muteMain();
}

static void mixCopies(float* l, float* r, int n) {
  if (copies.empty()) return;
  bool use=false;
  if ((int)tmpL.size()<n) {
    tmpL.resize(n);
    tmpR.resize(n);
  }
  for (RGCopy& c: copies) {
    c.e->rgPlayRender(tmpL.data(),tmpR.data(),n);
    if (c.fresh && n>0) {
      // (os filtros do chip levam umas amostras para chegar no nível parado)
      int k=MIN(n-1,64);
      c.dcL=tmpL[k];
      c.dcR=tmpR[k];
      for (int i=0; i<k; i++) tmpL[i]=tmpR[i]=0.0f;
      for (int i=k; i<n; i++) {
        tmpL[i]-=c.dcL;
        tmpR[i]-=c.dcR;
        c.dcL*=0.9995f;
        c.dcR*=0.9995f;
      }
      c.fresh=false;
    } else if (fabs(c.dcL)+fabs(c.dcR)>0.00001f) {
      for (int i=0; i<n; i++) {
        tmpL[i]-=c.dcL;
        tmpR[i]-=c.dcR;
        c.dcL*=0.9995f;
        c.dcR*=0.9995f;
      }
    }
    if (c.gain<=0.0f) continue;
    use=true;
    for (int i=0; i<n; i++) {
      l[i]+=tmpL[i]*c.gain;
      r[i]+=tmpR[i]*c.gain;
    }
  }
  // volumes de volta ao normal há 3 s: as cópias saem
  if (use) {
    idleFrames=0;
  } else {
    idleFrames+=n;
    if (idleFrames>sampleRate*3) dropCopies();
  }
}

RGF_EXPORT int rgf_init(int rate) {
  if (e!=NULL) return 1;
  sampleRate=rate;
  logLevel=LOGLEVEL_WARN;
#ifndef __EMSCRIPTEN__
  if (getenv("RGF_LOG")) {
    initLog(stderr);
    logLevel=atoi(getenv("RGF_LOG"));
  }
#endif
  e=new DivEngine;
  e->setAudio(DIV_AUDIO_DUMMY);
  e->setView(DIV_STATUS_NOTHING);
  e->preInit(true);
  if (!e->init()) return 0;
#ifdef RGF_SHARED
  // programa Chiptune Player: sem arquivo de log (a thread dele travava o fechamento do programa)
  finishLogFile();
#endif
  // RG: teste de núcleos de emulação (RGF_CONF=chave=valor,chave=valor), só no binário nativo
#ifndef __EMSCRIPTEN__
  if (getenv("RGF_CONF")) {
    String c=getenv("RGF_CONF");
    size_t p=0;
    while (p<c.size()) {
      size_t q=c.find(',',p); if (q==String::npos) q=c.size();
      String kv=c.substr(p,q-p); size_t eq=kv.find('=');
      if (eq!=String::npos) e->setConf(kv.substr(0,eq),atoi(kv.substr(eq+1).c_str()));
      p=q+1;
    }
  }
#endif
  return 1;
}

// data is copied; nameHint helps with formats that have no magic (.tfe, .mod)
RGF_EXPORT int rgf_load(const unsigned char* data, int len, const char* nameHint) {
  if (e==NULL || len<=0) return 0;
  dropCopies();
  unsigned char* buf=new unsigned char[len];
  memcpy(buf,data,len);
  songData.assign(data,data+len);
  songName=nameHint?nameHint:"";
  songSub=0;
  if (!e->load(buf,len,nameHint)) {
    chanGain.clear();
    chanMute.clear();
    return 0;
  }
  resetGains();
  return e->rgPlayStart(sampleRate)?1:0;
}

RGF_EXPORT const char* rgf_error() {
  strBuf=(e==NULL)?String("not initialized"):e->getLastError();
  return strBuf.c_str();
}

RGF_EXPORT int rgf_subsongs() {
  return (e==NULL)?0:(int)e->song.subsong.size();
}

RGF_EXPORT int rgf_subsong(int i) {
  if (e==NULL || i<0 || i>=(int)e->song.subsong.size()) return 0;
  e->changeSongP(i);
  songSub=i;
  resetGains();
  return e->rgPlayStart(sampleRate)?1:0;
}

// nome da subfaixa i (sem trocar a música que está tocando)
RGF_EXPORT const char* rgf_subsong_name(int i) {
  if (e==NULL || i<0 || i>=(int)e->song.subsong.size()) return "";
  strBuf=e->song.subsong[i]->name;
  return strBuf.c_str();
}

RGF_EXPORT int rgf_restart() {
  if (e==NULL) return 0;
  resetGains();
  return e->rgPlayStart(sampleRate)?1:0;
}

// jumps to ms without rendering; returns where it landed (ms)
RGF_EXPORT double rgf_seek(double ms) {
  if (e==NULL) return 0;
  double got=e->rgPlaySeek(ms/1000.0);
  scope.ready=false;
  framesDone=got*sampleRate;
  for (RGCopy& c: copies) {
    c.e->rgPlaySeek(ms/1000.0);
    c.fresh=true;
  }
  for (float i: chanGain) if (i!=1.0f) gainDirty=true;
  // o salto reinicia os chips e religa os canais: o que estava mudo continua mudo
  for (int c=0; c<(int)chanMute.size() && c<e->getTotalChannelCount(); c++) {
    if (chanMute[c] || chanGain[c]!=1.0f) e->muteChannel(c,true);
  }
  return got*1000.0;
}

// renders n frames into l and r; returns 0 when the song has stopped
RGF_EXPORT int rgf_render(float* l, float* r, int n) {
  if (e==NULL) return 0;
  updateGains();
  bool ok=e->rgPlayRender(l,r,n);
  framesDone+=n;
  mixCopies(l,r,n);
  return ok?1:0;
}

// osciloscópio de cada canal: toca n quadros (até 8192) e guarda a onda de cada canal em rgf_scope_out (n por canal, um canal
// depois do outro). devolve quantos canais são. é para uma instância só disso, separada da que faz o som.
static std::vector<float> scopeOut;

RGF_EXPORT int rgf_scope_render(int n) {
  if (e==NULL || n<1 || n>8192) return 0;
  int chans=e->getTotalChannelCount();
  scopeOut.resize((size_t)chans*n);
  if ((int)tmpL.size()<n) {
    tmpL.resize(n);
    tmpR.resize(n);
  }
  e->rgPlayScope(scope,tmpL.data(),tmpR.data(),scopeOut.data(),n);
  framesDone+=n;
  return chans;
}

RGF_EXPORT float* rgf_scope_out() {
  return scopeOut.data();
}

// vai para o ponto exato (ms), com as notas já soando
RGF_EXPORT void rgf_scope_seek(double ms) {
  if (e==NULL) return;
  double got=rgf_seek((ms>1000.0)?(ms-1000.0):0.0);
  int left=(int)((ms-got)*sampleRate/1000.0+0.5);
  tmpL.resize(1024);
  tmpR.resize(1024);
  while (left>0) {
    int k=MIN(left,1024);
    e->rgPlayRender(tmpL.data(),tmpR.data(),k);
    left-=k;
  }
  scope.ready=false;
  framesDone=ms*sampleRate/1000.0;
}

// times in milliseconds: [total, loop start, loops (0/1)]
RGF_EXPORT void rgf_times(double* out) {
  double total=0, loopStart=0;
  bool loops=false;
  if (e!=NULL) e->rgPlayTimes(total,loopStart,loops);
  out[0]=total*1000.0;
  out[1]=loopStart*1000.0;
  out[2]=loops?1:0;
}

RGF_EXPORT const char* rgf_info(int what) {
  if (e==NULL) return "";
  switch (what) {
    case 0: strBuf=e->song.name; break;
    case 1: strBuf=e->song.author; break;
    case 2: strBuf=e->song.category; break; // game
    case 3: strBuf=e->song.systemName; break;
    case 4: strBuf=e->curSubSong->name; break;
    case 5: strBuf=fmt::sprintf("%.2f",e->song.tuning); break;
    case 6: // chips da musica, um por um (o player descobre a plataforma por eles): "Yamaha YM2612 (OPN2)|TI SN76489"
      strBuf="";
      for (int i=0; i<e->song.systemLen; i++) { if (i>0) strBuf+="|"; strBuf+=e->getSystemName(e->song.system[i]); }
      break;
    default: strBuf=""; break;
  }
  return strBuf.c_str();
}

RGF_EXPORT int rgf_channels() {
  return (e==NULL)?0:e->getTotalChannelCount();
}

RGF_EXPORT const char* rgf_channel_name(int c) {
  if (e==NULL) return "";
  strBuf=e->getChannelName(c);
  return strBuf.c_str();
}

RGF_EXPORT void rgf_mute(int c, int mute) {
  if (e==NULL || c<0 || c>=e->getTotalChannelCount()) return;
  if (c<(int)chanMute.size()) {
    if (chanMute[c]!=(mute!=0)) {
      chanMute[c]=(mute!=0);
      if (chanGain[c]!=1.0f) gainDirty=true;
    }
    e->muteChannel(c,mute!=0 || chanGain[c]!=1.0f);
    return;
  }
  e->muteChannel(c,mute!=0);
}

// volume do canal c (1 = normal, 0 = nada, 2 = o dobro)
RGF_EXPORT void rgf_gain(int c, float g) {
  if (e==NULL || c<0 || c>=(int)chanGain.size() || chanGain[c]==g) return;
  chanGain[c]=g;
  gainDirty=true;
}

// RG: converte a música carregada (subfaixa atual) em VGM, para o Chiptune Studio abrir módulos.
// Devolve o tamanho; o ponteiro sai por rgf_vgm_data(). Depois disso o tocador precisa de rgf_restart().
static unsigned char* vgmBuf=NULL;
static int vgmLen=0;
static int vgmKind=0; // 0 = VGM, 1 = NSF, 2 = XM

// SN76489 tocando só amostras/wavetables pelo volume (SnoozeTracker): no VGM as notas se perdem no meio de milhões de
// escritas de volume. A música vai para os 4 canais do Amiga e sai em XM, com as notas e as amostras.
static bool rgDacXM() {
  if (e->song.systemLen!=1 || e->song.system[0]!=DIV_SYSTEM_SMS || !e->song.systemFlags[0].getBool("rgDac",false)) return false;
  std::vector<bool> usado(e->song.insLen+1,false);
  DivSubSong* sub=e->curSubSong;
  for (int c=0; c<4; c++) {
    for (int o=0; o<sub->ordersLen; o++) {
      DivPattern* p=sub->pat[c].getPattern(sub->orders.ord[c][o],false);
      for (int l=0; l<sub->patLen; l++) {
        int i=p->newData[l][DIV_PAT_INS];
        if (i>=0 && i<e->song.insLen) usado[i]=true;
      }
    }
  }
  bool algum=false;
  for (int i=0; i<e->song.insLen; i++) {
    if (!usado[i]) continue;
    if (e->song.ins[i]->type!=DIV_INS_AMIGA && !e->song.ins[i]->amiga.useSample) return false;
    algum=true;
  }
  if (!algum) return false;

  int subN=e->getCurrentSubSong();
  SafeWriter* copia=e->saveFur();
  if (copia==NULL) return false;
  auto linear=[](int v) {
    return (v<=0)?0:MIN(64,(int)round(64.0*pow(10.0,(double)(v-15)/10.0)));
  };
  bool ok=false;
  if (e->changeSystem(0,DIV_SYSTEM_AMIGA)) {
    for (DivInstrument* i: e->song.ins) {
      i->type=DIV_INS_AMIGA;
      for (int j=0; j<i->std.volMacro.len; j++) i->std.volMacro.val[j]=linear(i->std.volMacro.val[j]);
    }
    for (int c=0; c<4; c++) {
      for (int k=0; k<DIV_MAX_PATTERNS; k++) {
        DivPattern* p=e->curSubSong->pat[c].data[k];
        if (p==NULL) continue;
        for (int l=0; l<DIV_MAX_ROWS; l++) {
          if (p->newData[l][DIV_PAT_VOL]>=0) p->newData[l][DIV_PAT_VOL]=linear(p->newData[l][DIV_PAT_VOL]);
        }
      }
    }
    DivROMExport* x=e->buildROM(DIV_ROM_XM);
    if (x!=NULL) {
      if (x->go(e)) {
        x->wait();
        if (!x->hasFailed() && !x->getResult().empty()) {
          SafeWriter* nw=x->getResult()[0].data;
          vgmLen=(int)nw->size();
          vgmBuf=new unsigned char[vgmLen];
          memcpy(vgmBuf,nw->getFinalBuf(),vgmLen);
          vgmKind=2;
          ok=true;
        }
      }
      delete x;
    }
  }
  // devolve a música como estava
  unsigned char* volta=new unsigned char[copia->size()];
  size_t voltaLen=copia->size();
  memcpy(volta,copia->getFinalBuf(),voltaLen);
  copia->finish();
  delete copia;
  e->load(volta,voltaLen,"x.fur");
  if (subN>0) e->changeSongP(subN);
  return ok;
}

RGF_EXPORT int rgf_vgm() {
  if (e==NULL) return 0;
  if (vgmBuf) { delete[] vgmBuf; vgmBuf=NULL; vgmLen=0; }
  vgmKind=0;
  // VRC6, N163 e MMC5 não existem no formato VGM: a música vira NSF (o Studio já abre NSF com as expansões)
  bool nesExp=false;
  for (int i=0; i<e->song.systemLen; i++) {
    DivSystem s=e->song.system[i];
    if (s==DIV_SYSTEM_VRC6 || s==DIV_SYSTEM_N163 || s==DIV_SYSTEM_MMC5) nesExp=true;
  }
  if (nesExp) {
    DivROMExport* x=e->buildROM(DIV_ROM_NSF);
    if (x!=NULL) {
      if (x->go(e)) {
        x->wait();
        if (!x->hasFailed() && !x->getResult().empty()) {
          SafeWriter* nw=x->getResult()[0].data;
          vgmLen=(int)nw->size();
          vgmBuf=new unsigned char[vgmLen];
          memcpy(vgmBuf,nw->getFinalBuf(),vgmLen);
          vgmKind=1;
        }
      }
      delete x;
      if (vgmKind==1) return vgmLen;
    }
  }
  if (rgDacXM()) return vgmLen;
  SafeWriter* w=e->saveVGM(NULL,true,0x171,false,false);
  if (w==NULL) return 0;
  vgmLen=(int)w->size();
  vgmBuf=new unsigned char[vgmLen];
  memcpy(vgmBuf,w->getFinalBuf(),vgmLen);
  w->finish();
  delete w;
  return vgmLen;
}
RGF_EXPORT int rgf_vgm_kind() {
  return vgmKind;
}
RGF_EXPORT unsigned char* rgf_vgm_data() {
  return vgmBuf;
}
// avisos da última conversão (chips que o VGM não comporta etc.)
RGF_EXPORT const char* rgf_warnings() {
  strBuf=(e==NULL)?String(""):e->getWarnings();
  return strBuf.c_str();
}

#if !defined(__EMSCRIPTEN__) && !defined(RGF_SHARED)
// native test: rgplayer file.ftm out.raw seconds
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
int main(int argc, char** argv) {
  if (argc<4) return 1;
  FILE* f=fopen(argv[1],"rb");
  if (!f) return 1;
  fseek(f,0,SEEK_END);
  long n=ftell(f);
  fseek(f,0,SEEK_SET);
  unsigned char* d=new unsigned char[n];
  if (fread(d,1,n,f)!=(size_t)n) return 1;
  fclose(f);
  rgf_init(44100);
  if (!rgf_load(d,n,argv[1])) {
    fprintf(stderr,"load failed: %s\n",rgf_error());
    return 2;
  }
  double t[3];
  // teste: tocar com o tocador original (VGM Music Maker / BambooTracker)
  if (getenv("RGF_ORIG")) {
    if (e->song.systemFlags[0].getString("rgVgeData","")!="") e->song.compatFlags.rgVGMMM=true;
    if (e->song.systemFlags[0].getString("rgBTData","")!="") { e->song.compatFlags.rgBT=true; e->song.compatFlags.rgBTNative=false; }
    e->rgPlayStart(e->getAudioDescGot().rate);
  }
  if (getenv("RGF_VGM")) {
    int n=rgf_vgm();
    FILE* vf=fopen(getenv("RGF_VGM"),"wb");
    if (vf) { fwrite(rgf_vgm_data(),1,n,vf); fclose(vf); }
    fprintf(stderr,"vgm %d bytes (tipo %d); avisos: %s\n",n,rgf_vgm_kind(),rgf_warnings());
    fflush(stderr);
    _exit(0);
  }
  rgf_times(t);
  fprintf(stderr,"tuning %s\n",rgf_info(5));
  fprintf(stderr,"%s / %s / %s: %.1fs, loop %.1fs (%d), %d channels, %d subsongs\n",rgf_info(0),rgf_info(1),rgf_info(3),t[0]/1000,t[1]/1000,(int)t[2],rgf_channels(),rgf_subsongs());
  // RG_SOLO=n: toca só o canal n (para comparar canal a canal)
  if (getenv("RGF_SOLO")) {
    int solo=atoi(getenv("RGF_SOLO"));
    for (int i=0; i<rgf_channels(); i++) rgf_mute(i,i!=solo);
  }
  // RGF_SYSSOLO=n: toca só os canais do sistema (chip) n da música
  if (getenv("RGF_SYSSOLO")) {
    int solo=atoi(getenv("RGF_SYSSOLO"));
    int sub=getenv("RGF_SYSCH")?atoi(getenv("RGF_SYSCH")):-1;
    for (int i=0; i<rgf_channels(); i++) rgf_mute(i,e->song.dispatchOfChan[i]!=solo || (sub>=0 && e->song.dispatchChanOfChan[i]!=sub));
  }
  if (argc>4) fprintf(stderr,"seek -> %.3f s\n",rgf_seek(atof(argv[4])*1000.0)/1000.0);
  FILE* o=fopen(argv[2],"wb");
  int total=atoi(argv[3])*44100;
  // RGF_REGLOG=arquivo: registra as escritas de registrador de todos os chips ("tempo sistema endereço valor")
  FILE* rl=NULL;
  if (getenv("RGF_REGLOG")) {
    rl=fopen(getenv("RGF_REGLOG"),"w");
    for (int i=0; i<e->song.systemLen; i++) if (e->getDispatch(i)) e->getDispatch(i)->toggleRegisterDump(true);
  }
  if (rl) {
    float l2[128], r2[128];
    int ck=getenv("RGF_CHUNK")?CLAMP(atoi(getenv("RGF_CHUNK")),1,128):128;
    for (int done=0; done<total; done+=ck) {
      rgf_render(l2,r2,ck);
      for (int i=0; i<e->song.systemLen; i++) {
        if (!e->getDispatch(i)) continue;
        std::vector<DivRegWrite>& w=e->getDispatch(i)->getRegisterWrites();
        int mask=0xff;
        for (DivRegWrite& j: w) {
          if ((j.addr&0xffff0000)==0xfffe0000) { mask=j.addr&0xff; continue; }
          if (j.addr<0xffff0000) {
            if (mask!=0xff) fprintf(rl,"%.6f %d %x %d %d\n",done/44100.0,i,j.addr,j.val,mask);
            else fprintf(rl,"%.6f %d %x %d\n",done/44100.0,i,j.addr,j.val);
          }
          mask=0xff;
        }
        w.clear();
      }
    }
    fclose(rl);
    fclose(o);
    _exit(0);
  }
  float l[1024], r[1024];
  short s[2048];
  for (int done=0; done<total; done+=1024) {
    rgf_render(l,r,1024);
    for (int i=0; i<1024; i++) {
      float a=l[i], b=r[i];
      if (a>1) a=1;
      if (a<-1) a=-1;
      if (b>1) b=1;
      if (b<-1) b=-1;
      s[i*2]=(short)(a*32767);
      s[i*2+1]=(short)(b*32767);
    }
    fwrite(s,4,1024,o);
  }
  fclose(o);
  fflush(stderr);
  _exit(0);
}
#endif
