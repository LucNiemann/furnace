#ifndef _RG_VGM_LIGHT_H
#define _RG_VGM_LIGHT_H
#include "safeWriter.h"

// Registro Gamer: troca as escritas de DAC amostra por amostra por data streams com os trechos repetidos guardados uma vez.
// Devolve o mesmo writer quando não há o que fazer (senão, apaga o antigo e devolve outro).
SafeWriter* rgLightenVGM(SafeWriter* w);
// comprime em gzip (.vgz)
SafeWriter* rgGzip(SafeWriter* w);

#endif
