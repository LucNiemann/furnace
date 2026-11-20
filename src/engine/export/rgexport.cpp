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

#include "rgexport.h"
#include "../engine.h"
#include "../ta-log.h"

// a song that never ends is cut after this many ticks (1 hour at 60Hz)
#define RG_MAX_TICKS (60*60*60)

void DivExportRG::fail(const String& why) {
  logAppend("ERROR: "+why);
  failed=true;
  running=false;
}

bool DivExportRG::capture(const std::vector<int>& sys) {
  ticks.clear();
  loopTick=-1;
  tickRate=e->curSubSong->hz;
  if (tickRate<=0) tickRate=60;

  e->stop();
  e->repeatPattern=false;
  e->setOrder(0);
  logAppend("playing and logging register writes...");

  bool ok=true;
  e->synchronizedSoft([&]() {
    double origRate=e->got.rate;
    e->got.rate=44100;

    e->calcSongTimestamps();
    int loopOrder=e->curSubSong->ts.loopStart.order;
    int loopRow=e->curSubSong->ts.loopStart.row;
    bool loopable=e->curSubSong->ts.isLoopable;
    logAppendf("loop point: %d %d%s",loopOrder,loopRow,loopable?"":" (song ends)");
    e->warnings="";

    e->curOrder=0;
    e->freelance=false;
    e->playing=false;
    e->extValuePresent=false;
    e->remainingLoops=-1;

    for (int i: sys) {
      e->disCont[i].dispatch->toggleRegisterDump(true);
      e->disCont[i].dispatch->getRegisterWrites().clear();
    }
    e->playSub(false);

    std::vector<RGWrite> pre;
    auto collect=[&](std::vector<RGWrite>& out) {
      for (int i: sys) {
        std::vector<DivRegWrite>& writes=e->disCont[i].dispatch->getRegisterWrites();
        for (DivRegWrite& w: writes) out.push_back(RGWrite(i,w.addr,w.val));
        writes.clear();
      }
    };
    collect(pre);

    while (true) {
      if (loopTick<0 && loopable && loopOrder==e->curOrder && loopRow==e->curRow) {
        if ((e->ticks-((e->tempoAccum+e->virtualTempoN)/e->virtualTempoD))<=0) {
          loopTick=(int)ticks.size();
        }
      }
      if (e->nextTick(false,true) || !e->playing) break;
      ticks.push_back(pre);
      pre.clear();
      collect(ticks.back());
      if (ticks.size()>=RG_MAX_TICKS) {
        logAppend("song too long; cutting at one hour");
        break;
      }
      if (mustAbort) {
        ok=false;
        break;
      }
    }
    if (ticks.empty()) ticks.push_back(pre);
    if (!loopable) loopTick=-1;

    for (int i=0; i<e->song.systemLen; i++) {
      e->disCont[i].dispatch->getRegisterWrites().clear();
    }
    for (int i: sys) e->disCont[i].dispatch->toggleRegisterDump(false);
    e->got.rate=origRate;
    e->remainingLoops=-1;
    e->playing=false;
    e->freelance=false;
    e->extValuePresent=false;
  });
  logAppendf("%d ticks at %.2fHz, loop at tick %d",(int)ticks.size(),tickRate,loopTick);
  return ok;
}

const unsigned char* DivExportRG::sampleMem(int sys, int index, size_t& len) {
  DivDispatch* d=e->disCont[sys].dispatch;
  len=d->getSampleMemUsage(index);
  return (const unsigned char*)d->getSampleMem(index);
}

void DivExportRG::start() {
#ifdef __EMSCRIPTEN__
  // no threads in the browser build: export right away
  exportThread=NULL;
  run();
#else
  exportThread=new std::thread(&DivExportRG::run,this);
#endif
}

bool DivExportRG::go(DivEngine* eng) {
  progress[0].name="Progress";
  progress[0].amount=0.0f;
  e=eng;
  running=true;
  failed=false;
  mustAbort=false;
  exportThread=NULL;
  start();
  return true;
}

void DivExportRG::wait() {
  if (exportThread!=NULL) {
    exportThread->join();
    delete exportThread;
    exportThread=NULL;
  }
}

void DivExportRG::abort() {
  mustAbort=true;
  wait();
}

bool DivExportRG::isRunning() {
  return running;
}

bool DivExportRG::hasFailed() {
  return failed;
}

DivROMExportProgress DivExportRG::getProgress(int index) {
  if (index<0 || index>1) return progress[1];
  return progress[index];
}
