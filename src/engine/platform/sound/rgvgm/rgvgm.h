// Registro Gamer: núcleos de emulação do libvgm (os mesmos do Chiptune Player) dentro do Furnace.
// Um chip do libvgm rodando na taxa nativa dele; o Furnace escreve registradores e pede amostras.
#ifndef _RGVGM_H
#define _RGVGM_H

#include <stdint.h>

struct RGVgmChip {
  void* data;           // DEV_DATA* do libvgm
  const void* def;      // DEV_DEF*
  void* wr;             // escrita de registrador (endereço 8 bits, dado 8 bits)
  void* wrMem;          // escrita de bloco de memória (ROM/RAM de samples)
  void* wrMemSize;
  unsigned int rate;    // taxa de amostragem nativa
  int linkCount;
  RGVgmChip* link;      // chip ligado (o SSG dos OPN)
  RGVgmChip(): data(0), def(0), wr(0), wrMem(0), wrMemSize(0), rate(0), linkCount(0), link(0) {}
};

// tipos de chip (DEVID do libvgm)
enum {
  RGVGM_SN76496=0x00, RGVGM_YM2612=0x02, RGVGM_YM2151=0x03, RGVGM_SEGAPCM=0x04, RGVGM_YM2203=0x06,
  RGVGM_YM2608=0x07, RGVGM_YM2610=0x08, RGVGM_AY8910=0x12, RGVGM_OKIM6295=0x18
};

// liga o chip; devuelve false se não deu. flags: as do cabeçalho do VGM (tipo do AY etc.)
bool rgvgm_start(RGVgmChip* c, int devID, unsigned int clock, unsigned char flags=0);
void rgvgm_stop(RGVgmChip* c);
void rgvgm_reset(RGVgmChip* c);
// escreve no chip: porta = endereço do libvgm (0 = endereço, 1 = dado, 2/3 = segundo banco)
void rgvgm_write(RGVgmChip* c, unsigned char port, unsigned char val);
void rgvgm_write_mem(RGVgmChip* c, unsigned int memSize, unsigned int offset, unsigned int len, const unsigned char* data);
// gera n amostras (estéreo, 32 bits) na taxa nativa; o chip ligado (SSG) soma na mesma saída se tiver a mesma taxa
void rgvgm_render(RGVgmChip* c, unsigned int n, int* l, int* r);

#endif
