// Registro Gamer: interface simples do AICA do Dreamcast (yam.c do Highly Theoretical) para o Furnace, sem os tipos do
// emuconfig.h
#ifndef _AICACORE_H
#define _AICACORE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// cria o estado do AICA; ram = 2MB de RAM de som (little-endian, como o ARM7 do Dreamcast vê)
void* aicacore_new(uint8_t* ram);
void aicacore_free(void* st);
void aicacore_reset(void* st, uint8_t* ram);
void aicacore_write(void* st, uint32_t addr, uint16_t val);   // addr = 0..0x7FFC (canal n em n*80h, comuns em 2800h)
uint16_t aicacore_read(void* st, uint32_t addr);
// gera n amostras estéreo de 44100 Hz em out (intercalado E/D); mute = bit por canal calado (64 canais);
// osc (pode ser NULL) recebe a saída de cada canal: osc[canal*n + i]
void aicacore_render(void* st, int16_t* out, uint32_t n, uint64_t mute, int16_t* osc);
void aicacore_dsp(void* st, int on);
#ifdef __cplusplus
}
#endif
#endif
