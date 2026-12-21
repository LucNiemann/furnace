// Registro Gamer: interface simples do AICA do Dreamcast (yam.c do Highly Theoretical, versão 2 do chip) para o Furnace
#include <stdlib.h>
#include <string.h>
#include "yam.h"
#include "aicacore.h"

#define AICA_RAM 0x200000

extern uint64 yam_rg_mute;
extern sint16 *yam_rg_osc;
extern uint32 yam_rg_osc_stride;

void* aicacore_new(uint8_t* ram) {
  static int inited=0;
  void* st;
  if (!inited) { yam_init(); inited=1; }
  st=malloc(yam_get_state_size(2));
  aicacore_reset(st,ram);
  return st;
}

void aicacore_free(void* st) {
  free(st);
}

void aicacore_reset(void* st, uint8_t* ram) {
  yam_clear_state(st,2);
  yam_setram(st,(uint32*)ram,AICA_RAM,EMU_ENDIAN_XOR(3),EMU_ENDIAN_XOR(2));
  yam_enable_dry(st,1);
  yam_enable_dsp(st,1);
}

void aicacore_write(void* st, uint32_t addr, uint16_t val) {
  yam_aica_store_reg(st,addr&0xfffc,val,0xffff,NULL);
}

uint16_t aicacore_read(void* st, uint32_t addr) {
  return (uint16_t)yam_aica_load_reg(st,addr&0xfffc,0xffff);
}

void aicacore_render(void* st, int16_t* out, uint32_t n, uint64_t mute, int16_t* osc) {
  uint64 oldMute=yam_rg_mute;
  yam_rg_mute=mute;
  if (osc) memset(osc,0,64*n*sizeof(int16_t));
  yam_rg_osc=osc;
  yam_rg_osc_stride=n;
  yam_beginbuffer(st,out);
  yam_advance(st,n);
  yam_flush(st);
  yam_rg_osc=NULL;
  yam_rg_mute=oldMute;
}

void aicacore_dsp(void* st, int on) {
  yam_enable_dsp(st,on?1:0);
}
