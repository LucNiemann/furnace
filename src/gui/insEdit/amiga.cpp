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

#include "insEditCommon.h"

// Registro Gamer: envelope ADSR do SPU do PlayStation (macros EX1 = ADSR1 e EX2 = ADSR2, um valor só) desenhado como
// o chip faz (psx-spx "SPU Envelope"): taxa de 7 bits = deslocamento (bits 6-2) e passo (bits 1-0)
static int psxEnvStep(int level, int rate, bool decrease, bool expo, int& counter) {
  int shift=rate>>2;
  int step=decrease?(-8+(rate&3)):(7-(rate&3));
  int cycles=1<<(shift>11?shift-11:0);
  step<<=(shift<11?11-shift:0);
  if (expo && !decrease && level>0x6000) cycles*=4;
  if (expo && decrease) step=(step*level)>>15;
  if (++counter<cycles) return level;
  counter=0;
  level+=step;
  if (level<0) level=0;
  if (level>0x7fff) level=0x7fff;
  return level;
}

static void psxEnvCurve(unsigned short a1, unsigned short a2, float* out, int n, int relAt) {
  int level=0, phase=0, counter=0;
  int sl=((a1&15)+1)*0x800;
  int samples=44100*2/n;
  for (int i=0; i<n; i++) {
    for (int k=0; k<samples; k++) {
      if (i*samples+k>=relAt*samples && phase<3) { phase=3; counter=0; }
      switch (phase) {
        case 0:
          level=psxEnvStep(level,(a1>>8)&0x7f,false,a1&0x8000,counter);
          if (level>=0x7fff) { phase=1; counter=0; }
          break;
        case 1:
          level=psxEnvStep(level,((a1>>4)&15)<<2,true,true,counter);
          if (level<=sl) { phase=2; counter=0; }
          break;
        case 2:
          level=psxEnvStep(level,(a2>>6)&0x7f,a2&0x4000,a2&0x8000,counter);
          break;
        default:
          level=psxEnvStep(level,(a2&31)<<2,true,a2&0x20,counter);
          break;
      }
    }
    out[i]=(float)level/32767.0f;
  }
}

static bool songHasPSX(DivEngine* e) {
  for (int i=0; i<e->song.systemLen; i++) {
    if (e->song.system[i]==DIV_SYSTEM_PSX) return true;
  }
  return false;
}

void FurnaceGUI::insEditPSX(DivInstrument* ins) {
  DivInstrumentMacro& m1=ins->std.ex1Macro;
  DivInstrumentMacro& m2=ins->std.ex2Macro;
  DivInstrumentMacro& m3=ins->std.ex3Macro;
  bool own=(m1.len>0 || m2.len>0);
  if (ImGui::Checkbox(_("Custom envelope (ADSR)"),&own)) {
    if (own) {
      m1.len=1; m1.val[0]=0x000f;
      m2.len=1; m2.val[0]=0x1fc8;
    } else {
      m1.len=0;
      m2.len=0;
    }
    PARAMETER;
  }
  if (!own) {
    ImGui::TextWrapped(_("without a custom envelope the note uses the chip's default (fast attack, full sustain, short release)."));
  } else {
    unsigned short a1=(m1.len>0)?(m1.val[0]&0xffff):0x000f;
    unsigned short a2=(m2.len>0)?(m2.val[0]&0xffff):0x1fc8;
    int atkExp=(a1>>15)&1, atkRate=(a1>>8)&0x7f, dec=(a1>>4)&15, sl=a1&15;
    int susExp=(a2>>15)&1, susDec=(a2>>14)&1, susRate=(a2>>6)&0x7f, relExp=(a2>>5)&1, rel=a2&31;
    bool changed=false;
    ImVec2 sliderSize=ImVec2(20.0f*dpiScale,128.0*dpiScale);
    if (ImGui::BeginTable("PSXEnvParams",6,ImGuiTableFlags_NoHostExtendX)) {
      for (int i=0; i<5; i++) ImGui::TableSetupColumn("c",ImGuiTableColumnFlags_WidthFixed,sliderSize.x);
      ImGui::TableSetupColumn("env",ImGuiTableColumnFlags_WidthStretch);
      ImGui::TableNextRow();
      const char* heads[5]={"A","D","SL","S","R"};
      for (int i=0; i<5; i++) {
        ImGui::TableNextColumn();
        CENTER_TEXT(heads[i]);
        ImGui::TextUnformatted(heads[i]);
      }
      ImGui::TableNextColumn();
      CENTER_TEXT(_("Envelope"));
      ImGui::TextUnformatted(_("Envelope"));
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      if (CWVSliderInt("##PSXAtk",sliderSize,&atkRate,0,127)) changed=true;
      if (ImGui::IsItemHovered()) ImGui::SetTooltip(_("attack rate (0: fastest, 127: slowest)"));
      ImGui::TableNextColumn();
      if (CWVSliderInt("##PSXDec",sliderSize,&dec,0,15)) changed=true;
      if (ImGui::IsItemHovered()) ImGui::SetTooltip(_("decay rate (0: fastest)"));
      ImGui::TableNextColumn();
      if (CWVSliderInt("##PSXSL",sliderSize,&sl,0,15)) changed=true;
      if (ImGui::IsItemHovered()) ImGui::SetTooltip(_("sustain level (15: full)"));
      ImGui::TableNextColumn();
      if (CWVSliderInt("##PSXSus",sliderSize,&susRate,0,127)) changed=true;
      if (ImGui::IsItemHovered()) ImGui::SetTooltip(_("sustain rate (127: stays still)"));
      ImGui::TableNextColumn();
      if (CWVSliderInt("##PSXRel",sliderSize,&rel,0,31)) changed=true;
      if (ImGui::IsItemHovered()) ImGui::SetTooltip(_("release rate (0: fastest, 31: slowest)"));
      ImGui::TableNextColumn();
      // curva: nota segurada por 1,2 s e solta
      float curve[160];
      psxEnvCurve(a1,a2,curve,160,96);
      ImVec2 sz=ImVec2(ImGui::GetContentRegionAvail().x,sliderSize.y);
      ImVec2 p0=ImGui::GetCursorScreenPos();
      ImDrawList* dl=ImGui::GetWindowDrawList();
      ImU32 col=ImGui::GetColorU32(uiColors[GUI_COLOR_FM_ENVELOPE]);
      ImU32 colR=ImGui::GetColorU32(uiColors[GUI_COLOR_FM_ENVELOPE_RELEASE]);
      dl->AddRect(p0,ImVec2(p0.x+sz.x,p0.y+sz.y),ImGui::GetColorU32(ImGuiCol_Border));
      for (int i=1; i<160; i++) {
        ImVec2 a(p0.x+sz.x*(i-1)/159.0f,p0.y+sz.y*(1.0f-curve[i-1]));
        ImVec2 b(p0.x+sz.x*i/159.0f,p0.y+sz.y*(1.0f-curve[i]));
        addAALine(dl,a,b,i>=96?colR:col,2.0f*dpiScale);
      }
      float xr=p0.x+sz.x*96/159.0f;
      dl->AddLine(ImVec2(xr,p0.y),ImVec2(xr,p0.y+sz.y),ImGui::GetColorU32(ImGuiCol_TextDisabled));
      ImGui::Dummy(sz);
      ImGui::EndTable();
    }
    const char* linExp[2]={_("linear"),_("exponential")};
    ImGui::AlignTextToFramePadding();
    ImGui::Text(_("Attack:"));
    ImGui::SameLine();
    if (ImGui::RadioButton(_("linear##PSXA0"),atkExp==0)) { atkExp=0; changed=true; }
    ImGui::SameLine();
    if (ImGui::RadioButton(_("exponential##PSXA1"),atkExp==1)) { atkExp=1; changed=true; }
    ImGui::AlignTextToFramePadding();
    ImGui::Text(_("Sustain:"));
    ImGui::SameLine();
    if (ImGui::RadioButton(_("decreasing##PSXS0"),susDec==1)) { susDec=1; changed=true; }
    ImGui::SameLine();
    if (ImGui::RadioButton(_("increasing##PSXS1"),susDec==0)) { susDec=0; changed=true; }
    ImGui::SameLine();
    if (ImGui::Button(susExp?linExp[1]:linExp[0])) { susExp^=1; changed=true; }
    ImGui::AlignTextToFramePadding();
    ImGui::Text(_("Release:"));
    ImGui::SameLine();
    if (ImGui::RadioButton(_("linear##PSXR0"),relExp==0)) { relExp=0; changed=true; }
    ImGui::SameLine();
    if (ImGui::RadioButton(_("exponential##PSXR1"),relExp==1)) { relExp=1; changed=true; }
    ImGui::TextDisabled("ADSR1 %.4X  ADSR2 %.4X",a1,a2);
    if (changed) {
      m1.len=1; m1.val[0]=(atkExp<<15)|(atkRate<<8)|(dec<<4)|sl;
      m2.len=1; m2.val[0]=(susExp<<15)|(susDec<<14)|(susRate<<6)|(relExp<<5)|rel;
      PARAMETER;
    }
  }
  ImGui::Separator();
  ImGui::Text(_("Reverb:"));
  int rv=(m3.len==0)?0:((m3.val[0]&1)?1:2);
  ImGui::SameLine();
  if (ImGui::RadioButton(_("channel decides (12xx)"),rv==0)) { m3.len=0; PARAMETER; }
  ImGui::SameLine();
  if (ImGui::RadioButton(_("on##PSXRv1"),rv==1)) { m3.len=1; m3.val[0]=1; PARAMETER; }
  ImGui::SameLine();
  if (ImGui::RadioButton(_("off##PSXRv0"),rv==2)) { m3.len=1; m3.val[0]=0; PARAMETER; }
}

static bool songHasSCSP(DivEngine* e) {
  for (int i=0; i<e->song.systemLen; i++) {
    if (e->song.system[i]==DIV_SYSTEM_SCSP || e->song.system[i]==DIV_SYSTEM_AICA) return true;   // (o AICA do Dreamcast tem o mesmo envelope)
  }
  return false;
}

// Registro Gamer: envelope do SCSP do Saturn (macros EX1 = registrador +8, EX2 = +A)
void FurnaceGUI::insEditSCSP(DivInstrument* ins) {
  DivInstrumentMacro& m1=ins->std.ex1Macro;
  DivInstrumentMacro& m2=ins->std.ex2Macro;
  bool own=(m1.len>0 || m2.len>0);
  if (ImGui::Checkbox(_("Custom envelope##SCSPEnv"),&own)) {
    if (own) {
      m1.len=1; m1.val[0]=0x001f;
      m2.len=1; m2.val[0]=0x3c0e;
    } else {
      m1.len=0;
      m2.len=0;
    }
    PARAMETER;
  }
  if (!own) {
    ImGui::TextWrapped(_("without a custom envelope the note uses the chip's default (instant attack, no decay, short release)."));
    return;
  }
  unsigned short e1=(m1.len>0)?(m1.val[0]&0xffff):0x001f;
  unsigned short e2=(m2.len>0)?(m2.val[0]&0x7fff):0x3c0e;
  int ar=e1&31, d1r=(e1>>6)&31, d2r=(e1>>11)&31, hold=(e1>>5)&1;
  int rr=e2&31, dl=(e2>>5)&31, krs=(e2>>10)&15, lnk=(e2>>14)&1;
  bool changed=false;
  ImVec2 sliderSize=ImVec2(20.0f*dpiScale,128.0*dpiScale);
  if (ImGui::BeginTable("SCSPEnvParams",6,ImGuiTableFlags_NoHostExtendX)) {
    for (int i=0; i<6; i++) ImGui::TableSetupColumn("c",ImGuiTableColumnFlags_WidthFixed,sliderSize.x*1.5f);
    ImGui::TableNextRow();
    const char* heads[6]={"AR","D1R","DL","D2R","RR","KRS"};
    for (int i=0; i<6; i++) {
      ImGui::TableNextColumn();
      CENTER_TEXT(heads[i]);
      ImGui::TextUnformatted(heads[i]);
    }
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    if (CWVSliderInt("##SCSPAR",sliderSize,&ar,0,31)) changed=true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(_("attack rate (31: fastest)"));
    ImGui::TableNextColumn();
    if (CWVSliderInt("##SCSPD1R",sliderSize,&d1r,0,31)) changed=true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(_("decay rate (0: none)"));
    ImGui::TableNextColumn();
    if (CWVSliderInt("##SCSPDL",sliderSize,&dl,0,31)) changed=true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(_("decay level: where the decay stops (0: top)"));
    ImGui::TableNextColumn();
    if (CWVSliderInt("##SCSPD2R",sliderSize,&d2r,0,31)) changed=true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(_("sustain rate (0: stays still)"));
    ImGui::TableNextColumn();
    if (CWVSliderInt("##SCSPRR",sliderSize,&rr,0,31)) changed=true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(_("release rate (31: fastest)"));
    ImGui::TableNextColumn();
    if (CWVSliderInt("##SCSPKRS",sliderSize,&krs,0,15)) changed=true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(_("key rate scaling (15: off)"));
    ImGui::EndTable();
  }
  bool bHold=hold, bLnk=lnk;
  if (ImGui::Checkbox(_("Hold at the top (EGHOLD)"),&bHold)) { hold=bHold; changed=true; }
  if (ImGui::Checkbox(_("Decay starts at the loop start (LPSLNK)"),&bLnk)) { lnk=bLnk; changed=true; }
  ImGui::TextDisabled("+8: %.4X  +A: %.4X",e1,e2);
  if (changed) {
    m1.len=1; m1.val[0]=(d2r<<11)|(d1r<<6)|(hold<<5)|ar;
    m2.len=1; m2.val[0]=(lnk<<14)|(krs<<10)|(dl<<5)|rr;
    PARAMETER;
  }
}

void FurnaceGUI::insEditGenericSample(DivInstrument* ins) {
  std::vector<FurnaceGUIMacroDesc> macroList;

  insTabSample(ins);

  if (songHasPSX(e) && ImGui::BeginTabItem("PlayStation")) {
    insEditPSX(ins);
    ImGui::EndTabItem();
  }

  bool soDreamcast=true;
  for (int i=0; i<e->song.systemLen; i++) if (e->song.system[i]==DIV_SYSTEM_SCSP) soDreamcast=false;
  if (songHasSCSP(e) && ImGui::BeginTabItem(soDreamcast?"Dreamcast":"Saturn")) {
    insEditSCSP(ins);
    ImGui::EndTabItem();
  }

  if (ins->amiga.useWave) {
    insTabWavetable(ins);
  }

  if (ImGui::BeginTabItem(_("Macros"))) {
    // macros go here...
    macroList.push_back(FurnaceGUIMacroDesc(_("Volume"),&ins->std.volMacro,0,64,160,uiColors[GUI_COLOR_MACRO_VOLUME]));
    macroList.push_back(FurnaceGUIMacroDesc(_("Arpeggio"),&ins->std.arpMacro,-120,120,160,uiColors[GUI_COLOR_MACRO_PITCH],true,NULL,macroHoverNote,false,NULL,true,ins->std.arpMacro.val));
    macroList.push_back(FurnaceGUIMacroDesc(_("Waveform"),&ins->std.waveMacro,0,MACRO_WAVE_COUNT,160,uiColors[GUI_COLOR_MACRO_WAVE],false,NULL,NULL,false,NULL));
    if (ins->std.panLMacro.mode) {
      macroList.push_back(FurnaceGUIMacroDesc(_("Panning"),&ins->std.panLMacro,-16,16,63,uiColors[GUI_COLOR_MACRO_OTHER],false,macroQSoundMode));
      macroList.push_back(FurnaceGUIMacroDesc(_("Surround"),&ins->std.panRMacro,0,1,32,uiColors[GUI_COLOR_MACRO_OTHER],false,NULL,NULL,true));
    } else {
      macroList.push_back(FurnaceGUIMacroDesc(_("Panning (left)"),&ins->std.panLMacro,0,127,158,uiColors[GUI_COLOR_MACRO_OTHER],false,macroQSoundMode));
      macroList.push_back(FurnaceGUIMacroDesc(_("Panning (right)"),&ins->std.panRMacro,0,127,158,uiColors[GUI_COLOR_MACRO_OTHER]));
    }
    macroList.push_back(FurnaceGUIMacroDesc(_("Pitch"),&ins->std.pitchMacro,-2048,2047,160,uiColors[GUI_COLOR_MACRO_PITCH],true,macroRelativeMode));
    macroList.push_back(FurnaceGUIMacroDesc(_("Phase Reset"),&ins->std.phaseResetMacro,0,1,32,uiColors[GUI_COLOR_MACRO_OTHER],false,NULL,NULL,true));

    drawMacros(macroList,macroEditStateMacros,ins);
    ImGui::EndTabItem();
  }
}
