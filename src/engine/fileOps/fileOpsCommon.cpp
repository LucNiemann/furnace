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

#include "fileOpsCommon.h"
#include <chrono>

// RG: conserta .dmf/.fur estragado por FTP em modo texto (achado no Modland): todo 0D seguido de 0A ou de outro 0D sumiu.
// Só roda quando a descompressão falhou. Devolve o arquivo com os 0D de volta (new[]) ou NULL; quem decide é o adler32 do zlib.
struct RGConserto { unsigned int tam, adler; int pos[6]; };
static const RGConserto rgConsertos[]={ // arquivos do Modland que perderam mais de um byte (posições no arquivo estragado)
  {223719,0xa38197b1,{41729,119171,134490,148953,208657,0}},
  {78059,0xd7283d5e,{73502,0,0,0,0,0}},
  {209881,0x66cac75d,{198,36628,161414,185084,0,0}},
  {77644,0xbca46abd,{3975,3976,17501,0,0,0}},
};

static bool rgTestaZlib(z_stream* zl, unsigned char* lixo) {
  int r=Z_OK;
  while (r==Z_OK) {
    zl->next_out=lixo;
    zl->avail_out=65536;
    r=inflate(zl,Z_NO_FLUSH);
  }
  return r==Z_STREAM_END;
}

static unsigned char* rgConserta(const unsigned char* f, size_t slen, size_t& novo) {
  if (slen<64 || slen>(16<<20) || f[0]!=0x78 || ((f[0]<<8)|f[1])%31!=0) return NULL;
  for (size_t i=0; i+1<slen; i++) {
    if (f[i]==13 && (f[i+1]==10 || f[i+1]==13)) return NULL; // não passou pelo modo texto
  }
  std::vector<size_t> onde;
  unsigned int adler=((unsigned int)f[slen-4]<<24)|(f[slen-3]<<16)|(f[slen-2]<<8)|f[slen-1];
  for (const RGConserto& c: rgConsertos) {
    if (c.tam!=slen || c.adler!=adler) continue;
    for (int p: c.pos) if (p>0) onde.push_back(p);
  }
  if (onde.empty()) {
    // um byte só: guarda o estado antes de cada 0A/0D e tenta seguir com o 0D de volta
    unsigned char* lixo=new unsigned char[65536];
    unsigned char cr=13;
    z_stream zl;
    memset(&zl,0,sizeof(z_stream));
    if (inflateInit(&zl)!=Z_OK) {
      delete[] lixo;
      return NULL;
    }
    auto comeco=std::chrono::steady_clock::now();
    size_t feito=0;
    unsigned char cab[16];
    size_t cabLen=0;
    for (size_t i=2; i<slen; i++) {
      if (f[i]!=10 && f[i]!=13) continue;
      zl.next_in=(Bytef*)&f[feito];
      zl.avail_in=i-feito;
      int r=Z_OK;
      while (r==Z_OK) {
        zl.next_out=lixo;
        zl.avail_out=65536;
        r=inflate(&zl,Z_SYNC_FLUSH);
        for (size_t c=0; cabLen<16 && c<65536-zl.avail_out; c++) {
          cab[cabLen++]=lixo[c];
          if (cabLen==16 && memcmp(cab,DIV_DMF_MAGIC,16)!=0 && memcmp(cab,DIV_FUR_MAGIC,16)!=0) r=Z_DATA_ERROR;
        }
        if (r==Z_OK && zl.avail_in==0 && zl.avail_out>0) break;
      }
      if (r!=Z_OK && r!=Z_BUF_ERROR) break; // daqui para a frente já está estragado
      feito=i;
      z_stream t;
      if (inflateCopy(&t,&zl)!=Z_OK) break;
      t.next_in=&cr;
      t.avail_in=1;
      t.next_out=lixo;
      t.avail_out=65536;
      r=inflate(&t,Z_NO_FLUSH);
      bool achou=false;
      if (r==Z_OK || r==Z_BUF_ERROR) {
        t.next_in=(Bytef*)&f[i];
        t.avail_in=slen-i;
        achou=rgTestaZlib(&t,lixo);
      }
      inflateEnd(&t);
      if (achou) {
        onde.push_back(i);
        break;
      }
      if (std::chrono::steady_clock::now()-comeco>std::chrono::seconds(8)) break;
    }
    inflateEnd(&zl);
    delete[] lixo;
  }
  if (onde.empty()) return NULL;
  novo=slen+onde.size();
  unsigned char* s=new unsigned char[novo];
  size_t j=0, k=0;
  for (size_t i=0; i<slen; i++) {
    while (k<onde.size() && onde[k]==i) {
      s[j++]=13;
      k++;
    }
    s[j++]=f[i];
  }
  logI("RG: arquivo estragado por FTP em modo texto, consertado (%d byte(s))",(int)onde.size());
  return s;
}

bool DivEngine::load(unsigned char* f, size_t slen, const char* nameHint) {
  unsigned char* file;
  size_t len;
  if (slen<21) {
    logE("too small!");
    lastError=_("file is too small");
    delete[] f;
    return false;
  }

  if (!systemsRegistered) registerSystems();

  // step 0: get extension of file
  String extS;
  if (nameHint!=NULL) {
    const char* ext=strrchr(nameHint,'.');
    if (ext!=NULL) {
      for (; *ext; ext++) {
        char i=*ext;
        if (i>='A' && i<='Z') {
          i+='a'-'A';
        }
        extS+=i;
      }
    }
  }

  // step 1: try loading as a zlib-compressed file
  logD("trying zlib...");
  bool rgTentou=false; // RG: ver rgConserta
rgDeNovo:
  try {
    z_stream zl;
    memset(&zl,0,sizeof(z_stream));

    zl.avail_in=slen;
    zl.next_in=(Bytef*)f;
    zl.zalloc=NULL;
    zl.zfree=NULL;
    zl.opaque=NULL;

    int nextErr;
    nextErr=inflateInit(&zl);
    if (nextErr!=Z_OK) {
      if (zl.msg==NULL) {
        logD("zlib error: unknown! %d",nextErr);
      } else {
        logD("zlib error: %s",zl.msg);
      }
      inflateEnd(&zl);
      lastError=_("not a .dmf/.fur song");
      throw NotZlibException(0);
    }

    std::vector<InflateBlock*> blocks;
    while (true) {
      InflateBlock* ib=new InflateBlock(DIV_READ_SIZE);
      zl.next_out=ib->buf;
      zl.avail_out=ib->len;

      nextErr=inflate(&zl,Z_SYNC_FLUSH);
      if (nextErr!=Z_OK && nextErr!=Z_STREAM_END) {
        if (zl.msg==NULL) {
          logD("zlib error: unknown error! %d",nextErr);
          lastError=_("unknown decompression error");
        } else {
          logD("zlib inflate: %s",zl.msg);
          lastError=fmt::sprintf(_("decompression error: %s"),zl.msg);
        }
        for (InflateBlock* i: blocks) delete i;
        blocks.clear();
        delete ib;
        inflateEnd(&zl);
        throw NotZlibException(0);
      }
      ib->blockSize=ib->len-zl.avail_out;
      blocks.push_back(ib);
      if (nextErr==Z_STREAM_END) {
        break;
      }
    }
    nextErr=inflateEnd(&zl);
    if (nextErr!=Z_OK) {
      if (zl.msg==NULL) {
        logD("zlib end error: unknown error! %d",nextErr);
        lastError=_("unknown decompression finish error");
      } else {
        logD("zlib end: %s",zl.msg);
        lastError=fmt::sprintf(_("decompression finish error: %s"),zl.msg);
      }
      for (InflateBlock* i: blocks) delete i;
      blocks.clear();
      throw NotZlibException(0);
    }

    size_t finalSize=0;
    size_t curSeek=0;
    for (InflateBlock* i: blocks) {
      finalSize+=i->blockSize;
    }
    if (finalSize<1) {
      logD("compressed too small!");
      lastError=_("file too small");
      for (InflateBlock* i: blocks) delete i;
      blocks.clear();
      throw NotZlibException(0);
    }
    file=new unsigned char[finalSize];
    for (InflateBlock* i: blocks) {
      memcpy(&file[curSeek],i->buf,i->blockSize);
      curSeek+=i->blockSize;
      delete i;
    }
    blocks.clear();
    len=finalSize;
    delete[] f;
  } catch (NotZlibException& e) {
    if (!rgTentou) {
      rgTentou=true;
      size_t novo=0;
      unsigned char* certo=rgConserta(f,slen,novo);
      if (certo!=NULL) {
        delete[] f;
        f=certo;
        slen=novo;
        lastError="";
        goto rgDeNovo;
      }
    }
    logD("not zlib. loading as raw...");
    file=f;
    len=slen;
  }

  // step 2: try loading as .fur, .dmf, or another magic-ful format
  if (memcmp(file,DIV_DMF_MAGIC,16)==0) {
    return loadDMF(file,len); 
  } else if (memcmp(file,DIV_FTM_MAGIC,18)==0) {
    return loadFTM(file,len,(extS==".dnm"),false,(extS==".eft"));
  } else if (memcmp(file,DIV_DNM_MAGIC,21)==0) {
    return loadFTM(file,len,true,true,false);
  } else if (memcmp(file,DIV_FUR_MAGIC,16)==0) {
    return loadFur(file,len);
  } else if (memcmp(file,DIV_FUR_MAGIC_DS0,16)==0) {
    return loadFur(file,len,DIV_FUR_VARIANT_B);
  } else if (memcmp(file,DIV_FC13_MAGIC,4)==0 || memcmp(file,DIV_FC14_MAGIC,4)==0) {
    return loadFC(file,len);
  } else if (memcmp(file,DIV_TFM_MAGIC,8)==0) {
    return loadTFMv2(file,len);
  } else if (rgEhSnooze(file,len)) {
    // RG: SnoozeTracker
    return loadSnooze(file,len);
  } else if (len>=16 && memcmp(file,"BambooTrackerMod",16)==0) {
    // RG: BambooTracker
    return loadBTM(file,len);
  } else if (len>=16 && memcmp(file,"VGEfmtV",7)==0) {
    // RG: VGM Music Maker
    return loadVGE(file,len);
  } else if (memcmp(file,DIV_IT_MAGIC,4)==0) {
    return loadIT(file,len);
  } else if (memcmp(file,DIV_MIDI_MAGIC,4)==0) {
    return loadMIDI(file,len);
  } else if (len>=48) {
    if (memcmp(&file[0x2c],DIV_S3M_MAGIC,4)==0) {
      return loadS3M(file,len);
    } else if (memcmp(file,DIV_XM_MAGIC,17)==0) {
      return loadXM(file,len);
    }
  }

  // step 3: try loading as .mod or TFEv1 (if the file extension matches)
  if (extS==".tfe") {
    return loadTFMv1(file,len);
  } else if (loadMod(file,len)) {
    delete[] f;
    return true;
  }
  
  // step 4: not a valid file
  logE("not a valid module!");
  lastError=_("not a compatible song");
  if (len>64 && file[0]==0x78 && ((file[0]<<8)|file[1])%31==0 && (extS==".dmf" || extS==".fur")) lastError=_("the file is damaged");
  delete[] file;
  return false;
}
