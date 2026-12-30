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

#ifndef _EXPORT_H
#define _EXPORT_H

#include "song.h"
#include <initializer_list>
#include "../pch.h"

class DivEngine;

enum DivROMExportOptions {
  DIV_ROM_ABSTRACT=0,
  DIV_ROM_AMIGA_VALIDATION,
  DIV_ROM_ZSM,
  DIV_ROM_TIUNA,
  DIV_ROM_SAP_R,
  DIV_ROM_IPOD,
  DIV_ROM_GRUB,
  // Registro Gamer
  DIV_ROM_NSF,
  DIV_ROM_SPC,
  DIV_ROM_PSF,
  DIV_ROM_GBS,
  DIV_ROM_SID,
  DIV_ROM_SNSF,
  DIV_ROM_HES,
  DIV_ROM_KSS,
  DIV_ROM_AY,
  DIV_ROM_MOD,
  DIV_ROM_S3M,
  DIV_ROM_XM,
  DIV_ROM_IT,
  DIV_ROM_MPTM,
  DIV_ROM_GSF,
  DIV_ROM_2SF,
  DIV_ROM_MIDI, // RG: arquivo MIDI (qualquer música)
  DIV_ROM_SSF, // RG: Sega Saturn
  DIV_ROM_DSF, // RG: Sega Dreamcast
  DIV_ROM_WSR, // RG: WonderSwan
  DIV_ROM_SMAF, // RG: Yamaha YMU759 (MA-2)
  DIV_ROM_PRG, // RG: VIC-20, PET, Plus/4
  DIV_ROM_PV1000, // RG: Casio PV-1000 cartridge
  DIV_ROM_ENTERPRISE, // RG: Enterprise EXOS program
  DIV_ROM_SV, // RG: Watara Supervision ROM
  DIV_ROM_XGM, // RG: Mega Drive, driver XGM (SGDK)
  DIV_ROM_MSDK, // RG: Mega Drive, MegaSampleDK

  DIV_ROM_MAX
};

struct DivROMExportOutput {
  String name;
  SafeWriter* data;
  
  DivROMExportOutput(String n, SafeWriter* d):
    name(n),
    data(d) {}
  DivROMExportOutput():
    name(""),
    data(NULL) {}
};

struct DivROMExportProgress {
  String name;
  float amount;
};

class DivROMExport {
  protected:
    DivConfig conf;
    std::vector<DivROMExportOutput> output;
    void logAppend(String what);
  public:
    std::vector<String> exportLog;
    std::mutex logLock;

    void setConf(DivConfig& c);
    virtual bool go(DivEngine* eng);
    virtual void abort();
    virtual void wait();
    std::vector<DivROMExportOutput>& getResult();
    virtual bool hasFailed();
    virtual bool isRunning();
    virtual DivROMExportProgress getProgress(int index=0);
    virtual ~DivROMExport() {}
};

#define logAppendf(...) logAppend(fmt::sprintf(__VA_ARGS__))

enum DivROMExportReqPolicy {
  // exactly these chips.
  DIV_REQPOL_EXACT=0,
  // specified chips must be present but any amount of them is acceptable.
  DIV_REQPOL_ANY,
  // at least one of the specified chips.
  DIV_REQPOL_LAX
};

struct DivROMExportDef {
  const char* name;
  const char* author;
  const char* description;
  const char* fileType;
  const char* fileExt;
  std::vector<DivSystem> requisites;
  bool multiOutput;
  DivROMExportReqPolicy requisitePolicy;

  DivROMExportDef(const char* n, const char* a, const char* d, const char* ft, const char* fe, std::initializer_list<DivSystem> req, bool multiOut, DivROMExportReqPolicy reqPolicy):
    name(n),
    author(a),
    description(d),
    fileType(ft),
    fileExt(fe),
    multiOutput(multiOut),
    requisitePolicy(reqPolicy) {
    requisites=req;
  }
};

#endif
