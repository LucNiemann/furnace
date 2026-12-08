// Registro Gamer: interface simples do SCSP do Highly Theoretical (yam.c) para o Furnace, sem os tipos do emuconfig.h
#ifndef _SCSPCORE_H
#define _SCSPCORE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// cria o estado do SCSP; ram = 512KB em palavras de 16 bits na ordem da máquina (o byte do 68000 no endereço a fica em a^1
// numa máquina little-endian)
void* scspcore_new(uint8_t* ram);
void scspcore_free(void* st);
void scspcore_reset(void* st, uint8_t* ram);
void scspcore_write(void* st, uint32_t addr, uint16_t val);   // addr = 0..0xFFE (registradores a partir de $100000)
uint16_t scspcore_read(void* st, uint32_t addr);
// gera n amostras estéreo de 44100 Hz em out (intercalado E/D); mute = bit por canal calado;
// osc (pode ser NULL) recebe a saída de cada canal: osc[canal*n + i]
void scspcore_render(void* st, int16_t* out, uint32_t n, uint32_t mute, int16_t* osc);
void scspcore_dsp(void* st, int on);
#ifdef __cplusplus
}
#endif
#endif
