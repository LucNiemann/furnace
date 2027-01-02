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

// .msdk: música do MegaSampleDK (Mega Drive), com os canais de PCM do DAC (5; até 8 nos projetos antigos) e as amostras do PSG separados. Formato do Registro Gamer; a descrição está em
// doc/7-systems/msdk.md. O FM e o PSG vão como escritas nos chips, por tique; cada canal de PCM vai como ordens (qual som, em que
// taxa e volume, quando para). As amostras vão originais: quem toca faz a leitura com filtro e a soma, como o Tracker.

#include "msdk.h"
#include "../engine.h"
#include "../ta-log.h"
#include "../rgVgmLight.h"
#include "../platform/genesis.h"
#include "../platform/sms.h"
#include <fmt/printf.h>
#include <map>

#define MSDK_VOICES 8

static void p16(std::vector<unsigned char>& v, unsigned int x) { v.push_back(x&255); v.push_back((x>>8)&255); }
static void p32(std::vector<unsigned char>& v, unsigned int x) { p16(v,x&0xffff); p16(v,x>>16); }
static void pf(std::vector<unsigned char>& v, float f) { unsigned int x; memcpy(&x,&f,4); p32(v,x); }
static void ps(std::vector<unsigned char>& v, const String& s) { v.insert(v.end(),s.begin(),s.end()); v.push_back(0); }

// um canal do PSG tocando amostra ou onda pelo volume
struct MSDKPsg {
  bool on, wave, restart;
  int som, pos, vol;   // vol: 0 a 15, mais a parte da amostra dividida nos três canais (parte+1)*16
  unsigned int taxa;
};

struct MSDKVoice {
  DivPlatformGenesis::RgVoz v;
  int som;
};

void DivExportMSDK::run() {
  int sysFM=-1, sysSN=-1;
  for (int i=0; i<e->song.systemLen; i++) {
    DivSystem s=e->song.system[i];
    if (sysFM<0 && (s==DIV_SYSTEM_YM2612_MSDK || s==DIV_SYSTEM_YM2612_MSDK_EXT || s==DIV_SYSTEM_YM2612_MSDK_CSM)) {
      sysFM=i;
      if (e->song.systemFlags[i].getBool("rgFmPcm",false)) logAppend("WARNING: samples on FM channels do not go in this format; they will be silent (use VGM)");
    } else if (sysSN<0 && s==DIV_SYSTEM_SMS) {
      sysSN=i;
    } else {
      logAppendf("WARNING: chip %d (%s) is not part of this format; ignored",i,e->getSystemName(s));
    }
  }
  if (sysFM<0) {
    fail(_("this format needs the \"MegaSampleDK\" Mega Drive system (5 FM + 5 PCM)"));
    return;
  }

  // sons: as amostras usadas e cada onda diferente
  std::vector<unsigned char> dados;       // tabela de sons + bytes
  std::vector<std::vector<unsigned char>> sons;
  std::map<int,int> deAmostra;
  std::map<std::vector<unsigned char>,int> deOnda;
  auto amostra=[&](int n) {
    std::map<int,int>::iterator it=deAmostra.find(n);
    if (it!=deAmostra.end()) return it->second;
    DivSample* s=e->getSample(n);
    std::vector<unsigned char> d;
    bool w=(s->depth==DIV_SAMPLE_DEPTH_16BIT && s->data16!=NULL);
    bool l=(s->isLoopable() && s->loopEnd>s->loopStart);
    d.push_back(w?2:0);
    d.push_back(l?1:0);
    p16(d,0);
    p32(d,s->samples);
    p32(d,l?s->loopStart:0);
    p32(d,l?s->loopEnd:0);
    const unsigned char* b=w?(const unsigned char*)s->data16:(const unsigned char*)s->data8;
    d.insert(d.end(),b,b+(size_t)s->samples*(w?2:1));
    sons.push_back(d);
    return deAmostra[n]=(int)sons.size()-1;
  };
  auto onda=[&](const int* o, int len) {
    std::vector<unsigned char> d;
    d.push_back(1);
    d.push_back(1);
    p16(d,0);
    p32(d,len);
    p32(d,0);
    p32(d,len);
    for (int i=0; i<len; i++) d.push_back(CLAMP(o[i],0,255));
    std::map<std::vector<unsigned char>,int>::iterator it=deOnda.find(d);
    if (it!=deOnda.end()) return it->second;
    sons.push_back(d);
    return deOnda[d]=(int)sons.size()-1;
  };

  // o estado dos 8 canais em cada tique
  std::vector<std::vector<MSDKVoice>> est;
  std::vector<std::vector<MSDKPsg>> estSN;
  bool comPsg=(sysSN>=0 && e->song.systemFlags[sysSN].getBool("rgDac",false)), usaPsg=false;
  int nPcm=e->song.systemChans[sysFM]-((e->song.system[sysFM]==DIV_SYSTEM_YM2612_MSDK)?5:((e->song.system[sysFM]==DIV_SYSTEM_YM2612_MSDK_EXT)?8:9));
  nPcm=CLAMP(nPcm,1,MSDK_VOICES);
  DivPlatformGenesis* fm=NULL;
  tickHook=[&](int t) {
    if (fm==NULL) fm=(DivPlatformGenesis*)dispatchOf(sysFM);
    std::vector<MSDKVoice> q(MSDK_VOICES);
    for (int i=0; i<MSDK_VOICES; i++) {
      q[i].v=fm->rgVoz(i);
      q[i].som=-1;
      if (q[i].v.modo==1) {
        if (q[i].v.som<0 || q[i].v.som>=e->song.sampleLen || e->getSample(q[i].v.som)->samples<1) q[i].v.modo=0; else q[i].som=amostra(q[i].v.som);
      } else if (q[i].v.modo==2) {
        q[i].som=onda(q[i].v.onda,q[i].v.len);
      }
      q[i].v.onda=NULL;
    }
    est.push_back(q);
    if (comPsg) {
      DivPlatformSMS* sms=(DivPlatformSMS*)dispatchOf(sysSN);
      std::vector<MSDKPsg> p(4);
      for (int i=0; i<4; i++) {
        DivSmsDacState st;
        sms->rgDacState(i,st);
        p[i]=MSDKPsg{st.on,st.wave,st.restart,-1,0,0,0};
        if (st.on && !st.wave && e->getSample(st.sample)->samples<1) p[i].on=false;
        if (!p[i].on) continue;
        usaPsg=true;
        if (st.wave) {
          int o[32];
          for (int j=0; j<32; j++) o[j]=st.out[j]*17;
          p[i].som=onda(o,32);
        } else {
          p[i].som=amostra(st.sample);
        }
        p[i].pos=st.wave?(st.pos&31):st.pos;
        p[i].vol=(st.vol&15)|((st.part+1)<<4);
        p[i].taxa=(unsigned int)MAX(1.0,st.rate+0.5);
      }
      estSN.push_back(p);
      sms->rgDacSkip(44100,(int)(44100.0/tickRate+0.5));
    }
  };
  std::vector<int> sys;
  sys.push_back(sysFM);
  if (sysSN>=0) sys.push_back(sysSN);
  if (!capture(sys)) {
    fail("aborted");
    return;
  }
  progress[0].amount=0.5f;
  if (sons.size()>65535) {
    fail(_("too many different sounds for one file"));
    return;
  }

  // música
  int nTicks=(int)ticks.size();
  while ((int)est.size()<nTicks) est.push_back(std::vector<MSDKVoice>(MSDK_VOICES,MSDKVoice{DivPlatformGenesis::RgVoz{0,0,0,0,0,0,0,0,NULL},-1}));
  std::vector<unsigned char> mus;
  int vazio=0;
  size_t loopAt=0;
  std::vector<MSDKVoice> ant(MSDK_VOICES,MSDKVoice{DivPlatformGenesis::RgVoz{0,0,0,0,0,0,0,0,NULL},-1});
  std::map<int,int> fmReg, fmLoop;
  int snReg[8], snLoop[8], snLatch=0;
  for (int i=0; i<8; i++) snReg[i]=snLoop[i]=-1;
  std::vector<MSDKPsg> antSN(4,MSDKPsg{false,false,false,-1,0,0,0});
  auto fecha=[&]() {
    while (vazio>0) {
      int n=MIN(vazio,256);
      mus.push_back(1);
      mus.push_back(n-1);
      vazio-=n;
    }
  };
  auto voz=[&](int i, const MSDKVoice& n, const MSDKVoice& a) {
    if (n.v.modo==0) {
      if (a.v.modo!=0) mus.push_back(0x80|i);
      return;
    }
    if (a.v.modo!=n.v.modo || a.v.nota!=n.v.nota || (n.v.modo==1 && a.som!=n.som) || a.v.tras!=n.v.tras || a.v.len!=n.v.len) {
      bool longo=(n.v.pos!=0 || n.v.tras);
      mus.push_back((longo?0x50:0x40)|i);
      p16(mus,n.som);
      p32(mus,n.v.taxa);
      mus.push_back(n.v.vol);
      if (longo) {
        p32(mus,n.v.pos);
        mus.push_back(n.v.tras);
      }
      return;
    }
    if (a.som!=n.som) {
      mus.push_back(0x90|i);
      p16(mus,n.som);
    }
    if (a.v.taxa!=n.v.taxa) {
      mus.push_back(0x60|i);
      p32(mus,n.v.taxa);
    }
    if (a.v.vol!=n.v.vol) {
      mus.push_back(0x70|i);
      mus.push_back(n.v.vol);
    }
  };
  for (int t=0; t<nTicks; t++) {
    std::vector<unsigned char> guarda;
    guarda.swap(mus);
    if (t==loopTick) {
      fmLoop=fmReg;
      for (int i=0; i<8; i++) snLoop[i]=snReg[i];
    }
    std::vector<int> grupo;   // escritas em sequência no mesmo lugar
    int tipo=0;
    auto solta=[&]() {
      if (grupo.empty()) return;
      mus.push_back((tipo<<4)|((int)grupo.size()/((tipo==1)?1:2)-1));
      for (int g: grupo) mus.push_back(g);
      grupo.clear();
    };
    auto poe=[&](int k, int a, int b=-1) {
      if (k!=tipo || (int)grupo.size()>=((k==1)?16:32)) solta();
      tipo=k;
      grupo.push_back(a);
      if (b>=0) grupo.push_back(b);
    };
    for (RGWrite& w: ticks[t]) {
      if (w.sys==sysSN) {
        if (w.addr!=0) continue;
        int v=w.val&0xff;
        if (v&0x80) {
          snLatch=(v>>4)&7;
          if ((snLatch&1) || snLatch==6) snReg[snLatch]=v&15; else snReg[snLatch]=(MAX(0,snReg[snLatch])&0x3f0)|(v&15);
        } else if (!(snLatch&1) && snLatch!=6) {
          snReg[snLatch]=(MAX(0,snReg[snLatch])&15)|((v&63)<<4);
        }
        poe(1,v);
        continue;
      }
      if (w.addr>=0x200 || w.addr==0x2a || w.addr==0x2b) continue;
      if (w.addr!=0x28) fmReg[w.addr]=w.val&0xff;
      poe((w.addr&0x100)?3:2,w.addr&0xff,w.val&0xff);
    }
    if (t==nTicks-1 && loopTick>=0) {
      // o que a volta do laço espera encontrar como estava na primeira passada (escritas iguais ficaram fora do registro)
      for (std::pair<const int,int>& i: fmLoop) {
        int a=i.first;
        if (fmReg[a]==i.second) continue;
        int k=(a&0x100)?3:2;
        if ((a&0xf0)==0xa0) {
          int hi=a|4;
          if (!(a&4) && fmLoop.count(hi)) {
            if (fmReg[hi]!=fmLoop[hi]) continue;
            poe(k,hi&0xff,fmLoop[hi]);
            poe(k,a&0xff,i.second);
          } else if ((a&4) && fmLoop.count(a&~4)) {
            poe(k,a&0xff,i.second);
            poe(k,a&0xfb,fmLoop[a&~4]);
          }
          continue;
        }
        poe(k,a&0xff,i.second);
      }
      for (int i=0; i<8; i++) if (snLoop[i]>=0 && snLoop[i]!=snReg[i]) {
        poe(1,0x80|(i<<4)|(snLoop[i]&15));
        if (!(i&1) && i!=6) poe(1,(snLoop[i]>>4)&63);
      }
    }
    solta();
    for (int i=0; i<MSDK_VOICES; i++) {
      // (na volta do laço, a nota que estiver soando segue até o canal receber outra ordem, como no Tracker)
      voz(i,est[t][i],ant[i]);
    }
    ant=est[t];
    if (t<(int)estSN.size()) {
      // canais 8 a 11: as amostras do PSG
      for (int i=0; i<4; i++) {
        const MSDKPsg& n=estSN[t][i];
        const MSDKPsg& a=antSN[i];
        int v=8+i;
        if (!n.on) {
          if (a.on) mus.push_back(0x80|v);
        } else if (!a.on || n.restart || a.wave!=n.wave || (!n.wave && a.som!=n.som)) {
          mus.push_back((n.pos?0x50:0x40)|v);
          p16(mus,n.som);
          p32(mus,n.taxa);
          mus.push_back(n.vol);
          if (n.pos) {
            p32(mus,n.pos);
            mus.push_back(0);
          }
        } else {
          if (a.som!=n.som) {
            mus.push_back(0x90|v);
            p16(mus,n.som);
          }
          if (a.taxa!=n.taxa) {
            mus.push_back(0x60|v);
            p32(mus,n.taxa);
          }
          if (a.vol!=n.vol) {
            mus.push_back(0x70|v);
            mus.push_back(n.vol);
          }
        }
      }
      antSN=estSN[t];
    }
    std::vector<unsigned char> novo;
    novo.swap(mus);
    mus.swap(guarda);
    if (t==loopTick) {
      fecha();
      loopAt=mus.size();
    }
    if (novo.empty()) {
      vazio++;
    } else {
      fecha();
      mus.insert(mus.end(),novo.begin(),novo.end());
      mus.push_back(0);
    }
  }
  fecha();
  mus.push_back(0xff);
  progress[0].amount=0.8f;

  // arquivo
  std::vector<unsigned char> out;
  const char* id="MSDK";
  out.insert(out.end(),id,id+4);
  // versão 2: DAC a 17,8 ou 26,6 kHz, menos canais de PCM ou amostras no PSG. o resto sai na 1, que os players antigos abrem
  p16(out,(usaPsg || nPcm<MSDK_VOICES || fm->rgTaxa()>0)?2:1);
  p16(out,((loopTick>=0)?1:0)|(fm->rgOito()?2:0)|((fm->rgTaxa()==1)?4:0)|((fm->rgTaxa()==2)?8:0)|((nPcm<MSDK_VOICES)?(nPcm<<8):0));
  p32(out,(unsigned int)(dispatchOf(sysFM)->chipClock+0.5));
  p32(out,(sysSN>=0)?(unsigned int)(dispatchOf(sysSN)->chipClock+0.5):0);
  p32(out,(unsigned int)(tickRate*65536.0+0.5));
  p32(out,nTicks);
  p32(out,(loopTick>=0)?loopTick:0);
  p32(out,(loopTick>=0)?loopAt:0);
  pf(out,fm->rgGanho());
  pf(out,e->song.masterVol);
  pf(out,fabs(e->song.systemVol[sysFM]));
  pf(out,(sysSN>=0)?fabs(e->song.systemVol[sysSN]):0.0f);
  size_t cab=out.size();
  for (int i=0; i<4; i++) p32(out,0);   // onde estão: textos, sons, música; quantos sons
  auto diz=[&](int i, unsigned int x) { for (int k=0; k<4; k++) out[cab+i*4+k]=(x>>(8*k))&255; };
  diz(0,out.size());
  ps(out,e->curSubSong->name.empty()?e->song.name:e->curSubSong->name);
  ps(out,e->song.author);
  ps(out,e->song.category);
  ps(out,e->song.notes);
  while (out.size()&3) out.push_back(0);
  diz(1,out.size());
  diz(3,sons.size());
  for (std::vector<unsigned char>& s: sons) {
    out.insert(out.end(),s.begin(),s.end());
    while (out.size()&3) out.push_back(0);
  }
  diz(2,out.size());
  out.insert(out.end(),mus.begin(),mus.end());

  SafeWriter* w=new SafeWriter;
  w->init();
  w->write(out.data(),out.size());
  w=rgGzip(w);
  logAppendf("%d sounds, %d ticks, %d bytes of music; %d KB (%d KB open)",(int)sons.size(),nTicks,(int)mus.size(),(int)(w->size()/1024),(int)(out.size()/1024));
  output.push_back(DivROMExportOutput("export.msdk",w));
  progress[0].amount=1.0f;
  logAppend("finished!");
  running=false;
}
