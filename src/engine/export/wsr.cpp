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
// Registro Gamer: WSR export (WonderSwan).
// the WSR is a WonderSwan ROM with a 32-byte footer ("WSRF"): the player (wsrdrv.asm, V30MZ) goes at the end, just
// before the footer, and the reset vector in the footer jumps to it. the samples of the PCM channel (8 bits) and
// the command log fill the ROM from its start. the HBlank timer interrupt (12000Hz) counts the ticks and plays the
// PCM; the command format is described in wsrdrv.asm.

#include "wsr.h"
#include "../engine.h"
#include "../ta-log.h"
#include <fmt/printf.h>
#include <map>
#include <math.h>

#include "wsrdrv.inc"

#define WSR_LINES 12000.0

typedef std::vector<unsigned char> Tok;

static void wsrPutWait(std::vector<Tok>& s, int frames) {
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

static void put3(Tok& t, unsigned int x) {
  t.push_back(x&0xff);
  t.push_back((x>>8)&0xff);
  t.push_back((x>>16)&0xff);
}

void DivExportWSR::run() {
  int sysW=-1;
  for (int i=0; i<e->song.systemLen; i++) {
    if (e->song.system[i]==DIV_SYSTEM_SWAN && sysW<0) {
      sysW=i;
    } else {
      logAppendf("WARNING: chip %d (%s) is not part of the WonderSwan sound; ignored",i,e->getSystemName(e->song.system[i]));
    }
  }
  if (sysW<0) {
    fail(_("no WonderSwan in this song"));
    return;
  }
  std::vector<int> sys;
  sys.push_back(sysW);
  if (!capture(sys)) {
    fail("aborted");
    return;
  }
  progress[0].amount=0.5f;
  logAppend("packing the register log...");

  // samples of the PCM channel (in the order they play), 8 bits unsigned as the voice port takes them
  std::map<int,int> smpId;
  std::vector<int> smpOrder;
  for (std::vector<RGWrite>& tw: ticks) {
    for (RGWrite& w: tw) {
      if (w.addr!=0xffff0000) continue;
      int si=(int)w.val;
      DivSample* s=e->getSample(si);
      if (si<0 || si>=e->song.sampleLen || s==NULL || s->samples<1 || s->data8==NULL) continue;
      if (!smpId.count(si)) {
        smpId[si]=smpOrder.size();
        smpOrder.push_back(si);
      }
    }
  }
  std::vector<unsigned char> smpData;
  std::vector<unsigned int> smpOff, smpLen, smpLoop, smpLoopLen;
  for (int si: smpOrder) {
    DivSample* s=e->getSample(si);
    unsigned int n=s->samples, ls=0, ll=0;
    if (s->isLoopable() && s->loopEnd>0 && s->loopEnd<=(int)s->samples && s->loopStart<s->loopEnd) {
      n=s->loopEnd;
      ls=s->loopStart;
      ll=s->loopEnd-s->loopStart;
    }
    smpOff.push_back(smpData.size());
    smpLen.push_back(n);
    smpLoop.push_back(ls);
    smpLoopLen.push_back(ll);
    for (unsigned int i=0; i<n; i++) smpData.push_back((unsigned char)(s->data8[i]+0x80));
  }

  // the log: sample addresses depend on where the ROM starts, so it is built once the ROM size is known
  auto buildLog=[&](unsigned int smpBase, int& loopTok) -> std::vector<Tok> {
    std::vector<Tok> tok;
    int pending=0;
    loopTok=-1;
    std::map<unsigned int,unsigned int> last;
    int lastStep=-1;
    for (size_t t=0; t<ticks.size(); t++) {
      if ((int)t==loopTick) {
        wsrPutWait(tok,pending);
        pending=0;
        loopTok=(int)tok.size();
        last.clear();
        lastStep=-1;
      }
      std::vector<Tok> f;
      for (RGWrite& w: ticks[t]) {
        Tok c;
        if (w.addr==0xffff0000) {
          std::map<int,int>::iterator it=smpId.find((int)w.val);
          if (it==smpId.end()) continue;
          int k=it->second;
          c.push_back(0x80);
          put3(c,smpBase+smpOff[k]);
          put3(c,smpLen[k]);
          put3(c,smpBase+smpOff[k]+smpLoop[k]);
          put3(c,smpLoopLen[k]);
        } else if (w.addr==0xffff0001) {
          int step=(int)((double)w.val*65536.0/WSR_LINES+0.5);
          if (step>0xffffff) step=0xffffff;
          if (step==lastStep) continue;
          lastStep=step;
          c.push_back(0x81);
          put3(c,step);
        } else if (w.addr==0xffff0002) {
          c.push_back(0x82);
        } else if (w.addr<0x80) {
          // frequencies, volumes and the wave RAM: writing the same value again does nothing
          bool dedup=(w.addr<0x0a || w.addr>=0x40);
          if (dedup) {
            std::map<unsigned int,unsigned int>::iterator it=last.find(w.addr);
            if (it!=last.end() && it->second==(w.val&0xff)) continue;
            last[w.addr]=w.val&0xff;
          }
          c.push_back(w.addr);
          c.push_back(w.val&0xff);
        } else {
          continue;
        }
        f.push_back(c);
      }
      if (!f.empty()) {
        wsrPutWait(tok,pending);
        pending=0;
        tok.insert(tok.end(),f.begin(),f.end());
      }
      pending++;
    }
    wsrPutWait(tok,pending);
    tok.push_back(Tok(1,0xff));
    return tok;
  };

  // ROM size: the smallest that holds samples + log + player + footer (64KB to 512KB)
  progress[0].amount=0.6f;
  int loopTok=-1, loopOut=-1;
  std::vector<Tok> tok=buildLog(0,loopTok);
  std::vector<unsigned char> log=pack(tok,loopTok,0,8,loopOut,3);
  size_t drvRoom=((sizeof(wsrDriver)+0x20+15)&~15)+16;
  size_t need=smpData.size()+log.size()+drvRoom;
  unsigned int romSize=0x10000;
  while (romSize<need && romSize<0x80000) romSize<<=1;
  if (romSize<need) {
    fail(fmt::sprintf(_("the song does not fit in a 512KB WonderSwan ROM (%d KB)"),(int)(need/1024)));
    return;
  }
  unsigned int romBase=0x100000-romSize;
  unsigned int logAddr=romBase+smpData.size();
  tok=buildLog(romBase,loopTok);
  log=pack(tok,loopTok,logAddr,8,loopOut,3);
  logAppendf("samples: %d bytes; log: %d commands -> %d bytes; ROM: %d KB",(int)smpData.size(),(int)tok.size(),(int)log.size(),(int)(romSize/1024));

  std::vector<unsigned char> rom(romSize,0xff);
  memcpy(rom.data(),smpData.data(),smpData.size());
  memcpy(rom.data()+smpData.size(),log.data(),log.size());
  // player: at the end, below the footer, at a 16-byte boundary (CS = address/16, IP = 0)
  unsigned int drvAddr=(0xfffe0-sizeof(wsrDriver))&~15;
  if (romBase+smpData.size()+log.size()>drvAddr) {
    fail("internal error: the log runs into the player");
    return;
  }
  unsigned int drvOff=drvAddr-romBase;
  memcpy(rom.data()+drvOff,wsrDriver,sizeof(wsrDriver));
  auto put3at=[&](unsigned int at, unsigned int x) {
    rom[at]=x&0xff;
    rom[at+1]=(x>>8)&0xff;
    rom[at+2]=(x>>16)&0xff;
  };
  put3at(drvOff+WSRDRIVER_LOG,logAddr);
  put3at(drvOff+WSRDRIVER_LOOP,(loopOut>=0)?(logAddr+loopOut):0);
  unsigned int lpt=(unsigned int)(WSR_LINES*65536.0/tickRate+0.5);
  rom[drvOff+WSRDRIVER_LPT]=lpt&0xff;
  rom[drvOff+WSRDRIVER_LPT+1]=(lpt>>8)&0xff;
  rom[drvOff+WSRDRIVER_LPT+2]=(lpt>>16)&0xff;
  rom[drvOff+WSRDRIVER_LPT+3]=(lpt>>24)&0xff;

  // footer: "WSRF", version, first song; then the cartridge header with the reset jump (FFFF:0000)
  unsigned int ft=romSize-0x20;
  memset(&rom[ft],0,0x20);
  rom[ft]='W'; rom[ft+1]='S'; rom[ft+2]='R'; rom[ft+3]='F';
  rom[ft+4]=1;
  rom[ft+5]=0;
  rom[ft+0x10]=0xea;
  rom[ft+0x11]=0;
  rom[ft+0x12]=0;
  rom[ft+0x13]=(drvAddr>>4)&0xff;
  rom[ft+0x14]=(drvAddr>>12)&0xff;
  rom[ft+0x15]=0x00; // publisher
  rom[ft+0x16]=0x01; // color
  rom[ft+0x1a]=(romSize>=0x80000)?0x03:(romSize>=0x40000)?0x02:0x01;

  SafeWriter* w=new SafeWriter;
  w->init();
  w->write(rom.data(),rom.size());
  output.push_back(DivROMExportOutput("export.wsr",w));
  progress[0].amount=1.0f;
  logAppend("finished!");
  running=false;
}
