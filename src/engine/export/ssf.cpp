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
// Registro Gamer: SSF export (Sega Saturn SCSP).
// the SSF holds the 68000's view of the 512KB of sound RAM: the player (ssfdrv.s) from 0, the samples from 1000h
// (in the 68000's byte order) and the command log right after them. a tick is counted in 44100Hz samples by the
// SCSP's Timer A.
//
// log format:
// - $00-$05 ii hh ll: write hh:ll to SCSP register 100000h+((cmd<<8)|ii)*2
// - $E0 a0 a1 a2 nl nh: play nh:nl bytes of log found at a2:a1:a0, then come back
// - $F0-$FD: end of tick, then wait cmd-$F0 more ticks
// - $FE nn: end of tick, then wait nn more ticks
// - $FF: jump to the loop point (or stop if the song ends)

#include "ssf.h"
#include "../engine.h"
#include "../ta-log.h"
#include "../platform/scsp.h"
#include <fmt/printf.h>
#include <zlib.h>
#include <map>
#include <math.h>

#include "ssfdrv.inc"

typedef std::vector<unsigned char> Tok;

static void ssfPutWait(std::vector<Tok>& s, int frames) {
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

static void ssfPut32BE(std::vector<unsigned char>& v, size_t at, unsigned int x) {
  v[at]=(x>>24)&0xff;
  v[at+1]=(x>>16)&0xff;
  v[at+2]=(x>>8)&0xff;
  v[at+3]=x&0xff;
}

static String ssfTimeStr(double secs) {
  int s=(int)(secs+0.999);
  return fmt::sprintf("%d:%02d",s/60,s%60);
}

void DivExportSSF::run() {
  int sysS=-1;
  for (int i=0; i<e->song.systemLen; i++) {
    if (e->song.system[i]==DIV_SYSTEM_SCSP && sysS<0) {
      sysS=i;
    } else {
      logAppendf("WARNING: chip %d (%s) is not part of the Saturn sound; ignored",i,e->getSystemName(e->song.system[i]));
    }
  }
  if (sysS<0) {
    fail(_("no Sega Saturn SCSP in this song"));
    return;
  }
  std::vector<int> sys;
  sys.push_back(sysS);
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
      ssfPutWait(tok,pending);
      pending=0;
      loopTok=(int)tok.size();
      last.clear();
    }
    std::vector<Tok> f;
    for (RGWrite& w: ticks[t]) {
      if (w.addr>=0xc00) continue;
      unsigned int idx=w.addr>>1;
      // key on/off (KYONEX) sempre vai: repetir o valor é uma ação
      bool always=(w.addr<0x400 && (w.addr&0x1e)==0 && (w.val&0x1000));
      std::map<unsigned int,unsigned int>::iterator it=last.find(idx);
      if (!always && it!=last.end() && it->second==w.val) continue;
      last[idx]=w.val;
      Tok c;
      c.push_back(idx>>8);
      c.push_back(idx&0xff);
      c.push_back((w.val>>8)&0xff);
      c.push_back(w.val&0xff);
      f.push_back(c);
    }
    if (!f.empty()) {
      ssfPutWait(tok,pending);
      pending=0;
      tok.insert(tok.end(),f.begin(),f.end());
    }
    pending++;
  }
  ssfPutWait(tok,pending);
  tok.push_back(Tok(1,0xff));

  // samples (sound RAM from 1000h, in the 68000's byte order)
  size_t smpLen=0;
  const unsigned char* smpMem=sampleMem(sysS,0,smpLen);
  std::vector<unsigned char> ram(0x1000,0);
  memcpy(ram.data(),ssfDriver,sizeof(ssfDriver));
  if (smpMem!=NULL && smpLen>SCSP_SAMPLES) {
    for (size_t i=SCSP_SAMPLES; i<smpLen; i++) ram.push_back(smpMem[i^1]);
  }
  while (ram.size()&3) ram.push_back(0);
  unsigned int logAddr=ram.size();

  progress[0].amount=0.6f;
  int loopOut=-1;
  std::vector<unsigned char> log=pack(tok,loopTok,logAddr,8,loopOut,3);
  ram.insert(ram.end(),log.begin(),log.end());
  logAppendf("samples: %d bytes; log: %d commands -> %d bytes",(int)(logAddr-SCSP_SAMPLES),(int)tok.size(),(int)log.size());

  DivPlatformSCSP* d=(DivPlatformSCSP*)dispatchOf(sysS);
  unsigned int limit=SCSP_RAM;
  if (d!=NULL && d->getDspBase()) limit=d->getDspBase();
  if (ram.size()>limit) {
    fail(fmt::sprintf(_("the song does not fit in the Saturn's 512KB of sound RAM (%d KB)"),(int)(ram.size()/1024)));
    return;
  }
  ssfPut32BE(ram,0x400,logAddr);
  ssfPut32BE(ram,0x404,(loopOut>=0)?(logAddr+loopOut):0);
  ssfPut32BE(ram,0x408,(unsigned int)(44100.0*65536.0/tickRate+0.5));

  // reserved section: load address (little-endian), then the RAM image
  std::vector<unsigned char> exe(4,0);
  exe.insert(exe.end(),ram.begin(),ram.end());

  // PSF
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
  w->write("PSF\x11",4);
  w->writeI(0);
  w->writeI(z.size());
  w->writeI(crc);
  w->write(z.data(),z.size());
  String tags="[TAG]";
  if (!e->song.name.empty()) tags+="title="+e->song.name+"\n";
  if (!e->song.author.empty()) tags+="artist="+e->song.author+"\n";
  if (!e->song.category.empty()) tags+="game="+e->song.category+"\n";
  tags+="length="+ssfTimeStr(secs)+"\n";
  tags+=(loopOut>=0)?"fade=10\n":"fade=0\n";
  tags+="utf8=1\n";
  tags+="ssfby=Registro Gamer Tracker (Furnace)\n";
  // RG: velocidade do tique, para a importação de volta usar a mesma
  tags+=fmt::sprintf("rgtick=%.4f\n",tickRate);
  w->writeText(tags);

  output.push_back(DivROMExportOutput("export.ssf",w));
  progress[0].amount=1.0f;
  logAppend("finished!");
  running=false;
}
