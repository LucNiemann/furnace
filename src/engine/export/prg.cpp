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
// Registro Gamer: PRG export for the Commodore VIC-20, PET and Plus/4 (C16/Plus4 TED).
// a program (load address + bytes) that starts with a BASIC line (SYS) and plays a register log forever with the
// interrupts off: the 6502 player (cbmdrv.asm) waits for timer 1 (VIA on the VIC-20 and the PET, the TED's on the
// Plus/4) and writes the sound registers. on the VIC-20, the key-on that loads a waveform into the shift
// register (writes 16 cycles apart, as the Tracker does it) is a command of its own.
// the program goes at the machine's BASIC start: VIC-20 $1201 (with an 8KB expansion or more), PET $0401,
// Plus/4 $1001; the log runs up to $7FFF.

#include "prg.h"
#include "../engine.h"
#include "../ta-log.h"
#include <fmt/printf.h>
#include <map>
#include <math.h>

#include "cbmdrv_vic.inc"
#include "cbmdrv_pet.inc"
#include "cbmdrv_ted.inc"

typedef std::vector<unsigned char> Tok;

static void prgPutWait(std::vector<Tok>& s, int frames) {
  while (frames>0) {
    int k=frames-1;
    if (k>255) k=255;
    if (k<=13) {
      s.push_back(Tok(1,(unsigned char)(0xf0+k)));
    } else {
      Tok t;
      t.push_back(0xfe);
      t.push_back(k);
      s.push_back(t);
    }
    frames-=k+1;
  }
}

void DivExportPRG::run() {
  int sysC=-1, mach=-1;   // 0 VIC-20, 1 PET, 2 Plus/4
  for (int i=0; i<e->song.systemLen; i++) {
    DivSystem s=e->song.system[i];
    int m=(s==DIV_SYSTEM_VIC20)?0:(s==DIV_SYSTEM_PET)?1:(s==DIV_SYSTEM_TED)?2:-1;
    if (m>=0 && sysC<0) {
      sysC=i;
      mach=m;
    } else {
      logAppendf("WARNING: chip %d (%s) is not exported to PRG; ignored",i,e->getSystemName(s));
    }
  }
  if (sysC<0) {
    fail(_("no VIC-20, PET or TED in this song"));
    return;
  }
  std::vector<int> sys;
  sys.push_back(sysC);
  if (!capture(sys)) {
    fail("aborted");
    return;
  }
  progress[0].amount=0.5f;
  logAppend("packing the register log...");

  const unsigned char* drv=(mach==0)?cbmDriverVic:(mach==1)?cbmDriverPet:cbmDriverTed;
  size_t drvLen=(mach==0)?sizeof(cbmDriverVic):(mach==1)?sizeof(cbmDriverPet):sizeof(cbmDriverTed);
  unsigned int org=(mach==0)?0x1201:(mach==1)?0x0401:0x1001;
  unsigned int aLog=(mach==0)?CBMVIC_LOG:(mach==1)?CBMPET_LOG:CBMTED_LOG;
  unsigned int aLoop=(mach==0)?CBMVIC_LOOPP:(mach==1)?CBMPET_LOOPP:CBMTED_LOOPP;
  unsigned int aPer=(mach==0)?CBMVIC_PERIOD:(mach==1)?CBMPET_PERIOD:CBMTED_PERIOD;
  unsigned int aSteps=(mach==0)?CBMVIC_STEPS:(mach==1)?CBMPET_STEPS:CBMTED_STEPS;
  unsigned int drvEnd=(mach==0)?CBMVIC_DRVEND:(mach==1)?CBMPET_DRVEND:CBMTED_DRVEND;

  // VIC-20 waveform loading: the values written 16 cycles apart (as DivPlatformVIC20::acquire writes them)
  static const unsigned char loadFreq[3]={0x7e,0x7d,0x7b};
  static const unsigned char wavePatterns[16]={
    0b0, 0b10, 0b100, 0b110, 0b1000, 0b1010, 0b1011, 0b1110,
    0b10010, 0b10100, 0b10110, 0b11000, 0b11010, 0b100100, 0b101010, 0b101100
  };

  std::vector<Tok> tok;
  int loopTok=-1, pending=0;
  std::map<unsigned int,unsigned int> last;
  for (size_t t=0; t<ticks.size(); t++) {
    if ((int)t==loopTick) {
      prgPutWait(tok,pending);
      pending=0;
      loopTok=tok.size();
      last.clear();
    }
    std::vector<Tok> f;
    for (RGWrite& w: ticks[t]) {
      Tok c;
      if (mach==0 && (w.addr&0xfffffff0)==0xffff0000) {
        int v=w.addr&3;
        if (v>2) continue;
        int wave=(w.val>>8)&15;
        c.push_back(0x40+v);
        for (int bit=2; bit<=7; bit++) c.push_back(loadFreq[v]|((wavePatterns[wave]<<bit)&0x80));
        c.push_back(w.val&0xff);
        last[10+v]=w.val&0xff;
      } else if (mach==1 && w.addr==0xffff0000) {
        std::map<unsigned int,unsigned int>::iterator it=last.find(0x50);
        if (it!=last.end() && it->second==(w.val&1)) continue;
        last[0x50]=w.val&1;
        c.push_back(0x50);
        c.push_back(w.val&1);
      } else if (w.addr<0x40) {
        bool always=(mach==1 && w.addr==10);   // PET: writing the shift register restarts the pattern
        std::map<unsigned int,unsigned int>::iterator it=last.find(w.addr);
        if (!always && it!=last.end() && it->second==(w.val&0xff)) continue;
        last[w.addr]=w.val&0xff;
        c.push_back(w.addr);
        c.push_back(w.val&0xff);
      } else {
        continue;
      }
      f.push_back(c);
    }
    if (!f.empty()) {
      prgPutWait(tok,pending);
      pending=0;
      tok.insert(tok.end(),f.begin(),f.end());
    }
    pending++;
  }
  prgPutWait(tok,pending);
  tok.push_back(Tok(1,0xff));

  int loopOut=-1;
  std::vector<unsigned char> s=pack(tok,loopTok,drvEnd,8,loopOut,2);
  size_t cap=0x8000-drvEnd;
  logAppendf("log: %d bytes (%d free)",(int)s.size(),(int)cap);
  if (s.size()>cap) {
    fail(fmt::sprintf(_("the song does not fit in the memory: the log needs %d bytes but only %d are free"),(int)s.size(),(int)cap));
    return;
  }

  // timer: cycles per tick, in STEPS equal parts of up to 65000 cycles
  DivDispatch* d=dispatchOf(sysC);
  double clk=(d!=NULL && d->chipClock>0)?(double)d->chipClock:1000000.0;
  if (mach==2) clk/=2.0;   // the TED's timers count at the single clock
  double cyc=clk/tickRate;
  int steps=(int)ceil(cyc/65000.0);
  if (steps<1) steps=1;
  if (steps>255) steps=255;
  int per=(int)floor(cyc/steps+0.5);
  if (mach<2) per-=2;     // VIA timer 1 (continuous): N+2 cycles
  if (per<200) per=200;
  if (per>65535) per=65535;

  std::vector<unsigned char> img(drv,drv+drvLen);
  auto at=[&](unsigned int a) -> unsigned char& { return img[a-org]; };
  at(aLog)=drvEnd&0xff;
  at(aLog+1)=drvEnd>>8;
  if (loopOut>=0 && loopTick>=0) {
    at(aLoop)=(drvEnd+loopOut)&0xff;
    at(aLoop+1)=(drvEnd+loopOut)>>8;
  }
  at(aPer)=per&0xff;
  at(aPer+1)=per>>8;
  at(aSteps)=steps;
  img.resize(drvEnd-org,0);
  img.insert(img.end(),s.begin(),s.end());
  unsigned int end=org+img.size();
  if (mach==0) {
    if (end>0x1e00) logAppendf("VIC-20: the program ends at $%04X: it needs a %dKB memory expansion",end,(end<=0x4000)?8:(end<=0x6000)?16:24);
  } else if (mach==1) {
    logAppendf("PET: the program ends at $%04X (it needs %dKB of RAM)",end,(end<=0x2000)?8:(end<=0x4000)?16:32);
  } else {
    if (end>0x4000) logAppendf("Plus/4: the program ends at $%04X (more than a C16 has)",end);
  }

  SafeWriter* w=new SafeWriter;
  w->init();
  w->writeC(org&0xff);
  w->writeC(org>>8);
  w->write(img.data(),img.size());
  output.push_back(DivROMExportOutput("export.prg",w));
  progress[0].amount=1.0f;
  logAppend("finished!");
  running=false;
}
