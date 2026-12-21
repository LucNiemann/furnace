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
// Registro Gamer: ROM/program export for two Z80 machines whose chips the Tracker has:
// - Casio PV-1000 (D65010G031): a cartridge ROM (.pv) that starts at $0000;
// - Enterprise 64/128 (DAVE): an EXOS program (.com, file type 5) loaded at $0100.
// the Z80 player (z80rdrv.asm) has no interrupt routine: it writes the ports of each tick and then waits a number of
// 26-cycle turns, worked out here from what the tick writes (every byte read costs the same; the repeated runs of the
// compressed log keep their own time in the driver), so the tempo is exact and equal ticks pack well.

#include "z80rom.h"
#include "../engine.h"
#include "../ta-log.h"
#include <fmt/printf.h>
#include <map>
#include <math.h>

#include "z80rdrv_pv.inc"
#include "z80rdrv_ep.inc"

typedef std::vector<unsigned char> Tok;

void DivExportZ80ROM::run() {
  DivSystem want=(machine==0)?DIV_SYSTEM_PV1000:DIV_SYSTEM_DAVE;
  const char* mName=(machine==0)?"Casio PV-1000":"Enterprise";
  int sysC=-1;
  for (int i=0; i<e->song.systemLen; i++) {
    if (e->song.system[i]==want && sysC<0) {
      sysC=i;
    } else {
      logAppendf("WARNING: chip %d (%s) is not exported to the %s; ignored",i,e->getSystemName(e->song.system[i]),mName);
    }
  }
  if (sysC<0) {
    fail(fmt::sprintf(_("no %s chip in this song"),(machine==0)?"PV-1000":"DAVE"));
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
  double z80=3579545.0;
  if (machine==0) {
    if (d!=NULL && d->chipClock>0) z80=(double)d->chipClock/5.0;
  } else {
    z80=4000000.0;
    if (d!=NULL && d->chipClock>0 && fabs((double)d->chipClock-8000000.0)>1000.0) {
      logAppendf("WARNING: DAVE clock %dHz: the Enterprise runs it at 8MHz (pitches will differ)",(int)d->chipClock);
    }
  }
  int nRegs=(machine==0)?4:16;

  // the writes of each tick: the last value of each register, in the order they first appear; unchanged ones dropped
  std::vector<std::vector<Tok>> perTick(ticks.size());
  int last[16];
  bool dac=false;
  for (int i=0; i<16; i++) last[i]=-1;
  for (size_t t=0; t<ticks.size(); t++) {
    if ((int)t==loopTick) for (int i=0; i<16; i++) last[i]=-1;
    std::vector<int> order;
    int val[16];
    for (int i=0; i<16; i++) val[i]=-1;
    for (RGWrite& w: ticks[t]) {
      if (w.addr>=(unsigned int)nRegs) continue;
      if (val[w.addr]<0) order.push_back(w.addr);
      val[w.addr]=w.val&0xff;
      if (machine==1 && w.addr==7 && (w.val&0x18)) dac=true;
    }
    for (int a: order) {
      if (val[a]==last[a]) continue;
      last[a]=val[a];
      Tok c;
      c.push_back(a);
      c.push_back(val[a]);
      perTick[t].push_back(c);
    }
  }
  if (dac) logAppend("WARNING: the DAVE's DAC mode (samples) is not exported");

  unsigned int drvAt=(machine==0)?Z80RDRIVERPV_INIT:Z80RDRIVEREP_INIT;
  unsigned int logAt=(machine==0)?Z80RDRIVERPV_DRVEND:Z80RDRIVEREP_DRVEND;
  unsigned int logEnd=(machine==0)?0x8000:0xbf00;
  // cycles per tick (z80rdrv.asm): each byte read 162, each write 79 + 2 bytes, the tick command 174 + 3 bytes and
  // 26 per wait turn. repeated runs pay for themselves (a debt in turns that the driver takes out of the next wait)
  const double turnT=26.0;
  double tickT=z80/tickRate;
  if (tickT>60000.0*turnT) {
    fail(_("the tick rate is too low for this player"));
    return;
  }
  std::vector<Tok> tok;
  int loopTok=-1;
  double acc=0.0;
  bool slow=false;
  for (size_t t=0; t<ticks.size(); t++) {
    if ((int)t==loopTick) loopTok=tok.size();
    tok.insert(tok.end(),perTick[t].begin(),perTick[t].end());
    acc+=tickT-(double)perTick[t].size()*(79.0+2.0*162.0)-(174.0+3.0*162.0);
    int n=(int)floor(acc/turnT+0.5);
    if (n<0) { n=0; slow=true; }
    acc-=n*turnT;
    Tok r;
    r.push_back(0xf0); r.push_back(n&0xff); r.push_back((n>>8)&0xff);
    tok.push_back(r);
  }
  tok.push_back(Tok(1,0xff));
  int loopOut=-1;
  std::vector<unsigned char> s=pack(tok,loopTok,logAt,8,loopOut,2);
  if (slow) logAppend("WARNING: some ticks have more writes than the Z80 can do in one tick (they run late)");
  size_t cap=logEnd-logAt;
  logAppendf("log: %d bytes (%d free)",(int)s.size(),(int)cap);
  if (s.size()>cap) {
    fail(fmt::sprintf(_("the song does not fit in the %s: the log needs %d bytes but only %d are free.\nexport it as VGM instead (it has no size limit)."),mName,(int)s.size(),(int)cap));
    return;
  }

  std::vector<unsigned char> blk;
  if (machine==0) blk.assign(z80rDriverPv,z80rDriverPv+sizeof(z80rDriverPv));
  else blk.assign(z80rDriverEp,z80rDriverEp+sizeof(z80rDriverEp));
  unsigned int aLog=(machine==0)?Z80RDRIVERPV_LOG:Z80RDRIVEREP_LOG;
  unsigned int aLoop=(machine==0)?Z80RDRIVERPV_LOOPP:Z80RDRIVEREP_LOOPP;
  blk[aLog-drvAt]=logAt&0xff;
  blk[aLog-drvAt+1]=logAt>>8;
  if (loopOut>=0 && loopTick>=0) {
    blk[aLoop-drvAt]=(logAt+loopOut)&0xff;
    blk[aLoop-drvAt+1]=(logAt+loopOut)>>8;
  }
  blk.insert(blk.end(),s.begin(),s.end());

  std::vector<unsigned char> f;
  if (machine==0) {
    // cartridge: 8, 16 or 32KB
    size_t size=8192;
    while (size<blk.size()) size<<=1;
    f=blk;
    f.resize(size,0xff);
  } else {
    // EXOS module header, type 5 (machine code program at $0100)
    f.resize(16,0);
    f[1]=5;
    f[2]=blk.size()&0xff;
    f[3]=(blk.size()>>8)&0xff;
    f.insert(f.end(),blk.begin(),blk.end());
  }
  SafeWriter* w=new SafeWriter;
  w->init();
  w->write(f.data(),f.size());
  output.push_back(DivROMExportOutput((machine==0)?"export.pv":"export.com",w));
  progress[0].amount=1.0f;
  logAppend("finished!");
  running=false;
}
