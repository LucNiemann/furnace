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


// RG: SnoozeTracker (.tfm), de Erik Thomasson Forsberg (tEFFx), licença MIT: https://github.com/tEFFx/SnoozeTracker
// O arquivo é um objeto do .NET gravado pelo BinaryFormatter (NRBF). A leitura abaixo é nossa; o que cada campo e cada
// efeito faz foi conferido no código do SnoozeTracker (SongPlayback.cs e Instruments.cs).

#include "fileOpsCommon.h"
#include <map>
#include <algorithm>

struct RGNet {
  // valor: número, texto, lista ou objeto
  struct V {
    int tipo=0;   // 0 nada, 1 número, 2 texto, 3 lista, 4 objeto, 5 referência
    double n=0;
    String s;
    std::vector<V> l;
    std::vector<int> dim;
    std::map<String,V> m;
  };
  struct Tipo {
    unsigned char k=0;
    unsigned char p=0;
  };
  struct Classe {
    std::vector<String> nomes;
    std::vector<Tipo> tipos;
  };
  SafeReader r;
  std::map<int,V> obj;
  std::map<int,Classe> classes;
  int fundo=0;
  bool fim=false;

  RGNet(const void* b, size_t len): r(b,len) {}

  String texto() {
    unsigned int n=0;
    for (int s=0; s<35; s+=7) {
      unsigned char c=r.readC();
      n|=(unsigned int)(c&127)<<s;
      if (!(c&128)) break;
    }
    if (n>r.size()-r.tell()) throw EndOfFileException(&r,r.size());
    return n?r.readString(n):String("");
  }
  int conta() {
    int n=r.readI();
    // cada item ocupa pelo menos um byte (fora os nulos, que o SnoozeTracker só usa até o tamanho da lista)
    if (n<0 || n>0x1000000) throw EndOfFileException(&r,r.size());
    return n;
  }
  V prim(int k) {
    V v;
    v.tipo=1;
    switch (k) {
      case 1: v.n=r.readC()!=0; break;
      case 2: v.n=(unsigned char)r.readC(); break;
      case 6: v.n=r.readD(); break;
      case 7: v.n=r.readS(); break;
      case 8: v.n=r.readI(); break;
      case 9: case 12: case 13: v.n=(double)r.readL(); break;
      case 10: v.n=r.readC(); break;
      case 11: v.n=r.readF(); break;
      case 14: v.n=(unsigned short)r.readS(); break;
      case 15: v.n=(unsigned int)r.readI(); break;
      case 16: v.n=(double)r.readL(); break;
      case 5: case 18: v.tipo=2; v.s=texto(); break;
      default: throw EndOfFileException(&r,r.size());
    }
    return v;
  }
  void extra(Tipo& t) {
    if (t.k==0 || t.k==7) t.p=r.readC();
    else if (t.k==3) texto();
    else if (t.k==4) { texto(); r.readI(); }
  }
  void itens(std::vector<V>& o, int n, Tipo t) {
    while ((int)o.size()<n) {
      if (t.k==0) {
        o.push_back(prim(t.p));
        continue;
      }
      int nulos=0;
      V v=rec(nulos);
      if (nulos>0) {
        while (nulos-->0 && (int)o.size()<n) o.push_back(V());
      } else {
        o.push_back(v);
      }
    }
  }
  V objeto(int id, const Classe& c) {
    V v;
    v.tipo=4;
    for (size_t i=0; i<c.nomes.size(); i++) {
      int nulos=0;
      v.m[c.nomes[i]]=(c.tipos[i].k==0)?prim(c.tipos[i].p):rec(nulos);
    }
    obj[id]=v;
    return v;
  }
  V rec(int& nulos) {
    if (++fundo>64) throw EndOfFileException(&r,r.size());
    V v;
    int k;
    while (true) {
      k=(unsigned char)r.readC();
      if (k==0) { r.readL(); r.readL(); }
      else if (k==12) { r.readI(); texto(); }
      else break;
    }
    int id;
    Tipo t;
    switch (k) {
      case 1: {
        id=r.readI();
        int c=r.readI();
        if (!classes.count(c)) throw EndOfFileException(&r,r.size());
        Classe cl=classes[c];
        classes[id]=cl;
        v=objeto(id,cl);
        break;
      }
      case 4: case 5: {
        id=r.readI();
        texto();
        int n=conta();
        if (n>1000) throw EndOfFileException(&r,r.size());
        Classe cl;
        for (int i=0; i<n; i++) cl.nomes.push_back(texto());
        cl.tipos.resize(n);
        for (int i=0; i<n; i++) cl.tipos[i].k=r.readC();
        for (int i=0; i<n; i++) extra(cl.tipos[i]);
        if (k==5) r.readI();
        classes[id]=cl;
        v=objeto(id,cl);
        break;
      }
      case 6:
        id=r.readI();
        v.tipo=2;
        v.s=texto();
        obj[id]=v;
        break;
      case 7: {
        id=r.readI();
        int at=(unsigned char)r.readC();
        int rk=r.readI();
        if (rk<1 || rk>4) throw EndOfFileException(&r,r.size());
        double tot=1;
        for (int i=0; i<rk; i++) { v.dim.push_back(conta()); tot*=v.dim.back(); }
        if (at>=3) for (int i=0; i<rk; i++) r.readI();
        t.k=r.readC();
        extra(t);
        if (tot>0x1000000) throw EndOfFileException(&r,r.size());
        v.tipo=3;
        itens(v.l,(int)tot,t);
        obj[id]=v;
        break;
      }
      case 8: v=prim((unsigned char)r.readC()); break;
      case 9: v.tipo=5; v.n=r.readI(); break;
      case 10: nulos=1; break;
      case 11: fim=true; break;
      case 13: nulos=(unsigned char)r.readC(); break;
      case 14: nulos=conta(); break;
      case 15: {
        id=r.readI();
        int n=conta();
        t.p=r.readC();
        v.tipo=3;
        itens(v.l,n,t);
        obj[id]=v;
        break;
      }
      case 16: case 17: {
        id=r.readI();
        int n=conta();
        t.k=2;
        v.tipo=3;
        itens(v.l,n,t);
        obj[id]=v;
        break;
      }
      default: throw EndOfFileException(&r,r.size());
    }
    fundo--;
    return v;
  }
  const V& ve(const V& v) {
    static const V nada;
    if (v.tipo!=5) return v;
    auto i=obj.find((int)v.n);
    return (i==obj.end())?nada:i->second;
  }
  const V& campo(const V& v, const char* nome) {
    static const V nada;
    auto i=v.m.find(nome);
    return (i==v.m.end())?nada:ve(i->second);
  }
  int num(const V& v, const char* nome, int padrao) {
    const V& c=campo(v,nome);
    if (c.tipo==1) return (int)c.n;
    if (c.tipo==4) return num(c,"value__",padrao);
    return padrao;
  }
  // List<T> (com _items e _size) ou vetor comum
  std::vector<V> lista(const V& v0) {
    const V& v=ve(v0);
    std::vector<V> o;
    if (v.tipo==3) {
      for (const V& i: v.l) o.push_back(ve(i));
    } else if (v.tipo==4) {
      const V& it=campo(v,"_items");
      int n=num(v,"_size",0);
      for (int i=0; i<n && i<(int)it.l.size(); i++) o.push_back(ve(it.l[i]));
    }
    return o;
  }
  std::vector<int> inteiros(const V& v0) {
    std::vector<int> o;
    for (const V& i: lista(v0)) o.push_back((i.tipo==1)?(int)i.n:0);
    return o;
  }
};

struct RGSnzIns {
  String nome;
  std::vector<int> vol, arp, onda, ruido;
  int volLoop=0, arpLoop=0, ruidoLoop=0, vd=0, vs=0, forma=0, taxa=0, rel=48, pmin=25, pmax=75, pvel=1;
  bool arpAbs=false, dac=false, loop=false;
};

bool rgEhSnooze(const unsigned char* f, size_t len) {
  if (len<64 || f[0]!=0 || f[1]!=1 || f[2]!=0) return false;
  size_t n=MIN(len,(size_t)512);
  const char* a="FileManagement+SongFile";
  for (size_t i=0; i+23<=n; i++) {
    if (memcmp(&f[i],a,23)==0) return true;
  }
  return false;
}

// nota do SnoozeTracker (dó da oitava 0 = 0) -> nota do Furnace que soa igual no SN76489
#define SNZ_NOTE(x) ((x)+36)
#define SNZ_HZ(x) (440.0*pow(2.0,((double)(x)-57.0)/12.0))

bool DivEngine::loadSnooze(unsigned char* file, size_t len) {
  try {
    DivSong ds;
    RGNet net(file,len);
    RGNet::V raiz;
    bool temRaiz=false;
    while (!net.fim) {
      int nulos=0;
      RGNet::V v=net.rec(nulos);
      if (!temRaiz && v.tipo==4) {
        raiz=v;
        temRaiz=true;
      }
    }

    int patLen=CLAMP(net.num(raiz,"patternLength",32),1,DIV_MAX_ROWS);
    std::vector<std::vector<int>> ordem, transp, pats;
    std::vector<int> patLinhas;
    for (const RGNet::V& i: net.lista(net.campo(raiz,"lookupTable"))) ordem.push_back(net.inteiros(i));
    for (const RGNet::V& i: net.lista(net.campo(raiz,"transposeTable"))) transp.push_back(net.inteiros(i));
    for (const RGNet::V& i: net.lista(net.campo(raiz,"songData"))) {
      const RGNet::V& d=net.campo(i,"data");
      std::vector<int> p;
      p.reserve(d.l.size());
      for (const RGNet::V& j: d.l) p.push_back((int)j.n);
      pats.push_back(p);
    }
    if (ordem.empty() || pats.empty()) throw EndOfFileException(&net.r,len);
    if (ordem.size()>DIV_MAX_PATTERNS) ordem.resize(DIV_MAX_PATTERNS);

    std::vector<RGSnzIns> insts;
    for (const RGNet::V& i: net.lista(net.campo(raiz,"instruments"))) {
      RGSnzIns n;
      if (i.tipo!=4) break;
      n.nome=net.campo(i,"insname").s;
      n.vol=net.inteiros(net.campo(i,"vol"));
      n.arp=net.inteiros(net.campo(i,"arp"));
      n.onda=net.inteiros(net.campo(i,"wt"));
      n.ruido=net.inteiros(net.campo(i,"noisemode"));
      if (n.vol.empty()) n.vol.push_back(0);
      if (n.ruido.empty()) n.ruido.push_back(1);
      n.volLoop=net.num(i,"volloop",0);
      n.arpLoop=net.num(i,"arploop",0);
      n.ruidoLoop=net.num(i,"noiseloop",0);
      n.arpAbs=net.num(i,"arpabs",0)!=0;
      n.vd=net.num(i,"vd",0);
      n.vs=net.num(i,"vs",0);
      n.dac=net.num(i,"sp",0)!=0;
      n.forma=net.num(i,"wav",0);
      n.loop=net.num(i,"wl",0)!=0;
      n.taxa=net.num(i,"wsr",0);
      n.rel=net.num(i,"srn",48);
      n.pmin=CLAMP(net.num(i,"pmi",25),0,100);
      n.pmax=CLAMP(net.num(i,"pma",75),0,100);
      n.pvel=net.num(i,"ps",1);
      insts.push_back(n);
      if (insts.size()>=200) break;
    }
    for (std::vector<int>& p: pats) if (p.size()<(size_t)patLen*5) p.resize(patLen*5,-1);

    ds.version=DIV_VERSION_TFE;
    ds.name=net.campo(raiz,"songName").s;
    ds.author=net.campo(raiz,"artistName").s;
    ds.systemName="SN76489";
    ds.notes="SnoozeTracker";
    ds.systemLen=1;
    ds.system[0]=DIV_SYSTEM_SMS;
    ds.systemFlags[0].set("clockSel",1);
    ds.compatFlags.linearPitch=1;
    ds.compatFlags.pitchSlideSpeed=1;
    ds.compatFlags.loopModality=1;

    // altura média de cada instrumento: os deslizes e o vibrato do SnoozeTracker são em Hz
    std::vector<double> somaNota(insts.size(),0.0);
    std::vector<int> quantas(insts.size(),0);
    bool usaDac=false, estereo=false;
    for (size_t o=0; o<ordem.size(); o++) {
      for (int c=0; c<4 && c<(int)ordem[o].size(); c++) {
        int q=ordem[o][c];
        if (q<0 || q>=(int)pats.size()) continue;
        for (int l=0; l<patLen; l++) {
          int* a=&pats[q][l*5];
          int n=a[0]&15;
          if (a[0]>0 && n>=1 && n<=12 && a[1]>=0 && a[1]<(int)insts.size()) {
            somaNota[a[1]]+=(a[0]>>4)*12+n-1;
            quantas[a[1]]++;
            if (insts[a[1]].dac) usaDac=true;
          }
          if (a[3]==0x08 && a[4]>=0 && (!(a[4]&15) || !(a[4]>>4))) estereo=true;
        }
      }
    }
    for (RGSnzIns& i: insts) if (i.dac) usaDac=true;
    if (estereo) ds.systemFlags[0].set("chipType",3);
    if (usaDac) ds.systemFlags[0].set("rgDac",true);

    // instrumentos
    auto macro=[](DivInstrumentMacro& m, const std::vector<int>& v, int loop) {
      m.len=MIN(v.size(),(size_t)255);
      for (int i=0; i<m.len; i++) m.val[i]=v[i];
      if (loop>0 && loop<=m.len) m.loop=m.len-loop;
      m.open=true;
    };
    std::map<int,int> ondaPulso;
    auto criaOnda=[&](int forma, int largura) -> int {
      int chave=forma*1000+largura;
      if (ondaPulso.count(chave)) return ondaPulso[chave];
      DivWavetable* w=new DivWavetable;
      w->len=32;
      w->min=0;
      w->max=15;
      for (int i=0; i<32; i++) {
        double fase=1.0-((double)i+0.5)/32.0;   // o contador do SnoozeTracker desce
        int s=0;
        switch (forma) {
          case 0: s=(i>=32-largura)?0:15; break;
          case 1: s=(int)ceil(fase*15.0); break;
          case 2: s=(int)ceil(fabs(fase*30.0-15.0)); break;
          case 4: s=(int)((1.0+sin(2.0*M_PI*fase))*7.5); break;
        }
        w->data[i]=15-CLAMP(s,0,15);
      }
      ds.wave.push_back(w);
      return ondaPulso[chave]=(int)ds.wave.size()-1;
    };
    // nas amostras e ondas, o SnoozeTracker anda as tabelas antes de tocar o primeiro tique: a primeira posição não soa
    for (RGSnzIns& i: insts) {
      if (!i.dac) continue;
      auto anda=[](std::vector<int>& v, int loop) {
        if (v.size()<2) return;
        int p=v[0];
        v.erase(v.begin());
        if (loop>(int)v.size()) v.push_back(p);
      };
      anda(i.vol,i.volLoop);
      if (!i.arpAbs) anda(i.arp,i.arpLoop);
      // e a amostra começa um ciclo da nota adiante, que dá sempre o mesmo número de pontos dela
      if (i.forma==3 && i.taxa>0) {
        size_t k=(size_t)(i.taxa/SNZ_HZ(i.rel));
        if (k<i.onda.size()) {
          if (i.loop) std::rotate(i.onda.begin(),i.onda.begin()+k,i.onda.end());
          else i.onda.erase(i.onda.begin(),i.onda.begin()+k);
        }
      }
    }
    auto criaIns=[&](size_t n, int ruidoMod) -> int {
      const RGSnzIns& s=insts[n];
      DivInstrument* ins=new DivInstrument;
      ins->name=s.nome.empty()?fmt::sprintf("Instrument %d",(int)n):s.nome;
      ins->type=s.dac?DIV_INS_AMIGA:DIV_INS_STD;
      macro(ins->std.volMacro,s.vol,s.volLoop);
      bool arpUsa=false;
      for (int i: s.arp) if (i) arpUsa=true;
      if (arpUsa || (s.arpAbs && !s.arp.empty()) || ruidoMod>=0) {
        std::vector<int> a=s.arp;
        if (a.empty()) a.push_back(0);
        for (size_t i=0; i<a.size(); i++) {
          bool abs=s.arpAbs && (i+1<a.size() || s.arpLoop>0);
          if (ruidoMod>=0) {
            // ruído de frequência fixa: o SnoozeTracker usa a nota módulo 3
            int v=abs?(a[i]-1):(ruidoMod+a[i]);
            v=((v%3)+3)%3;
            a[i]=(48+2-v)^0x40000000;
          } else if (abs) {
            a[i]=(SNZ_NOTE(24+a[i]-1)-60)^0x40000000;
          }
        }
        macro(ins->std.arpMacro,a,s.arpLoop);
      }
      if (s.dac) {
        if (s.forma==3) {
          DivSample* sm=new DivSample;
          sm->name=ins->name;
          sm->depth=DIV_SAMPLE_DEPTH_8BIT;
          sm->centerRate=MAX(100,(int)round((double)(s.taxa?s.taxa:44100)*SNZ_HZ(72)/SNZ_HZ(s.rel)));
          if (sm->init(MAX((size_t)1,s.onda.size()))) {
            for (size_t i=0; i<s.onda.size(); i++) sm->data8[i]=(signed char)((15-CLAMP(s.onda[i],0,15))*17-128);
          }
          if (s.loop && s.onda.size()>1) {
            sm->loop=true;
            sm->loopStart=0;
            sm->loopEnd=s.onda.size();
          }
          ins->amiga.initSample=ds.sample.size();
          ds.sample.push_back(sm);
        } else {
          ins->amiga.useWave=true;
          std::vector<int> w;
          int volta=0;
          if (s.forma==0) {
            // largura do pulso indo e voltando, um passo por tique
            int p=s.pmin, dir=1, vel=abs(s.pvel);
            if (vel==0 || s.pmax<=s.pmin) {
              w.push_back(criaOnda(0,(int)round(p*0.32)));
            } else {
              int passo=1;
              int ciclo=2*((s.pmax-s.pmin+vel-1)/vel)+2;
              while (ciclo/passo>250) passo++;
              for (int i=0; i<ciclo; i++) {
                if (i%passo==0) w.push_back(criaOnda(0,(int)round(p*0.32)));
                p+=dir*vel;
                if (p>s.pmax) { p=s.pmax; dir=-1; }
                else if (p<s.pmin) { p=s.pmin; dir=1; }
              }
              ins->std.waveMacro.speed=passo;
              volta=w.size();
            }
          } else {
            w.push_back(criaOnda(s.forma,0));
          }
          macro(ins->std.waveMacro,w,volta);
        }
      } else {
        macro(ins->std.dutyMacro,s.ruido,s.ruidoLoop);
        for (int i=0; i<ins->std.dutyMacro.len; i++) ins->std.dutyMacro.val[i]&=3;
      }
      if (s.vd>0 && s.vs>0) {
        // vibrato do instrumento: seno(tique*0,1*velocidade)*Hz
        double hz=SNZ_HZ(quantas[n]?somaNota[n]/quantas[n]:48.0);
        double ciclo=62.83185/s.vs;
        int k=1;
        while (ciclo*(k+1)<=250 && fabs(ciclo*k-round(ciclo*k))>0.05) k++;
        int tam=CLAMP((int)round(ciclo*k),2,250);
        std::vector<int> v;
        for (int i=0; i<tam; i++) v.push_back((int)round(1536.0*log2(MAX(0.1,1.0+sin(2.0*M_PI*k*i/tam)*s.vd/hz))));
        macro(ins->std.pitchMacro,v,tam);
      }
      ds.ins.push_back(ins);
      return (int)ds.ins.size()-1;
    };
    for (size_t i=0; i<insts.size(); i++) criaIns(i,-1);
    std::map<int,int> variantes;

    // padrões, na ordem em que tocam (transposição e efeitos em andamento mudam o padrão)
    DivSubSong* sub=ds.subsong[0];
    sub->hz=50;
    sub->speeds.val[0]=6;
    sub->speeds.len=1;
    sub->patLen=patLen;
    sub->ordersLen=ordem.size();
    int volta=0;
    bool achou=false;
    for (std::vector<int>& p: pats) {
      for (int l=0; l<patLen && !achou; l++) {
        if (p[l*5+3]==0x0b) {
          volta=CLAMP(p[l*5+4],0,(int)ordem.size()-1);
          achou=true;
        }
      }
      if (achou) break;
    }

    for (int c=0; c<4; c++) {
      std::map<std::vector<int>,std::pair<int,std::vector<int>>> feitos;
      int proximo=0;
      // estado: deslize, vibrato e arpejo em andamento; última nota; modo do ruído
      std::vector<int> est={0,0,0,-1,-1};
      int fxCols=1;
      for (size_t o=0; o<ordem.size(); o++) {
        int q=(c<(int)ordem[o].size())?ordem[o][c]:-1;
        int tr=(o<transp.size() && c<(int)transp[o].size())?transp[o][c]:0;
        if (q>=(int)pats.size()) q=-1;
        bool ultimo=(o+1==ordem.size() && c==0);
        std::vector<int> chave={q,tr,ultimo?1:0};
        chave.insert(chave.end(),est.begin(),est.end());
        auto ja=feitos.find(chave);
        if (ja!=feitos.end()) {
          sub->orders.ord[c][o]=ja->second.first;
          est=ja->second.second;
          continue;
        }
        int num=MIN(proximo,DIV_MAX_PATTERNS-1);
        proximo++;
        sub->orders.ord[c][o]=num;
        DivPattern* pat=sub->pat[c].getPattern(num,true);
        for (int l=0; l<patLen; l++) {
          int fx=0;
          auto efeito=[&](int e, int v) {
            if (fx>=DIV_MAX_EFFECTS) return;
            pat->newData[l][DIV_PAT_FX(fx)]=e;
            pat->newData[l][DIV_PAT_FXVAL(fx)]=v&255;
            fx++;
            if (fx>fxCols) fxCols=fx;
          };
          bool pulo=false;
          if (q>=0) {
            int* a=&pats[q][l*5];
            int n=a[0]&15;
            int antes=est[3];
            if (a[2]>=0) pat->newData[l][DIV_PAT_VOL]=MIN(a[2],15);
            if (a[0]>0 && n>12) {
              pat->newData[l][DIV_PAT_NOTE]=DIV_NOTE_OFF;
            } else if (a[0]>0 && n>0 && a[1]>=0 && a[1]<(int)insts.size()) {
              const RGSnzIns& s=insts[a[1]];
              int nota=(a[0]>>4)*12+n-1+tr;
              int insNum=a[1];
              bool fixo=(c==3 && !s.dac && !(s.ruido[0]&2));
              if (fixo) {
                int v=((nota%3)+3)%3;
                bool arpUsa=false;
                for (int i: s.arp) if (i) arpUsa=true;
                if (arpUsa || (s.arpAbs && !s.arp.empty())) {
                  int k=a[1]*3+v;
                  if (!variantes.count(k)) variantes[k]=criaIns(a[1],v);
                  insNum=variantes[k];
                }
                pat->newData[l][DIV_PAT_NOTE]=108+2-v;
              } else {
                pat->newData[l][DIV_PAT_NOTE]=CLAMP(SNZ_NOTE(nota),0,179);
              }
              pat->newData[l][DIV_PAT_INS]=insNum;
              if (a[2]<0) pat->newData[l][DIV_PAT_VOL]=15;
              est[3]=nota;
              // a nota nova começa sem os efeitos da anterior
              if (est[0]) efeito(0x01,0);
              if (est[1]) efeito(0x04,0);
              if (est[2]) efeito(0x00,0);
              est[0]=est[1]=est[2]=0;
            }
            int v=a[4];
            if (v>=0 && a[3]>=0) {
              double hz=SNZ_HZ((est[3]<0)?48:est[3]);
              auto passo=[&](int h) {
                return CLAMP((int)round(1536.0*log2(1.0+(double)h/hz)),1,255);
              };
              switch (a[3]) {
                case 0x00: efeito(0x00,v); est[2]=v; break;
                case 0x01: efeito(0x01,v?passo(v):0); est[0]=v; break;
                case 0x02: efeito(0x02,v?passo(v):0); est[0]=v; break;
                case 0x03:
                  // na mesma linha de uma nota: desliza da nota anterior até ela
                  if (v>0 && antes>=0 && a[0]>0) {
                    double h0=SNZ_HZ(antes);
                    int tiques=MAX(1,(int)(fabs(h0-hz)/v));
                    int dist=abs(antes-est[3])*128;
                    efeito(0x03,CLAMP((int)round((double)dist/tiques),1,255));
                    est[0]=v;
                  }
                  break;
                case 0x04: {
                  int prof=v>>4, vel=v&15;
                  std::swap(prof,vel);
                  // vd = nibble baixo, vs = alto
                  int y=CLAMP((int)round(16.0*12.0*log2(1.0+(double)prof/hz)),(prof>0)?1:0,15);
                  if (vel==0) y=0;
                  efeito(0x04,(vel<<4)|y);
                  est[1]=y;
                  break;
                }
                case 0x08: efeito(0x08,((v>>4)?0x10:0)|((v&15)?1:0)); break;
                case 0x0d:
                  if (o+1<ordem.size()) efeito(0x0d,(v<patLen)?v:0);
                  break;
                case 0x0f: if (v>0) efeito(0x0f,v); break;
                case 0x10: efeito(0xed,v); break;
                case 0x20: efeito(0x20,((v&15)?0x10:0)|((v>>4)&1)); break;
                default: break;
              }
              if (a[3]==0x0d) pulo=true;
            }
          }
          (void)pulo;
          if (ultimo && l==patLen-1) efeito(0x0b,volta);
        }
        feitos[chave]=std::pair<int,std::vector<int>>(num,est);
      }
      sub->pat[c].effectCols=fxCols;
    }

    ds.insLen=ds.ins.size();
    ds.sampleLen=ds.sample.size();
    ds.waveLen=ds.wave.size();
    ds.initDefaultSystemChans();
    ds.recalcChans();

    if (active) quitDispatch();
    BUSY_BEGIN_SOFT;
    saveLock.lock();
    song.unload();
    song=ds;
    hasLoadedSomething=true;
    changeSong(0);
    saveLock.unlock();
    BUSY_END;
    if (active) {
      initDispatch();
      BUSY_BEGIN;
      renderSamples();
      reset();
      BUSY_END;
    }
    delete[] file;
    return true;
  } catch (EndOfFileException& e) {
    lastError=_("incomplete file!");
  }
  delete[] file;
  return false;
}
