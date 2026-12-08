// Registro Gamer: interface simples do SCSP do Highly Theoretical (yam.c) para o Furnace
#include <stdlib.h>
#include <string.h>
#include "yam.h"
#include "scspcore.h"

extern uint32 yam_rg_mute;
extern sint16 *yam_rg_osc;
extern uint32 yam_rg_osc_stride;

void* scspcore_new(uint8_t* ram) {
  static int inited=0;
  void* st;
  if (!inited) { yam_init(); inited=1; }
  st=malloc(yam_get_state_size(1));
  scspcore_reset(st,ram);
  return st;
}

void scspcore_free(void* st) {
  free(st);
}

void scspcore_reset(void* st, uint8_t* ram) {
  yam_clear_state(st,1);
  yam_setram(st,(uint32*)ram,0x80000,EMU_ENDIAN_XOR(1)^1,0);
  yam_enable_dry(st,1);
  yam_enable_dsp(st,1);
}

void scspcore_write(void* st, uint32_t addr, uint16_t val) {
  yam_scsp_store_reg(st,addr&0xffe,val,0xffff,NULL);
}

uint16_t scspcore_read(void* st, uint32_t addr) {
  return (uint16_t)yam_scsp_load_reg(st,addr&0xffe,0xffff);
}

void scspcore_render(void* st, int16_t* out, uint32_t n, uint32_t mute, int16_t* osc) {
  uint32 oldMute=yam_rg_mute;
  yam_rg_mute=mute;
  if (osc) memset(osc,0,32*n*sizeof(int16_t));
  yam_rg_osc=osc;
  yam_rg_osc_stride=n;
  yam_beginbuffer(st,out);
  yam_advance(st,n);
  yam_flush(st);
  yam_rg_osc=NULL;
  yam_rg_mute=oldMute;
}

void scspcore_dsp(void* st, int on) {
  yam_enable_dsp(st,on?1:0);
}
