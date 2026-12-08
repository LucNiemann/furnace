// Registro Gamer: ponte para os núcleos do libvgm (ver rgvgm.h)
#include "rgvgm.h"
#include <string.h>
#include <stdlib.h>
extern "C" {
#include "../../../../../extern/libvgm/stdtype.h"
#include "../../../../../extern/libvgm/emu/EmuStructs.h"
#include "../../../../../extern/libvgm/emu/SoundDevs.h"
#include "../../../../../extern/libvgm/emu/cores/2151intf.h"
#include "../../../../../extern/libvgm/emu/cores/2612intf.h"
#include "../../../../../extern/libvgm/emu/cores/opnintf.h"
#include "../../../../../extern/libvgm/emu/cores/ayintf.h"
#include "../../../../../extern/libvgm/emu/cores/sn764intf.h"
#include "../../../../../extern/libvgm/emu/cores/segapcm.h"
#include "../../../../../extern/libvgm/emu/cores/okim6295.h"
}

static const DEV_DECL* declOf(int id) {
  switch (id) {
    case RGVGM_YM2151: return &sndDev_YM2151;
    case RGVGM_YM2612: return &sndDev_YM2612;
    case RGVGM_YM2203: return &sndDev_YM2203;
    case RGVGM_YM2608: return &sndDev_YM2608;
    case RGVGM_YM2610: return &sndDev_YM2610;
    case RGVGM_AY8910: return &sndDev_AY8910;
    case RGVGM_SN76496: return &sndDev_SN76496;
    case RGVGM_SEGAPCM: return &sndDev_SegaPCM;
    case RGVGM_OKIM6295: return &sndDev_MSM6295;
  }
  return NULL;
}

static void* findFunc(const DEV_DEF* def, UINT8 funcType, UINT8 rwType) {
  for (const DEVDEF_RWFUNC* f=def->rwFuncs; f && f->funcPtr; f++) {
    if (f->funcType==funcType && f->rwType==rwType) return f->funcPtr;
  }
  return NULL;
}

static bool startDef(RGVgmChip* c, const DEV_DEF* def, DEV_GEN_CFG* cfg, DEV_INFO* inf) {
  memset(inf,0,sizeof(DEV_INFO));
  if (def->Start(cfg,inf)) return false;
  c->data=inf->dataPtr;
  c->def=def;
  c->rate=inf->sampleRate;
  c->wr=findFunc(def,RWF_REGISTER|RWF_WRITE,DEVRW_A8D8);
  c->wrMem=findFunc(def,RWF_MEMORY|RWF_WRITE,DEVRW_BLOCK);
  c->wrMemSize=findFunc(def,RWF_MEMORY|RWF_WRITE,DEVRW_MEMSIZE);
  if (def->Reset) def->Reset(c->data);
  return true;
}

bool rgvgm_start(RGVgmChip* c, int devID, unsigned int clock, unsigned char flags) {
  const DEV_DECL* decl=declOf(devID);
  if (!decl || !decl->cores[0]) return false;
  DEV_GEN_CFG cfg;
  memset(&cfg,0,sizeof(cfg));
  cfg.emuCore=0;
  cfg.srMode=DEVRI_SRMODE_NATIVE;
  cfg.flags=flags;
  cfg.clock=clock;
  cfg.smplRate=44100;
  DEV_INFO inf;
  // AY8910: a estrutura de configuração do AY é maior (tipo do chip)
  AY8910_CFG ayCfg;
  if (devID==RGVGM_AY8910) {
    memset(&ayCfg,0,sizeof(ayCfg));
    ayCfg._genCfg=cfg;
    ayCfg.chipType=AYTYPE_AY8910;
    ayCfg.chipFlags=flags;
    if (!startDef(c,decl->cores[0],(DEV_GEN_CFG*)&ayCfg,&inf)) return false;
  } else {
    if (!startDef(c,decl->cores[0],&cfg,&inf)) return false;
  }
  // chip ligado (o SSG do YM2203/2608/2610): liga com o núcleo padrão dele
  if (inf.linkDevCount && inf.linkDevs) {
    const DEVLINK_INFO* li=&inf.linkDevs[0];
    const DEV_DECL* ld=declOf(li->devID);
    if (ld && ld->cores[0] && c->def && ((const DEV_DEF*)c->def)->LinkDevice) {
      c->link=new RGVgmChip;
      DEV_INFO linf;
      if (startDef(c->link,ld->cores[0],li->cfg,&linf)) {
        ((const DEV_DEF*)c->def)->LinkDevice(c->data,li->linkID,&linf);
      } else {
        delete c->link; c->link=NULL;
      }
    }
    for (UINT32 i=0; i<inf.linkDevCount; i++) free(inf.linkDevs[i].cfg);
    free(inf.linkDevs);
  }
  return true;
}

void rgvgm_stop(RGVgmChip* c) {
  if (c->link) { rgvgm_stop(c->link); delete c->link; c->link=NULL; }
  if (c->def && c->data) ((const DEV_DEF*)c->def)->Stop(c->data);
  c->data=NULL; c->def=NULL;
}

void rgvgm_reset(RGVgmChip* c) {
  if (c->def && c->data) ((const DEV_DEF*)c->def)->Reset(c->data);
  if (c->link) rgvgm_reset(c->link);
}

void rgvgm_write(RGVgmChip* c, unsigned char port, unsigned char val) {
  if (c->wr) ((DEVFUNC_WRITE_A8D8)c->wr)(c->data,port,val);
}

void rgvgm_write_mem(RGVgmChip* c, unsigned int memSize, unsigned int offset, unsigned int len, const unsigned char* data) {
  if (c->wrMemSize) ((DEVFUNC_WRITE_MEMSIZE)c->wrMemSize)(c->data,memSize);
  if (c->wrMem) ((DEVFUNC_WRITE_BLOCK)c->wrMem)(c->data,offset,len,data);
}

void rgvgm_render(RGVgmChip* c, unsigned int n, int* l, int* r) {
  DEV_SMPL* out[2]={(DEV_SMPL*)l,(DEV_SMPL*)r};
  memset(l,0,n*sizeof(int));
  memset(r,0,n*sizeof(int));
  ((const DEV_DEF*)c->def)->Update(c->data,n,out);
}

// o que o opnintf.c usa do SoundEmu.c do libvgm (o resto do SoundEmu não entra)
extern "C" UINT8 SndEmu_GetDeviceFunc(const DEV_DEF* devDef, UINT8 funcType, UINT8 rwType, UINT16 user, void** retFuncPtr) {
  for (const DEVDEF_RWFUNC* f=devDef->rwFuncs; f && f->funcPtr; f++) {
    if (f->funcType==funcType && f->rwType==rwType && (!user || user==f->user)) {
      *retFuncPtr=f->funcPtr;
      return 0x00;
    }
  }
  return 0xFF;
}
