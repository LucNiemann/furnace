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

// Registro Gamer: VGM leve.
// Quando o PCM sai já somado, cada amostra vira uma escrita no DAC (4 bytes cada, 10 MB por música).
// Aqui essas escritas viram data streams: cada trecho de som é guardado uma vez, e o que se repete só aponta para ele.
// Os valores são os mesmos, na mesma ordem, e cada um sai a menos de 2/44100 s de onde saía (a velocidade do stream é em Hz inteiros).

#include "rgVgmLight.h"
#include <string.h>
#include <math.h>
#include <zlib.h>

struct RgDacTarget {
  // como a escrita aparece no VGM, e como o data stream chama o mesmo lugar
  unsigned char cmd, reg, chip, port, streamReg;
};

// 0 a 3: DACs. Depois, os TL do YM2612 (amostra num canal de FM), 2 chips x 2 portas x 0x40-0x4f: esses só viram stream quando
// a cadência é de áudio (um volume que muda a cada tique continua escrita normal)
#define RG_DACS 4
#define RG_TARGETS (RG_DACS+64)
static const RgDacTarget rgDacs[RG_DACS]={
  {0x52,0x2a,0x02,0,0x2a},  // DAC do YM2612
  {0xa2,0x2a,0x82,0,0x2a},  // do segundo YM2612
  {0xb4,0x11,0x14,0,0x11},  // DPCM do NES pelo $4011
  {0xb4,0x91,0x94,0,0x11},
};
static RgDacTarget targetInfo(int t) {
  if (t<RG_DACS) return rgDacs[t];
  t-=RG_DACS;
  RgDacTarget r;
  int port=(t>>4)&1;
  r.cmd=((t>>5)?0xa2:0x52)+port;
  r.reg=0x40|(t&15);
  r.chip=(t>>5)?0x82:0x02;
  r.port=port;
  r.streamReg=r.reg;
  return r;
}
#define RG_MIN_TL_RATE 2000
#define RG_WINDOW 32
#define RG_MIN_MATCH 100
#define RG_MAX_LITERAL 6000
#define RG_MIN_RUN 16
#define RG_CHAIN 16
#define RG_HASH_BITS 17

struct RgSeg {
  size_t first;           // índice da primeira escrita
  unsigned int len;
  unsigned int off;       // posição no banco
  unsigned int freq;
};

struct RgTrack {
  std::vector<unsigned int> time;
  std::vector<unsigned char> val;
  size_t loopAt;
  int stream;
  std::vector<RgSeg> segs;
  RgTrack(): loopAt((size_t)-1), stream(-1) {}
};

static unsigned int rd32(const unsigned char* p) {
  return p[0]|(p[1]<<8)|(p[2]<<16)|((unsigned int)p[3]<<24);
}
static void wr32(unsigned char* p, unsigned int v) {
  p[0]=v; p[1]=v>>8; p[2]=v>>16; p[3]=v>>24;
}
static void push32(std::vector<unsigned char>& o, unsigned int v) {
  o.push_back(v); o.push_back(v>>8); o.push_back(v>>16); o.push_back(v>>24);
}

// tamanho do comando; 0 = não conheço (aí o VGM fica como está)
static size_t cmdLen(const unsigned char* d, size_t p, size_t end) {
  unsigned char c=d[p];
  if (c==0x67) {
    if (p+7>end) return 0;
    return 7+(size_t)(rd32(d+p+3)&0x7fffffff);
  }
  if (c==0x66 || c==0x62 || c==0x63 || (c>=0x70 && c<=0x7f)) return 1;
  if (c==0x61) return 3;
  if (c==0x68) return 12;
  if (c>=0x30 && c<=0x3f) return 2;
  if (c==0x4f || c==0x50) return 2;
  if (c>=0x40 && c<=0x5f) return 3;
  if (c==0x90 || c==0x91 || c==0x95) return 5;
  if (c==0x92) return 6;
  if (c==0x93) return 11;
  if (c==0x94) return 2;
  if (c>=0xa0 && c<=0xbf) return 3;
  if (c>=0xc0 && c<=0xdf) return 4;
  if (c>=0xe1) return 5;
  return 0;   // 0x80-0x8f e 0xe0 usam o ponteiro do banco 0: não mexo
}

static int waitOf(const unsigned char* d, size_t p) {
  unsigned char c=d[p];
  if (c==0x61) return d[p+1]|(d[p+2]<<8);
  if (c==0x62) return 735;
  if (c==0x63) return 882;
  if (c>=0x70 && c<=0x7f) return (c&15)+1;
  return -1;
}

static int targetOf(const unsigned char* d, size_t p) {
  for (int i=0; i<RG_DACS; i++) {
    if (d[p]==rgDacs[i].cmd && d[p+1]==rgDacs[i].reg) return i;
  }
  if ((d[p+1]&0xf0)==0x40) {
    if (d[p]==0x52 || d[p]==0x53) return RG_DACS+((d[p]&1)<<4)+(d[p+1]&15);
    if (d[p]==0xa2 || d[p]==0xa3) return RG_DACS+32+((d[p]&1)<<4)+(d[p+1]&15);
  }
  return -1;
}

// o banco de trechos, com busca do que já foi guardado
class RgBank {
  std::vector<int> head, prev;
  size_t indexed;
  static unsigned int hash(const unsigned char* p) {
    unsigned int h=0;
    for (int i=0; i<RG_WINDOW; i+=4) h=(h^rd32(p+i))*0x9e3779b1u, h^=h>>15;
    return h>>(32-RG_HASH_BITS);
  }
  public:
    std::vector<unsigned char> data;
    unsigned int add(const unsigned char* p, size_t len) {
      unsigned int ret=data.size();
      data.insert(data.end(),p,p+len);
      prev.resize(data.size(),-1);
      for (; indexed+RG_WINDOW<=data.size(); indexed++) {
        unsigned int h=hash(&data[indexed]);
        prev[indexed]=head[h];
        head[h]=indexed;
      }
      return ret;
    }
    size_t find(const unsigned char* p, size_t len, unsigned int& off) {
      if (len<RG_MIN_MATCH || data.size()<RG_MIN_MATCH) return 0;
      size_t best=0;
      int tries=RG_CHAIN;
      for (int i=head[hash(p)]; i>=0 && tries>0; i=prev[i], tries--) {
        size_t max=MIN(len,data.size()-i);
        if (max<=best || data[i+best]!=p[best]) continue;
        size_t l=0;
        while (l<max && data[i+l]==p[l]) l++;
        if (l>best) {
          best=l;
          off=i;
        }
      }
      return best;
    }
    RgBank(): head((size_t)1<<RG_HASH_BITS,-1), indexed(0) {}
};

SafeWriter* rgLightenVGM(SafeWriter* w) {
  const unsigned char* d=w->getFinalBuf();
  size_t size=w->size();
  if (size<0x100 || memcmp(d,"Vgm ",4)!=0 || rd32(d+8)<0x160) return w;
  size_t start=0x34+rd32(d+0x34);
  size_t gd3=rd32(d+0x14);
  if (gd3) gd3+=0x14;
  size_t end=gd3?gd3:size;
  size_t loop=rd32(d+0x1c);
  if (loop) loop+=0x1c;
  if (start>=end || end>size) return w;

  // 1ª passada: recolhe as escritas de DAC
  std::vector<RgTrack> track(RG_TARGETS);
  bool usedStream[256];
  memset(usedStream,0,sizeof(usedStream));
  size_t setupAt=start, base=0;
  bool inHead=true, loopFound=!loop, ended=false;
  unsigned int now=0;
  for (size_t p=start; p<end;) {
    size_t l=cmdLen(d,p,end);
    if (l==0 || p+l>end) return w;
    if (p==loop && loop) {
      loopFound=true;
      for (int i=0; i<RG_TARGETS; i++) track[i].loopAt=track[i].val.size();
    }
    if (d[p]==0x66) {
      ended=(p+1==end);
      break;
    }
    if (d[p]==0x67) {
      if (d[p+2]==0) {
        if (!inHead) return w;
        base+=l-7;
      } else if (d[p+2]==0x40 || d[p+2]==0x7f) {
        return w;
      }
      if (inHead) setupAt=p+l;
    } else {
      inHead=false;
      if (d[p]>=0x90 && d[p]<=0x95) usedStream[d[p+1]]=true;
      int wait=waitOf(d,p);
      if (wait>=0) {
        now+=wait;
      } else if (l==3) {
        int t=targetOf(d,p);
        if (t>=0) {
          track[t].time.push_back(now);
          track[t].val.push_back(d[p+2]);
        }
      }
    }
    p+=l;
  }
  if (!ended || !loopFound) return w;
  if (loop && loop<setupAt) return w;

  // 2: parte cada DAC em corridas de velocidade constante, e cada corrida em trechos do banco
  RgBank bank;
  bool any=false;
  for (int ti=0; ti<RG_TARGETS; ti++) {
    RgTrack& t=track[ti];
    size_t n=t.val.size();
    if (n<2048) continue;   // poucas escritas: não vale a pena
    unsigned int lastFreq=0;
    for (size_t i=0; i<n;) {
      if (i==t.loopAt) lastFreq=0;
      size_t lim=(t.loopAt!=(size_t)-1 && i<t.loopAt)?t.loopAt:n;
      // P = amostras de 44100 Hz entre uma escrita e outra
      double lo=0.0, hi=1e9;
      size_t j=i+1;
      for (; j<lim; j++) {
        if (t.time[j]<=t.time[j-1]) break;
        double k=(double)(j-i), dt=(double)(t.time[j]-t.time[i]);
        double nlo=MAX(lo,(dt-1.0)/k), nhi=MIN(hi,(dt+1.0)/k);
        // tem que sobrar uma velocidade em Hz inteiros
        double fLo=44100.0/nhi, fHi=(nlo>0.0)?(44100.0/nlo):1e9;
        if (floor(fLo)+1.0>=fHi) break;
        lo=nlo;
        hi=nhi;
      }
      size_t run=j-i;
      // (a cadência média; hi é 1e9 quando a corrida tem uma escrita só)
      bool slow=(ti>=RG_DACS && run>1 && (double)(t.time[j-1]-t.time[i])*RG_MIN_TL_RATE>44100.0*(double)(run-1));
      if (run<RG_MIN_RUN || slow) {
        // solta: fica como estava. (corridas curtas não compensam o comando)
        i++;
        continue;
      }
      double fLo=44100.0/hi, fHi=(lo>0.0)?(44100.0/lo):1e9;
      unsigned int freq=lastFreq;
      if (!((double)freq>fLo && (double)freq<fHi)) {
        freq=(unsigned int)(44100.0*2.0/(lo+hi)+0.5);
        if (!((double)freq>fLo && (double)freq<fHi)) freq=(unsigned int)floor(fLo)+1;
      }
      lastFreq=freq;
      const unsigned char* v=t.val.data();
      size_t lit=i;
      auto flush=[&](size_t to) {
        if (to<=lit) return;
        unsigned int off=bank.add(v+lit,to-lit);
        if (!t.segs.empty()) {
          RgSeg& s=t.segs.back();
          if (s.first>=i && s.first+s.len==lit && s.off+s.len==off) {
            s.len+=to-lit;
            lit=to;
            return;
          }
        }
        t.segs.push_back(RgSeg{lit,(unsigned int)(to-lit),off,freq});
        lit=to;
      };
      for (size_t k=i; k<j;) {
        unsigned int off=0;
        size_t m=bank.find(v+k,j-k,off);
        if (m>=RG_MIN_MATCH) {
          flush(k);
          t.segs.push_back(RgSeg{k,(unsigned int)m,off,freq});
          k+=m;
          lit=k;
        } else {
          k++;
          if (k-lit>=RG_MAX_LITERAL) flush(k);
        }
      }
      flush(j);
      i=j;
    }
    if (t.segs.empty()) continue;
    for (int i=0; i<255; i++) {
      if (!usedStream[i]) {
        t.stream=i;
        usedStream[i]=true;
        break;
      }
    }
    if (t.stream<0) return w;
    any=true;
  }
  if (!any) return w;

  // 3ª: escreve de novo
  std::vector<unsigned char> o;
  o.reserve(size/2);
  o.insert(o.end(),d,d+setupAt);
  o.push_back(0x67); o.push_back(0x66); o.push_back(0x00);
  push32(o,bank.data.size());
  o.insert(o.end(),bank.data.begin(),bank.data.end());
  for (int i=0; i<RG_TARGETS; i++) {
    if (track[i].stream<0) continue;
    const RgDacTarget g=targetInfo(i);
    const unsigned char s=track[i].stream;
    const unsigned char setup[10]={0x90,s,g.chip,g.port,g.streamReg,0x91,s,0x00,1,0};
    o.insert(o.end(),setup,setup+10);
  }
  size_t newLoop=0;
  unsigned int pending=0;
  size_t count[RG_TARGETS], seg[RG_TARGETS];
  unsigned int curFreq[RG_TARGETS];
  memset(count,0,sizeof(count));
  memset(seg,0,sizeof(seg));
  memset(curFreq,0,sizeof(curFreq));
  auto flushWait=[&]() {
    while (pending>0) {
      unsigned int n=MIN(pending,65535u);
      if (n<=16) {
        o.push_back(0x70+n-1);
      } else if (n==735) {
        o.push_back(0x62);
      } else if (n==882) {
        o.push_back(0x63);
      } else {
        o.push_back(0x61);
        o.push_back(n);
        o.push_back(n>>8);
      }
      pending-=n;
    }
  };
  for (size_t p=setupAt; p<end;) {
    size_t l=cmdLen(d,p,end);
    if (p==loop && loop) {
      flushWait();
      newLoop=o.size();
      memset(curFreq,0,sizeof(curFreq));   // na volta a velocidade pode ser outra
    }
    int wait=waitOf(d,p);
    if (wait>=0) {
      pending+=wait;
      p+=l;
      continue;
    }
    int ti=(l==3)?targetOf(d,p):-1;
    if (ti>=0 && track[ti].stream>=0) {
      RgTrack& t=track[ti];
      size_t c=count[ti]++;
      while (seg[ti]<t.segs.size() && c>=t.segs[seg[ti]].first+t.segs[seg[ti]].len) seg[ti]++;
      if (seg[ti]<t.segs.size() && c>=t.segs[seg[ti]].first) {
        const RgSeg& s=t.segs[seg[ti]];
        if (c==s.first) {
          flushWait();
          if (s.freq!=curFreq[ti]) {
            o.push_back(0x92);
            o.push_back(t.stream);
            push32(o,s.freq);
            curFreq[ti]=s.freq;
          }
          o.push_back(0x93);
          o.push_back(t.stream);
          push32(o,base+s.off);
          o.push_back(0x01);
          push32(o,s.len);
        }
        p+=l;
        continue;
      }
    }
    flushWait();
    o.insert(o.end(),d+p,d+p+l);
    p+=l;
  }
  size_t newGd3=o.size();
  o.insert(o.end(),d+end,d+size);
  if (o.size()>=size) return w;

  if (gd3) wr32(&o[0x14],newGd3-0x14);
  if (loop) wr32(&o[0x1c],newLoop-0x1c);
  wr32(&o[4],o.size()-4);

  SafeWriter* ret=new SafeWriter;
  ret->init();
  ret->write(o.data(),o.size());
  w->finish();
  delete w;
  return ret;
}

SafeWriter* rgGzip(SafeWriter* w) {
  z_stream z;
  memset(&z,0,sizeof(z));
  if (deflateInit2(&z,Z_BEST_COMPRESSION,Z_DEFLATED,15+16,9,Z_DEFAULT_STRATEGY)!=Z_OK) return w;
  std::vector<unsigned char> o(deflateBound(&z,w->size())+64);
  z.next_in=w->getFinalBuf();
  z.avail_in=w->size();
  z.next_out=o.data();
  z.avail_out=o.size();
  int r=deflate(&z,Z_FINISH);
  size_t len=z.total_out;
  deflateEnd(&z);
  if (r!=Z_STREAM_END) return w;
  SafeWriter* ret=new SafeWriter;
  ret->init();
  ret->write(o.data(),len);
  w->finish();
  delete w;
  return ret;
}
