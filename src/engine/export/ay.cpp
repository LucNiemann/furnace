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

// Registro Gamer: AY export (ZXAYEMUL, ZX Spectrum 128 / AY-3-8910).
// the player (aydrv.asm, Z80) is loaded at $4100 and the register log right after it, up to $FFFF
// (repeated runs become nested references). the AY player calls the interrupt routine at 50Hz; a 32-bit
// each interrupt is split into timed steps, so any tick rate works (to about 1/16 of a frame).
// the log format is described in aydrv.asm.

#include "ay.h"
#include "ayconv.h"
#include "../engine.h"
#include "../ta-log.h"
#include <fmt/printf.h>
#include <math.h>

#include "aydrv.inc"
#include "bpdrv.inc"

typedef std::vector<unsigned char> Tok;

// the frame is split in STEPS equal parts (DLY turns of a 26-cycle wait loop each, about 80% of the frame in all);
// each step adds RATE to a 24-bit accumulator and plays a tick when it passes 2^24
static void rgZ80Steps(double tickRate, double frameHz, double cpuHz, int& steps, unsigned int& rate, int& dly, unsigned int& acc0) {
  steps=(int)ceil(tickRate/frameHz)+1;
  if (steps<16) steps=16;
  if (steps>250) steps=250;
  double r=tickRate/(frameHz*steps)*16777216.0;
  if (r>16777215.0) r=16777215.0;
  rate=(unsigned int)(r+0.5);
  double stepT=cpuHz/frameHz*0.8/steps-110.0;
  dly=(int)(stepT/26.0);
  if (dly<1) dly=1;
  acc0=(16777216-rate)&0xffffff;
}

#define ZX_AY_CLOCK 1773400.0

double rgAYClock(DivEngine* e, DivDispatch* d, int sys);

static void putW(std::vector<Tok>& out, int frames) {
  while (frames>0) {
    int k=frames-1;
    if (k>255) k=255;
    Tok t;
    if (k<=13) {
      t.push_back(0xf0+k);
    } else {
      t.push_back(0xfe);
      t.push_back(k);
    }
    out.push_back(t);
    frames-=k+1;
  }
}

// ZXAYEMUL file around a memory block (load address = init address; play 0 = never returns)
static std::vector<unsigned char> rgAYFile(DivEngine* e, const std::vector<unsigned char>& blk, int initAt, int playAt, int stackAt, double secs, bool looping) {
  int len50=(int)MIN(65535.0,secs*50.0+0.5);
  std::vector<unsigned char> f;
  auto be16=[&](int v) { f.push_back((v>>8)&0xff); f.push_back(v&0xff); };
  const char* tag="ZXAYEMUL";
  f.insert(f.end(),tag,tag+8);
  f.push_back(3); // file version
  f.push_back(0); // player version
  be16(0); // no special player
  size_t pAuthor=f.size(); be16(0);
  size_t pMisc=f.size(); be16(0);
  f.push_back(0); // songs-1
  f.push_back(0); // first song
  size_t pSongs=f.size(); be16(0);
  size_t songs=f.size();
  size_t pName=f.size(); be16(0);
  size_t pData=f.size(); be16(0);
  size_t data=f.size();
  f.push_back(0); f.push_back(1); f.push_back(2); f.push_back(3);
  be16(len50);
  be16(looping?500:0);
  f.push_back(0); f.push_back(0);
  size_t pPoints=f.size(); be16(0);
  size_t pAddr=f.size(); be16(0);
  size_t points=f.size();
  be16(stackAt);
  be16(initAt);
  be16(playAt);
  size_t addrs=f.size();
  be16(initAt);
  be16(blk.size());
  size_t pBlk=f.size(); be16(0);
  be16(0);
  auto putStrZ=[&](const String& str) -> size_t {
    size_t p=f.size();
    for (char c: str) f.push_back(c);
    f.push_back(0);
    return p;
  };
  size_t sAuthor=putStrZ(e->song.author);
  size_t sMisc=putStrZ("Registro Gamer Tracker (Furnace)");
  size_t sName=putStrZ(e->song.name.empty()?String("song"):e->song.name);
  size_t blkAt=f.size();
  f.insert(f.end(),blk.begin(),blk.end());
  auto rel=[&](size_t ptr, size_t target) {
    int d=(int)target-(int)ptr;
    f[ptr]=(d>>8)&0xff;
    f[ptr+1]=d&0xff;
  };
  rel(pAuthor,sAuthor);
  rel(pMisc,sMisc);
  rel(pSongs,songs);
  rel(pName,sName);
  rel(pData,data);
  rel(pPoints,points);
  rel(pAddr,addrs);
  rel(pBlk,blkAt);
  return f;
}

// RG: ZX Spectrum beeper (the Furnace 6-voice engine) -> AY file with a beeper player that never returns
void DivExportAY::runBeeper(int sysB) {
  std::vector<int> sys;
  sys.push_back(sysB);
  if (!capture(sys)) {
    fail("aborted");
    return;
  }
  progress[0].amount=0.6f;
  logAppend("packing the beeper log...");
  DivDispatch* d=dispatchOf(sysB);
  double chipClk=(d!=NULL && d->chipClock>0)?(double)d->chipClock:3546895.0;
  const double z80=3546900.0, iterT=800.0;
  // the Furnace engine moves one voice every 4 chip cycles (each voice every 24); the player, every 800 Z80 cycles
  double fScale=chipClk*iterT/(24.0*z80);
  double slotT=iterT/6.0;
  bool clipped=false;
  // the commands of each tick (without the tick command, which carries the number of turns)
  std::vector<std::vector<Tok>> perTick(ticks.size());
  int lastF[6], lastD[6];
  for (int i=0; i<6; i++) { lastF[i]=-1; lastD[i]=-1; }
  for (size_t t=0; t<ticks.size(); t++) {
    if ((int)t==loopTick) {
      for (int i=0; i<6; i++) { lastF[i]=-1; lastD[i]=-1; }
    }
    for (RGWrite& w: ticks[t]) {
      Tok c;
      if (w.addr<6) {
        int f=(int)floor((double)w.val*fScale+0.5);
        if (f>65535) { f=65535; clipped=true; }
        if (f==lastF[w.addr]) continue;
        lastF[w.addr]=f;
        c.push_back(w.addr); c.push_back(f&0xff); c.push_back(f>>8);
      } else if (w.addr>=0x10 && w.addr<0x16) {
        int dd=0;
        if (w.val>0) {
          dd=(int)floor((double)w.val*4.0*z80/chipClk/slotT+0.5);
          if (dd<1) dd=1;
          if (dd>40) dd=40;
        }
        if (dd==lastD[w.addr-0x10]) continue;
        lastD[w.addr-0x10]=dd;
        c.push_back(w.addr); c.push_back(dd);
      } else {
        continue;
      }
      perTick[t].push_back(c);
    }
  }
  if (clipped) logAppend("WARNING: some notes are too high for the beeper player");

  // the time the player spends reading the log between the turns comes out of the tick. it depends on how the
  // compressed log is read (a byte inside a repeated run costs more), so the log is read here as bpdrv.asm reads
  // it, counting its cycles; the turns of each tick are fixed and the log is packed again until it holds still
  unsigned int logAt=BPDRIVER_DRVEND;
  std::vector<double> cost(ticks.size(),0.0);
  std::vector<int> turns(ticks.size(),1);
  std::vector<unsigned char> s;
  int loopOut=-1;
  double itPerTick=z80/(tickRate*iterT);
  for (int pass=0; pass<6; pass++) {
    std::vector<Tok> tok;
    int loopTok=-1;
    double acc=0.0;
    bool changed=false;
    for (size_t t=0; t<ticks.size(); t++) {
      if ((int)t==loopTick) loopTok=tok.size();
      tok.insert(tok.end(),perTick[t].begin(),perTick[t].end());
      acc+=itPerTick-cost[t]/iterT;
      int n=(int)floor(acc);
      if (n<1) n=1;
      acc-=n;
      if (n!=turns[t]) changed=true;
      turns[t]=n;
      Tok r;
      r.push_back(0xf0); r.push_back(n&0xff); r.push_back((n>>8)&0xff);
      tok.push_back(r);
    }
    tok.push_back(Tok(1,0xff));
    if (pass>0 && !changed) break;
    s=pack(tok,loopTok,logAt,8,loopOut,2);
    // read it like the Z80 (cycles from bpdrv.asm)
    std::vector<unsigned char> mem(0x10000,0);
    for (size_t i=0; i<s.size() && logAt+i<0x10000; i++) mem[logAt+i]=s[i];
    unsigned int ptr=logAt, cnt=0;
    int depth=0;
    std::vector<std::pair<unsigned int,unsigned int>> stk;
    double cyc=0.0;
    auto gb=[&]() -> int {
      int a=mem[ptr&0xffff];
      ptr++;
      if (depth==0) {
        cyc+=109;
      } else {
        cnt=(cnt-1)&0xffff;
        if (cnt!=0) {
          cyc+=162;
        } else {
          cyc+=313;
          depth--;
          ptr=stk.back().first;
          cnt=stk.back().second;
          stk.pop_back();
        }
      }
      return a;
    };
    for (size_t t=0; t<ticks.size(); t++) {
      cyc=58.0;
      int guard=0;
      while (guard++<100000) {
        int a=gb();
        if (a<6) { gb(); gb(); cyc+=173; }
        else if (a>=0x10 && a<0x16) { gb(); cyc+=163; }
        else if (a==0xe0) {
          int lo=gb(), hi=gb(), nl=gb(), nh=gb();
          cyc+=419;
          stk.push_back(std::make_pair(ptr,cnt));
          depth++;
          cnt=nl|(nh<<8);
          ptr=lo|(hi<<8);
        } else if (a==0xf0) { gb(); gb(); cyc+=143; break; }
        else if (a==0xff) {
          cyc+=176;
          if (loopOut<0) break;
          ptr=logAt+loopOut;
          depth=0;
          stk.clear();
        }
      }
      cost[t]=cyc;
    }
  }
  size_t cap=0x10000-logAt;
  logAppendf("log: %d bytes (%d free)",(int)s.size(),(int)cap);
  if (s.size()>cap) {
    fail(fmt::sprintf(_("the song does not fit in the ZX Spectrum's memory: the log needs %d bytes but only %d are free."),(int)s.size(),(int)cap));
    return;
  }
  std::vector<unsigned char> blk(bpDriver,bpDriver+sizeof(bpDriver));
  auto at=[&](int addr) -> unsigned char& { return blk[addr-BPDRIVER_INIT]; };
  at(BPDRIVER_LOG)=logAt&0xff;
  at(BPDRIVER_LOG+1)=logAt>>8;
  if (loopOut>=0 && loopTick>=0) {
    at(BPDRIVER_LOOPP)=(logAt+loopOut)&0xff;
    at(BPDRIVER_LOOPP+1)=(logAt+loopOut)>>8;
  }
  blk.insert(blk.end(),s.begin(),s.end());
  double secs=(double)ticks.size()/tickRate;
  bool looping=(loopTick>=0);
  if (looping) secs+=(double)(ticks.size()-loopTick)/tickRate;
  std::vector<unsigned char> f=rgAYFile(e,blk,BPDRIVER_INIT,0,BPDRIVER_INIT,secs,looping);
  SafeWriter* w=new SafeWriter;
  w->init();
  w->write(f.data(),f.size());
  output.push_back(DivROMExportOutput("export.ay",w));
  progress[0].amount=1.0f;
  logAppend("finished!");
  running=false;
}

void DivExportAY::run() {
  int sysAY=-1, sysB=-1;
  for (int i=0; i<e->song.systemLen; i++) {
    if (e->song.system[i]==DIV_SYSTEM_SFX_BEEPER && sysB<0) sysB=i;
  }
  for (int i=0; i<e->song.systemLen; i++) {
    DivSystem s=e->song.system[i];
    if (s==DIV_SYSTEM_AY8910 && sysAY<0 && e->song.systemFlags[i].getInt("chipType",0)!=3) {
      sysAY=i;
    } else {
      logAppendf("WARNING: chip %d (%s) is not part of the ZX Spectrum 128 sound (one AY-3-8910); ignored",i,e->getSystemName(s));
    }
  }
  if (sysAY<0 && sysB>=0) {
    runBeeper(sysB);
    return;
  }
  if (sysAY<0) {
    fail(_("no AY-3-8910 in this song"));
    return;
  }
  std::vector<int> sys;
  sys.push_back(sysAY);
  if (!capture(sys)) {
    fail("aborted");
    return;
  }
  progress[0].amount=0.6f;
  logAppend("packing the register log...");

  double clk=rgAYClock(e,dispatchOf(sysAY),sysAY);
  RGAYConv ay(ZX_AY_CLOCK/clk);
  if (!ay.exact()) logAppendf("AY clock %.0fHz -> ZX Spectrum %.0fHz: periods rescaled",clk,ZX_AY_CLOCK);

  std::vector<Tok> tok;
  int loopTok=-1, pending=0;
  for (size_t t=0; t<ticks.size(); t++) {
    if ((int)t==loopTick) {
      putW(tok,pending);
      pending=0;
      loopTok=tok.size();
      ay.forget();
    }
    std::vector<Tok> f;
    for (RGWrite& w: ticks[t]) {
      std::vector<std::pair<int,int>> o;
      ay.write(w.addr,w.val&0xff,o);
      for (auto& p: o) {
        Tok c;
        c.push_back(p.first);
        c.push_back(p.second);
        f.push_back(c);
      }
    }
    if (!f.empty()) {
      putW(tok,pending);
      pending=0;
      tok.insert(tok.end(),f.begin(),f.end());
    }
    pending++;
  }
  putW(tok,pending);
  tok.push_back(Tok(1,0xff));
  if (ay.clamped) logAppend("WARNING: some AY periods are out of range at the ZX Spectrum clock");

  unsigned int logAt=AYDRIVER_DRVEND;
  int loopOut=-1;
  std::vector<unsigned char> s=pack(tok,loopTok,logAt,8,loopOut,2);
  size_t cap=0x10000-logAt;
  logAppendf("log: %d bytes (%d free)",(int)s.size(),(int)cap);
  if (s.size()>cap) {
    fail(fmt::sprintf(_("the song does not fit in the ZX Spectrum's memory: the log needs %d bytes but only %d are free.\nexport it as VGM instead (it has no size limit), or as KSS if it can be an MSX song."),(int)s.size(),(int)cap));
    return;
  }

  int steps=16, dly=1;
  unsigned int rate=0, acc0=0;
  rgZ80Steps(tickRate,50.0,3546900.0,steps,rate,dly,acc0);
  std::vector<unsigned char> blk(ayDriver,ayDriver+sizeof(ayDriver));
  auto at=[&](int addr) -> unsigned char& { return blk[addr-AYDRIVER_INIT]; };
  at(AYDRIVER_LOG)=logAt&0xff;
  at(AYDRIVER_LOG+1)=logAt>>8;
  for (int i=0; i<3; i++) at(AYDRIVER_RATE+i)=(rate>>(8*i))&0xff;
  for (int i=0; i<3; i++) at(AYDRIVER_ACCI+i)=(acc0>>(8*i))&0xff;
  at(AYDRIVER_STEPS)=steps;
  at(AYDRIVER_DLY)=dly&0xff;
  at(AYDRIVER_DLY+1)=dly>>8;
  if (loopOut>=0 && loopTick>=0) {
    at(AYDRIVER_LOOPP)=(logAt+loopOut)&0xff;
    at(AYDRIVER_LOOPP+1)=(logAt+loopOut)>>8;
  }
  blk.insert(blk.end(),s.begin(),s.end());

  // song length in 1/50 s (the loop played once more, then a fade)
  double secs=(double)ticks.size()/tickRate;
  bool looping=(loopTick>=0);
  if (looping) secs+=(double)(ticks.size()-loopTick)/tickRate;
  int len50=(int)MIN(65535.0,secs*50.0+0.5);

  // ZXAYEMUL file: pointers are signed 16-bit big endian offsets from the pointer itself
  std::vector<unsigned char> f;
  auto be16=[&](int v) { f.push_back((v>>8)&0xff); f.push_back(v&0xff); };
  std::vector<std::pair<size_t,size_t*>> fix;
  const char* tag="ZXAYEMUL";
  f.insert(f.end(),tag,tag+8);
  f.push_back(3); // file version
  f.push_back(0); // player version
  be16(0); // no special player
  size_t pAuthor=f.size(); be16(0);
  size_t pMisc=f.size(); be16(0);
  f.push_back(0); // songs-1
  f.push_back(0); // first song
  size_t pSongs=f.size(); be16(0);
  // song structure
  size_t songs=f.size();
  size_t pName=f.size(); be16(0);
  size_t pData=f.size(); be16(0);
  // song data
  size_t data=f.size();
  f.push_back(0); f.push_back(1); f.push_back(2); f.push_back(3); // channel order A B C, noise
  be16(len50);
  be16(looping?500:0); // fade
  f.push_back(0); f.push_back(0); // hi/lo registers
  size_t pPoints=f.size(); be16(0);
  size_t pAddr=f.size(); be16(0);
  size_t points=f.size();
  be16(AYDRIVER_INIT); // stack (grows down below the player)
  be16(AYDRIVER_INIT);
  be16(AYDRIVER_PLAY);
  size_t addrs=f.size();
  be16(AYDRIVER_INIT);
  be16(blk.size());
  size_t pBlk=f.size(); be16(0);
  be16(0); // end of the list
  auto putStrZ=[&](const String& str) -> size_t {
    size_t p=f.size();
    for (char c: str) f.push_back(c);
    f.push_back(0);
    return p;
  };
  size_t sAuthor=putStrZ(e->song.author);
  size_t sMisc=putStrZ("Registro Gamer Tracker (Furnace)");
  size_t sName=putStrZ(e->song.name.empty()?String("song"):e->song.name);
  size_t blkAt=f.size();
  f.insert(f.end(),blk.begin(),blk.end());
  auto rel=[&](size_t ptr, size_t target) {
    int d=(int)target-(int)ptr;
    f[ptr]=(d>>8)&0xff;
    f[ptr+1]=d&0xff;
  };
  rel(pAuthor,sAuthor);
  rel(pMisc,sMisc);
  rel(pSongs,songs);
  rel(pName,sName);
  rel(pData,data);
  rel(pPoints,points);
  rel(pAddr,addrs);
  rel(pBlk,blkAt);
  if (blkAt-pBlk>32767) {
    fail("internal error: AY data too far");
    return;
  }

  SafeWriter* w=new SafeWriter;
  w->init();
  w->write(f.data(),f.size());
  output.push_back(DivROMExportOutput("export.ay",w));
  progress[0].amount=1.0f;
  logAppend("finished!");
  running=false;
}
