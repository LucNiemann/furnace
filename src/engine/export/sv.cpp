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
// Registro Gamer: ROM export for the Watara Supervision (.sv).
// the 6502 player (svdrv.asm) sits at the end of the last bank ($C000-$FFFF, fixed); the register log fills 16KB
// banks read through the $8000 window; the samples go in the first banks, where the DMA reads them (the same offsets
// as the Tracker's sample memory). the cartridge has up to 8 banks (128KB). no interrupts: each tick ends with a wait in 27-cycle
// turns worked out here from what the tick writes (the player keeps the time of the repeated runs itself).

#include "sv.h"
#include "../engine.h"
#include "../ta-log.h"
#include <fmt/printf.h>
#include <math.h>

#include "svdrv.inc"

typedef std::vector<unsigned char> Tok;

void DivExportSV::run() {
  int sysC=-1;
  for (int i=0; i<e->song.systemLen; i++) {
    if (e->song.system[i]==DIV_SYSTEM_SUPERVISION && sysC<0) {
      sysC=i;
    } else {
      logAppendf("WARNING: chip %d (%s) is not exported to the Supervision; ignored",i,e->getSystemName(e->song.system[i]));
    }
  }
  if (sysC<0) {
    fail(_("no Supervision chip in this song"));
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

  DivDispatch* d=dispatchOf(sysC);
  double cpu=4000000.0;
  if (d!=NULL && d->chipClock>0) cpu=(double)d->chipClock;

  // cycles per tick (svdrv.asm): each write 178, the tick command 293 and 27 per wait turn
  const double turnT=27.0;
  double tickT=cpu/tickRate;
  if (tickT>60000.0*turnT) {
    fail(_("the tick rate is too low for this player"));
    return;
  }
  std::vector<Tok> tok;
  int loopTok=-1;
  double acc=0.0;
  bool slow=false;
  // the Tracker rewrites every register each tick; repeated values are dropped where that changes nothing: the DMA
  // size and rate (1A, 1B) only hold a value, and the length counters (13, 17, 29: count down at 60Hz from the value
  // written, 201 for the C8 the Tracker uses) are written again at least once a second
  int lastV[64], lastT[64];
  for (int i=0; i<64; i++) { lastV[i]=-1; lastT[i]=-1000000; }
  for (size_t t=0; t<ticks.size(); t++) {
    if ((int)t==loopTick) {
      loopTok=tok.size();
      for (int i=0; i<64; i++) { lastV[i]=-1; lastT[i]=-1000000; }
    }
    int nw=0;
    for (RGWrite& w: ticks[t]) {
      if (w.addr<0x10 || w.addr>=0x40) continue;
      int a=w.addr, v=w.val&0xff;
      bool pure=(a==0x1a || a==0x1b);
      bool counter=(a==0x13 || a==0x17 || a==0x29);
      if (v==lastV[a] && (pure || (counter && (int)t-lastT[a]<60))) continue;
      lastV[a]=v;
      lastT[a]=(int)t;
      Tok c;
      c.push_back(w.addr);
      c.push_back(w.val&0xff);
      tok.push_back(c);
      nw++;
    }
    acc+=tickT-(double)nw*178.0-293.0;
    int n=(int)floor(acc/turnT+0.5);
    if (n<0) { n=0; slow=true; }
    acc-=n*turnT;
    Tok r;
    r.push_back(0xf0); r.push_back(n&0xff); r.push_back((n>>8)&0xff);
    tok.push_back(r);
  }
  tok.push_back(Tok(1,0xff));
  if (slow) logAppend("WARNING: some ticks have more writes than the 6502 can do in one tick (they run late)");

  int loopOut=-1;
  std::vector<unsigned char> s=pack(tok,loopTok,0,8,loopOut,3);

  // banks: samples first, then the log, then the player in the last one
  size_t sampLen=0;
  const unsigned char* sampMem=NULL;
  if (d!=NULL) {
    sampLen=d->getSampleMemUsage(0);
    sampMem=(const unsigned char*)d->getSampleMem(0);
  }
  int nS=(int)((sampLen+16383)/16384);
  int nL=(int)((s.size()+16383)/16384);
  if (nL<1) nL=1;
  logAppendf("log: %d bytes (%d bank(s))",(int)s.size(),nL);
  if (nS+nL+1>8) {
    fail(fmt::sprintf(_("the song does not fit in a Supervision ROM (128KB): the log needs %d KB and the samples %d KB.\nexport it as VGM instead (it has no size limit)."),nL*16,nS*16));
    return;
  }
  int banks=2;
  while (banks<nS+nL+1) banks<<=1;
  std::vector<unsigned char> rom((size_t)banks*16384,0xff);
  if (sampMem!=NULL && sampLen>0) memcpy(rom.data(),sampMem,sampLen);
  memcpy(rom.data()+(size_t)nS*16384,s.data(),s.size());
  size_t base=(size_t)(banks-2)*16384;   // CPU $8000 as if the last two banks were mapped
  auto at=[&](unsigned int addr) -> unsigned char& { return rom[base+(addr-0x8000)]; };
  for (size_t i=0; i<sizeof(svDriver); i++) at(SVDRIVER_INIT+i)=svDriver[i];
  at(SVDRIVER_WIN0V)=(nS<<5)&0xe0;
  if (loopOut>=0 && loopTick>=0) {
    at(SVDRIVER_LOOPP)=loopOut&0xff;
    at(SVDRIVER_LOOPP+1)=(loopOut>>8)&0xff;
    at(SVDRIVER_LOOPP+2)=(loopOut>>16)&0xff;
    at(SVDRIVER_LOOPON)=1;
  }
  at(0xfffa)=SVDRIVER_NMIV&0xff; at(0xfffb)=SVDRIVER_NMIV>>8;
  at(0xfffc)=SVDRIVER_INIT&0xff; at(0xfffd)=SVDRIVER_INIT>>8;
  at(0xfffe)=SVDRIVER_NMIV&0xff; at(0xffff)=SVDRIVER_NMIV>>8;
  logAppendf("ROM: %dKB (%d bank(s) of samples)",banks*16,nS);

  SafeWriter* w=new SafeWriter;
  w->init();
  w->write(rom.data(),rom.size());
  output.push_back(DivROMExportOutput("export.sv",w));
  progress[0].amount=1.0f;
  logAppend("finished!");
  running=false;
}
