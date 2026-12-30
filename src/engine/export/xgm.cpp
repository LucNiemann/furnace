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
// Registro Gamer: XGM export (SGDK's Z80 sound driver, Sega Mega Drive/Genesis).
// format: Stephane Dallongeville's xgm.txt (SGDK, MIT). the song goes as register writes per frame; the samples of
// the PCM channels go apart (8-bit signed, 14kHz) and the console's driver mixes them.
// the driver has no sample volume, pitch or loop: each combination used by the song becomes a ready sample.

#include "xgm.h"
#include "../engine.h"
#include "../ta-log.h"
#include "../../utfutils.h"
#include <fmt/printf.h>
#include <algorithm>
#include <map>
#include <math.h>

#define XGM_RATE 14000
#define XGM_MAX_SAMPLES 63

struct XGMNote {
  int tick, chan, smp, rate, vol, dir, pos;
  int len; // ticks until the channel is stopped or plays something else (-1: until the end)
  XGMNote(int t, int c, int s): tick(t), chan(c), smp(s), rate(0), vol(127), dir(0), pos(0), len(-1) {}
};

struct XGMKey {
  int smp, rate, vol, dir, pos;
  bool operator<(const XGMKey& o) const {
    if (smp!=o.smp) return smp<o.smp;
    if (rate!=o.rate) return rate<o.rate;
    if (vol!=o.vol) return vol<o.vol;
    if (dir!=o.dir) return dir<o.dir;
    return pos<o.pos;
  }
};

static void xgm16(std::vector<unsigned char>& v, size_t at, unsigned int x) {
  v[at]=x&0xff;
  v[at+1]=(x>>8)&0xff;
}

static void xgm32(std::vector<unsigned char>& v, unsigned int x) {
  v.push_back(x&0xff);
  v.push_back((x>>8)&0xff);
  v.push_back((x>>16)&0xff);
  v.push_back((x>>24)&0xff);
}

static void xgmText(std::vector<unsigned char>& v, const String& s) {
  for (size_t i=0; i<s.size();) {
    signed char l;
    int c=decodeUTF8((const unsigned char*)&s[i],l);
    if (l<1) break;
    if (c>0xffff) c='?';
    v.push_back(c&0xff);
    v.push_back((c>>8)&0xff);
    i+=l;
  }
  v.push_back(0);
  v.push_back(0);
}

// groups the writes of a frame into commands, keeping their order
class XGMFrame {
  std::vector<unsigned char>& out;
  int kind;
  std::vector<unsigned char> buf;
  public:
    void flush() {
      if (buf.empty()) return;
      int n=(int)buf.size()/((kind==2 || kind==3)?2:1);
      out.push_back((kind<<4)|(n-1));
      out.insert(out.end(),buf.begin(),buf.end());
      buf.clear();
    }
    void put(int k, int a, int b=-1) {
      if (k!=kind || buf.size()>=((k==2 || k==3)?32u:16u)) flush();
      kind=k;
      buf.push_back(a);
      if (b>=0) buf.push_back(b);
    }
    void play(int chan, int id) {
      flush();
      out.push_back(0x50|chan);
      out.push_back(id);
    }
    XGMFrame(std::vector<unsigned char>& o): out(o), kind(0) {}
};

void DivExportXGM::run() {
  int sysFM=-1, sysSN=-1;
  bool four=false;
  for (int i=0; i<e->song.systemLen; i++) {
    DivSystem s=e->song.system[i];
    bool isFour=(s==DIV_SYSTEM_YM2612_XGM || s==DIV_SYSTEM_YM2612_XGM_EXT);
    if (sysFM<0 && (isFour || s==DIV_SYSTEM_YM2612 || s==DIV_SYSTEM_YM2612_EXT || s==DIV_SYSTEM_YM2612_CSM)) {
      sysFM=i;
      four=isFour;
      if (e->song.systemFlags[i].getBool("rgFmPcm",false)) logAppend("WARNING: samples on FM channels are not possible in this format; they will be silent (use VGM)");
    } else if (sysSN<0 && s==DIV_SYSTEM_SMS) {
      sysSN=i;
      if (e->song.systemFlags[i].getBool("rgDac",false)) logAppend("WARNING: samples and wavetables on the PSG are not possible in this format; they will be silent (use VGM)");
    } else {
      logAppendf("WARNING: chip %d (%s) is not part of the Mega Drive; ignored",i,e->getSystemName(s));
    }
  }
  if (sysFM<0) {
    fail(_("no Mega Drive YM2612 in this song"));
    return;
  }
  std::vector<int> sys;
  sys.push_back(sysFM);
  if (sysSN>=0) sys.push_back(sysSN);
  if (!capture(sys)) {
    fail("aborted");
    return;
  }
  progress[0].amount=0.5f;

  // the driver runs once per frame: 50Hz (PAL) if the song's rate is a multiple of 50, 60Hz (NTSC) otherwise
  bool pal=(fabs(tickRate/50.0-round(tickRate/50.0))<0.004 && fabs(tickRate/60.0-round(tickRate/60.0))>0.004);
  double ratio=(pal?50.0:60.0)/tickRate;
  if (fabs(ratio-1.0)<0.01) {
    ratio=1.0;
  } else {
    logAppendf("WARNING: the song runs at %.2fHz and the driver at %dHz: events moved to the nearest frame",tickRate,pal?50:60);
  }
  auto frameOf=[&](int t) { return (int)floor(t*ratio+0.5); };
  int nTicks=(int)ticks.size();
  int nFrames=std::max(1,frameOf(nTicks));

  // notes of the PCM channels
  std::vector<XGMNote> notes;
  std::map<int,std::vector<int>> starts; // tick -> notes
  std::map<int,std::vector<int>> stops;  // tick -> channels
  int cur[4]={-1,-1,-1,-1}, vol[4]={127,127,127,127}, dir[4]={0,0,0,0}, pos[4]={0,0,0,0};
  int slides=0;
  for (int t=0; t<nTicks; t++) {
    int stopped=0;
    for (RGWrite& w: ticks[t]) {
      if (w.sys!=sysFM || w.addr<0xffff0000 || w.addr>=0xfffffff0) continue;
      int c=(w.addr>>8)&0xff;
      if (c>3 || (c>0 && !four)) continue;
      switch (w.addr&0xff) {
        case 0: // play
          if ((int)w.val>=e->song.sampleLen) break;
          if (cur[c]>=0) {
            if (notes[cur[c]].tick==t) {
              // replaced in the same tick
              std::vector<int>& st=starts[t];
              st.erase(std::remove(st.begin(),st.end(),cur[c]),st.end());
            }
            notes[cur[c]].len=t-notes[cur[c]].tick;
          }
          cur[c]=(int)notes.size();
          notes.push_back(XGMNote(t,c,w.val));
          notes.back().vol=vol[c];
          notes.back().dir=dir[c];
          notes.back().pos=pos[c];
          pos[c]=0;
          starts[t].push_back(cur[c]);
          stopped&=~(1<<c);
          break;
        case 1: // rate
          if (cur[c]<0) break;
          if (notes[cur[c]].tick==t || notes[cur[c]].rate==0) {
            notes[cur[c]].rate=w.val;
          } else if (notes[cur[c]].rate!=(int)w.val) {
            slides++;
          }
          break;
        case 2: // stop
          if (cur[c]<0) break;
          if (notes[cur[c]].tick==t) {
            std::vector<int>& st=starts[t];
            st.erase(std::remove(st.begin(),st.end(),cur[c]),st.end());
          }
          notes[cur[c]].len=t-notes[cur[c]].tick;
          cur[c]=-1;
          stopped|=1<<c;
          break;
        case 3: // direction
          dir[c]=w.val&1;
          if (cur[c]>=0 && notes[cur[c]].tick==t) notes[cur[c]].dir=dir[c];
          break;
        case 5: // position
          pos[c]=w.val;
          break;
        case 6: // volume
          vol[c]=w.val&127;
          if (cur[c]<0) break;
          if (notes[cur[c]].tick==t) {
            notes[cur[c]].vol=vol[c];
          } else {
            slides++;
          }
          break;
      }
    }
    for (int c=0; c<4; c++) if (stopped&(1<<c)) stops[t].push_back(c);
  }
  if (slides>0) logAppendf("WARNING: %d volume or pitch changes in the middle of a sample were left out (the driver has none)",slides);

  // samples: one for each combination of sample, rate, volume, direction and start
  std::vector<XGMKey> keys;
  std::map<XGMKey,int> keyId;
  std::vector<double> keyLen;
  std::vector<int> noteKey(notes.size(),0);
  for (std::pair<const int,std::vector<int>>& st: starts) for (int n: st.second) {
    XGMNote& o=notes[n];
    XGMKey k;
    k.smp=o.smp;
    k.rate=(o.rate>0)?o.rate:XGM_RATE;
    k.vol=o.vol;
    k.dir=o.dir;
    k.pos=o.pos;
    std::map<XGMKey,int>::iterator it=keyId.find(k);
    if (it==keyId.end()) {
      keyId[k]=(int)keys.size();
      noteKey[n]=(int)keys.size();
      keys.push_back(k);
      keyLen.push_back(0.0);
    } else {
      noteKey[n]=it->second;
    }
    double l=((o.len>=0)?o.len:(nTicks-o.tick))/tickRate;
    if (l>keyLen[noteKey[n]]) keyLen[noteKey[n]]=l;
  }
  if ((int)keys.size()>XGM_MAX_SAMPLES) {
    fail(fmt::sprintf(_("the song needs %d ready samples (each volume, pitch and start of a sample counts as one) and the XGM driver takes up to %d"),(int)keys.size(),XGM_MAX_SAMPLES));
    return;
  }

  std::vector<unsigned char> table(252,0), bank;
  std::map<std::vector<unsigned char>,int> same;
  std::vector<int> idOf(keys.size(),0);
  int nSmp=0;
  for (size_t i=0; i<keys.size(); i++) {
    XGMKey& k=keys[i];
    DivSample* s=e->getSample(k.smp);
    std::vector<unsigned char> d;
    // the same volume and stepping of the Tracker's own mixer
    int scale=(k.vol<=0)?0:(int)(128*pow(10.0f,(float)(k.vol-127)*0.75f/20.0f));
    int p=k.pos, acc=0, n=(int)s->samples;
    bool loops=(s->isLoopable() && !k.dir && s->loopEnd>s->loopStart);
    size_t most=loops?(size_t)(MIN(keyLen[i]+0.05,30.0)*XGM_RATE):(size_t)60*XGM_RATE;
    if (loops && keyLen[i]>30.0) logAppendf("WARNING: looped sample %d cut at 30 seconds",k.smp);
    while (p<n && d.size()<most) {
      d.push_back((unsigned char)((s->data8[k.dir?(n-p-1):p]*scale)>>7));
      acc+=k.rate;
      while (acc>=XGM_RATE) {
        acc-=XGM_RATE;
        p++;
        if (loops && p>=s->loopEnd) p=s->loopStart;
      }
    }
    if (d.empty()) continue;
    while (d.size()&255) d.push_back(0);
    std::map<std::vector<unsigned char>,int>::iterator it=same.find(d);
    if (it!=same.end()) {
      idOf[i]=it->second;
      continue;
    }
    if (d.size()>0xffff00) d.resize(0xffff00);
    xgm16(table,nSmp*4,bank.size()>>8);
    xgm16(table,nSmp*4+2,d.size()>>8);
    bank.insert(bank.end(),d.begin(),d.end());
    idOf[i]=++nSmp;
    same[d]=nSmp;
  }
  for (int i=nSmp; i<XGM_MAX_SAMPLES; i++) {
    xgm16(table,i*4,0xffff);
    xgm16(table,i*4+2,1);
  }
  if ((bank.size()>>8)>0xfffe) {
    fail(_("the samples do not fit in an XGM file"));
    return;
  }

  // music data
  progress[0].amount=0.7f;
  std::vector<unsigned char> mus;
  std::map<int,int> fmReg, fmLoop;
  int snReg[8], snLoop[8], snLatch=0;
  for (int i=0; i<8; i++) snReg[i]=snLoop[i]=-1;
  int loopAt=-1, t=0;
  for (int f=0; f<nFrames; f++) {
    if (loopTick>=0 && loopAt<0 && t>=loopTick) {
      loopAt=(int)mus.size();
      fmLoop=fmReg;
      for (int i=0; i<8; i++) snLoop[i]=snReg[i];
    }
    XGMFrame o(mus);
    for (; t<nTicks && (frameOf(t)<=f || f==nFrames-1); t++) {
      if (t==loopTick && loopAt<0) {
        // (the loop falls inside this frame)
        loopAt=-2;
      }
      for (RGWrite& w: ticks[t]) {
        if (w.sys==sysSN) {
          if (w.addr!=0) continue;
          int v=w.val&0xff;
          if (v&0x80) {
            snLatch=(v>>4)&7;
            if ((snLatch&1) || snLatch==6) snReg[snLatch]=v&15; else snReg[snLatch]=(MAX(0,snReg[snLatch])&0x3f0)|(v&15);
          } else if (!(snLatch&1) && snLatch!=6) {
            snReg[snLatch]=(MAX(0,snReg[snLatch])&15)|((v&63)<<4);
          }
          o.put(1,v);
          continue;
        }
        if (w.addr>=0x200) continue;
        int r=w.addr&0xff;
        if (w.addr==0x28) {
          o.put(4,w.val&0xff);
          continue;
        }
        // the driver takes care of the DAC
        if (w.addr==0x2a || (w.addr==0x2b && four)) continue;
        fmReg[w.addr]=w.val&0xff;
        o.put((w.addr&0x100)?3:2,r,w.val&0xff);
      }
      if (stops.count(t)) for (int c: stops[t]) o.play(c,0);
      if (starts.count(t)) for (int n: starts[t]) o.play(notes[n].chan,idOf[noteKey[n]]);
    }
    if (loopAt>=0 && f==nFrames-1) {
      // registers that the second pass expects as they were in the first (equal writes were left out of the log)
      for (std::pair<const int,int>& i: fmLoop) {
        int a=i.first;
        if (fmReg[a]==i.second || a==0x2b) continue;
        if ((a&0xf0)==0xa0) {
          // frequency: high byte (latch) first
          int hi=a|4;
          if (!(a&4) && fmLoop.count(hi)) {
            if (fmReg[hi]!=fmLoop[hi]) continue; // (goes with the high byte)
            o.put((a&0x100)?3:2,hi&0xff,fmLoop[hi]);
            o.put((a&0x100)?3:2,a&0xff,i.second);
          } else if ((a&4) && fmLoop.count(a&~4)) {
            o.put((a&0x100)?3:2,a&0xff,i.second);
            o.put((a&0x100)?3:2,a&0xfb,fmLoop[a&~4]);
          }
          continue;
        }
        o.put((a&0x100)?3:2,a&0xff,i.second);
      }
      for (int i=0; i<8; i++) if (snLoop[i]>=0 && snLoop[i]!=snReg[i]) {
        o.put(1,0x80|(i<<4)|(snLoop[i]&15));
        if (!(i&1) && i!=6) o.put(1,(snLoop[i]>>4)&63);
      }
    }
    o.flush();
    mus.push_back(0);
    if (loopAt==-2) {
      loopAt=(int)mus.size();
      fmLoop=fmReg;
      for (int i=0; i<8; i++) snLoop[i]=snReg[i];
    }
  }
  if (loopTick>=0 && loopAt>=0 && loopAt<(int)mus.size()) {
    mus.push_back(0x7e);
    mus.push_back(loopAt&0xff);
    mus.push_back((loopAt>>8)&0xff);
    mus.push_back((loopAt>>16)&0xff);
  } else {
    mus.push_back(0x7f);
  }

  // tags
  std::vector<unsigned char> gd;
  xgmText(gd,e->curSubSong->name.empty()?e->song.name:e->curSubSong->name);
  xgmText(gd,e->song.nameJ);
  xgmText(gd,e->song.category);
  xgmText(gd,e->song.categoryJ);
  xgmText(gd,"Sega Mega Drive / Genesis");
  xgmText(gd,"");
  xgmText(gd,e->song.author);
  xgmText(gd,e->song.authorJ);
  xgmText(gd,"");
  xgmText(gd,"Registro Gamer Tracker (Furnace)");
  xgmText(gd,"");

  std::vector<unsigned char> out;
  const char* id="XGM ";
  out.insert(out.end(),id,id+4);
  out.insert(out.end(),table.begin(),table.end());
  out.push_back((bank.size()>>8)&0xff);
  out.push_back((bank.size()>>16)&0xff);
  out.push_back(1);
  out.push_back((pal?1:0)|2);
  out.insert(out.end(),bank.begin(),bank.end());
  xgm32(out,mus.size());
  out.insert(out.end(),mus.begin(),mus.end());
  const char* gid="Gd3 ";
  out.insert(out.end(),gid,gid+4);
  xgm32(out,0x100);
  xgm32(out,gd.size());
  out.insert(out.end(),gd.begin(),gd.end());
  logAppendf("%d samples (%d KB), %d frames, %d bytes of music",nSmp,(int)(bank.size()/1024),nFrames,(int)mus.size());

  SafeWriter* w=new SafeWriter;
  w->init();
  w->write(out.data(),out.size());
  output.push_back(DivROMExportOutput("export.xgm",w));
  progress[0].amount=1.0f;
  logAppend("finished!");
  running=false;
}
