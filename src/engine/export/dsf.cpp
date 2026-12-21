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
// Registro Gamer: DSF export (Sega Dreamcast AICA).
// the DSF holds the ARM7's view of the 2MB of sound RAM: the player (dsfdrv.s) from 0, the samples from 10000h
// (little endian, as the ARM sees them) and the command log right after them. a tick is counted in 44100Hz
// samples by the AICA's timer A (the ARM polls it, no interrupts).
//
// log format (the same as the SSF's, with the AICA's registers every 4 bytes):
// - $00-$0B ii hh ll: write hh:ll to AICA register 800000h+((cmd<<8)|ii)*4
// - $E0 a0 a1 a2 nl nh: play nh:nl bytes of log found at a2:a1:a0, then come back
// - $F0-$FD: end of tick, then wait cmd-$F0 more ticks
// - $FE nn: end of tick, then wait nn more ticks
// - $FF: jump to the loop point (or stop if the song ends)

#include "dsf.h"
#include "../engine.h"
#include "../ta-log.h"
#include "../platform/aica.h"
#include <fmt/printf.h>
#include <zlib.h>
#include <map>
#include <math.h>

#include "dsfdrv.inc"

typedef std::vector<unsigned char> Tok;

static void dsfPutWait(std::vector<Tok>& s, int frames) {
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

static void dsfPut32LE(std::vector<unsigned char>& v, size_t at, unsigned int x) {
  v[at]=x&0xff;
  v[at+1]=(x>>8)&0xff;
  v[at+2]=(x>>16)&0xff;
  v[at+3]=(x>>24)&0xff;
}

static String dsfTimeStr(double secs) {
  int s=(int)(secs+0.999);
  return fmt::sprintf("%d:%02d",s/60,s%60);
}

void DivExportDSF::run() {
  int sysA=-1;
  for (int i=0; i<e->song.systemLen; i++) {
    if (e->song.system[i]==DIV_SYSTEM_AICA && sysA<0) {
      sysA=i;
    } else {
      logAppendf("WARNING: chip %d (%s) is not part of the Dreamcast sound; ignored",i,e->getSystemName(e->song.system[i]));
    }
  }
  if (sysA<0) {
    fail(_("no Sega Dreamcast AICA in this song"));
    return;
  }
  std::vector<int> sys;
  sys.push_back(sysA);
  if (!capture(sys)) {
    fail("aborted");
    return;
  }
  progress[0].amount=0.5f;
  logAppend("packing the register log...");

  // commands
  std::vector<Tok> tok;
  int loopTok=-1, pending=0;
  std::map<unsigned int,unsigned int> last;
  for (size_t t=0; t<ticks.size(); t++) {
    if ((int)t==loopTick) {
      dsfPutWait(tok,pending);
      pending=0;
      loopTok=(int)tok.size();
      last.clear();
    }
    std::vector<Tok> f;
    for (RGWrite& w: ticks[t]) {
      if (w.addr>=0x3000) continue;
      unsigned int idx=w.addr>>2;
      // key on/off (KYONEX) always goes: writing the same value again is an action
      bool always=(w.addr<0x2000 && (w.addr&0x7c)==0 && (w.val&0x8000));
      std::map<unsigned int,unsigned int>::iterator it=last.find(idx);
      if (!always && it!=last.end() && it->second==(w.val&0xffff)) continue;
      last[idx]=w.val&0xffff;
      Tok c;
      c.push_back(idx>>8);
      c.push_back(idx&0xff);
      c.push_back((w.val>>8)&0xff);
      c.push_back(w.val&0xff);
      f.push_back(c);
    }
    if (!f.empty()) {
      dsfPutWait(tok,pending);
      pending=0;
      tok.insert(tok.end(),f.begin(),f.end());
    }
    pending++;
  }
  dsfPutWait(tok,pending);
  tok.push_back(Tok(1,0xff));

  // sound RAM: the player, then the samples from 10000h (as the Tracker's AICA placed them)
  size_t smpLen=0;
  const unsigned char* smpMem=sampleMem(sysA,0,smpLen);
  std::vector<unsigned char> ram(AICA_SAMPLES,0);
  memcpy(ram.data(),dsfDriver,sizeof(dsfDriver));
  if (smpMem!=NULL && smpLen>AICA_SAMPLES) {
    ram.insert(ram.end(),smpMem+AICA_SAMPLES,smpMem+smpLen);
  }
  while (ram.size()&3) ram.push_back(0);
  unsigned int logAddr=ram.size();

  progress[0].amount=0.6f;
  int loopOut=-1;
  std::vector<unsigned char> log=pack(tok,loopTok,logAddr,8,loopOut,3);
  ram.insert(ram.end(),log.begin(),log.end());
  logAppendf("samples: %d bytes; log: %d commands -> %d bytes",(int)(logAddr-AICA_SAMPLES),(int)tok.size(),(int)log.size());

  if (ram.size()>AICA_RAM) {
    fail(fmt::sprintf(_("the song does not fit in the Dreamcast's 2MB of sound RAM (%d KB)"),(int)(ram.size()/1024)));
    return;
  }
  dsfPut32LE(ram,0x40,logAddr);
  dsfPut32LE(ram,0x44,(loopOut>=0)?(logAddr+loopOut):0);
  dsfPut32LE(ram,0x48,(unsigned int)(44100.0*65536.0/tickRate+0.5));

  // program: load address (little-endian), then the RAM image
  std::vector<unsigned char> exe(4,0);
  exe.insert(exe.end(),ram.begin(),ram.end());

  // PSF (version 12h: Dreamcast)
  progress[0].amount=0.8f;
  uLongf zLen=compressBound(exe.size());
  std::vector<unsigned char> z(zLen);
  if (compress2(z.data(),&zLen,exe.data(),exe.size(),9)!=Z_OK) {
    fail("could not compress the program");
    return;
  }
  z.resize(zLen);
  unsigned int crc=crc32(0L,z.data(),z.size());

  double secs=(double)ticks.size()/tickRate;
  if (loopOut>=0 && loopTick>=0) secs+=(double)(ticks.size()-loopTick)/tickRate;

  SafeWriter* w=new SafeWriter;
  w->init();
  w->write("PSF\x12",4);
  w->writeI(0);
  w->writeI(z.size());
  w->writeI(crc);
  w->write(z.data(),z.size());
  String tags="[TAG]";
  if (!e->song.name.empty()) tags+="title="+e->song.name+"\n";
  if (!e->song.author.empty()) tags+="artist="+e->song.author+"\n";
  if (!e->song.category.empty()) tags+="game="+e->song.category+"\n";
  tags+="length="+dsfTimeStr(secs)+"\n";
  tags+=(loopOut>=0)?"fade=10\n":"fade=0\n";
  tags+="utf8=1\n";
  tags+="dsfby=Registro Gamer Tracker (Furnace)\n";
  tags+=fmt::sprintf("rgtick=%.4f\n",tickRate);
  w->writeText(tags);

  output.push_back(DivROMExportOutput("export.dsf",w));
  progress[0].amount=1.0f;
  logAppend("finished!");
  running=false;
}
