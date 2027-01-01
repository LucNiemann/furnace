/**
 * Furnace Tracker - multi-system chiptune tracker
 * Copyright (C) 2021-2025 tildearrow and contributors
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

// Registro Gamer: piano roll para o padrão do canal do cursor.
// Peça separada: só lê e escreve as colunas de nota, instrumento e volume do padrão, sempre com o
// desfazer normal do Tracker. Nada fica guardado aqui; fechar a janela (ou tirar este arquivo)
// deixa o Tracker como era.
//
// Canal de chip = uma nota por vez (monofônico): uma nota nova numa linha que outra nota ocupa
// corta a anterior, e clicar no começo de uma nota troca a altura dela (não empilha notas).
// Fim da nota = OFF no padrão (ou a próxima nota).

#include "gui.h"
#include "guiConst.h"
#include <fmt/printf.h>
#include "imgui_internal.h"
#include <math.h>
#include <vector>
#include <set>
#include <algorithm>

#define PR_ROWS DIV_MAX_ROWS
#define PR_NOTES 180

struct RGPRNote {
  int start, end, note, ins, vol;
  bool offAtEnd;
};

// cópia de trabalho das colunas nota/instrumento/volume de um padrão
struct RGPRCols {
  short v[PR_ROWS][3];
  int len;
};

static void prRead(DivPattern* p, int len, RGPRCols& c) {
  c.len=len;
  for (int r=0; r<len; r++) {
    c.v[r][0]=p->newData[r][DIV_PAT_NOTE];
    c.v[r][1]=p->newData[r][DIV_PAT_INS];
    c.v[r][2]=p->newData[r][DIV_PAT_VOL];
  }
}

static void prWrite(DivPattern* p, const RGPRCols& c) {
  for (int r=0; r<c.len; r++) {
    p->newData[r][DIV_PAT_NOTE]=c.v[r][0];
    p->newData[r][DIV_PAT_INS]=c.v[r][1];
    p->newData[r][DIV_PAT_VOL]=c.v[r][2];
  }
}

static inline bool prIsNote(short n) {
  return n>=0 && n<PR_NOTES;
}
static inline bool prIsStop(short n) {
  return n==DIV_NOTE_OFF || n==DIV_NOTE_REL || n==DIV_MACRO_REL;
}

// notas do padrão: cada nota vai até a próxima nota ou OFF (ou o fim do padrão)
static void prCollect(const RGPRCols& c, std::vector<RGPRNote>& out) {
  out.clear();
  for (int r=0; r<c.len; r++) {
    if (!prIsNote(c.v[r][0])) continue;
    RGPRNote n;
    n.start=r;
    n.note=c.v[r][0];
    n.ins=c.v[r][1];
    n.vol=c.v[r][2];
    n.end=c.len;
    n.offAtEnd=false;
    for (int k=r+1; k<c.len; k++) {
      if (c.v[k][0]!=-1) {
        n.end=k;
        n.offAtEnd=prIsStop(c.v[k][0]);
        break;
      }
    }
    out.push_back(n);
  }
}

// tira uma nota; se ela cortava a nota de antes, um OFF no lugar mantém o tamanho da de antes
static void prRemove(RGPRCols& c, const RGPRNote& n) {
  bool prevCut=false;
  for (int k=n.start-1; k>=0; k--) {
    if (c.v[k][0]==-1) continue;
    prevCut=prIsNote(c.v[k][0]);
    break;
  }
  if (n.offAtEnd && n.end<c.len && c.v[n.end][1]==-1 && c.v[n.end][2]==-1) c.v[n.end][0]=-1;
  c.v[n.start][0]=prevCut?DIV_NOTE_OFF:-1;
  c.v[n.start][1]=-1;
  c.v[n.start][2]=-1;
}

// põe uma nota (a que estava tocando ali é cortada); o tamanho para na próxima nota que já existe
static void prInsert(RGPRCols& c, int start, int len, int note, int ins, int vol) {
  if (start<0 || start>=c.len) return;
  if (len<1) len=1;
  c.v[start][0]=note;
  c.v[start][1]=ins;
  c.v[start][2]=vol;
  int endRow=start+len;
  for (int k=start+1; k<c.len && k<endRow; k++) {
    if (prIsNote(c.v[k][0])) return;
    if (prIsStop(c.v[k][0])) c.v[k][0]=-1;
  }
  if (endRow<c.len && c.v[endRow][0]==-1) c.v[endRow][0]=DIV_NOTE_OFF;
}

// move (ou copia) um grupo de notas: tira todas e põe de novo deslocadas; devolve onde ficaram
static void prGroup(RGPRCols& c, std::vector<RGPRNote> g, int dr, int dn, bool copy, std::set<int>* newSel) {
  std::sort(g.begin(),g.end(),[](const RGPRNote& a, const RGPRNote& b) { return a.start<b.start; });
  if (!copy) {
    for (int i=(int)g.size()-1; i>=0; i--) prRemove(c,g[i]);
  }
  if (newSel!=NULL) newSel->clear();
  for (RGPRNote& n: g) {
    int s=n.start+dr;
    if (s<0 || s>=c.len) continue;
    int nn=CLAMP(n.note+dn,0,PR_NOTES-1);
    prInsert(c,s,n.end-n.start,nn,n.ins,n.vol);
    if (newSel!=NULL) newSel->insert(s);
  }
}

// ---------------------------------------------------------------- altura de verdade (efeitos)
// Simula, tick a tick, o que os efeitos de altura fazem com cada nota do padrão: arpejo (00xy, E0xx),
// slides (01xx/02xx), portamento (03xx), vibrato (04xy), slide de nota (E1xy/E2xy), afinação (E5xx),
// corte (ECxx) e atraso (EDxx). É só para desenhar (aproximado: o padrão começa sem efeitos ligados).
// pts[i] = (posição em linhas, semitons acima/abaixo da nota i); endPos[i] = onde a nota parou.
struct RGPRBend {
  std::vector<std::vector<ImVec2>> pts;
  std::vector<float> endPos;
  std::vector<bool> bent;
};

static void prSimPitch(DivEngine* e, DivPattern* p, int fxCols, const RGPRCols& c, const std::vector<RGPRNote>& notes, RGPRBend& out) {
  int nn=(int)notes.size();
  out.pts.assign(nn,std::vector<ImVec2>());
  out.endPos.assign(nn,0.0f);
  out.bent.assign(nn,false);
  for (int i=0; i<nn; i++) out.endPos[i]=(float)notes[i].end;
  if (nn==0) return;
  std::vector<int> idxAt(c.len,-1);
  for (int i=0; i<nn; i++) idxAt[notes[i].start]=i;

  DivGroovePattern sp=e->curSubSong->speeds;
  if (sp.len<1) { sp.len=1; sp.val[0]=6; }
  int spPos=0;
  int cur=-1;           // nota que está soando (índice)
  float pitch=0.0f;     // altura atual (semitons, absoluta)
  bool havePitch=false;
  int slide=0;          // 1 sobe, 2 desce, 3 portamento até alvo, 4 slide de nota até alvo
  float slideSpd=0.0f, target=0.0f;
  bool portaOn=false;
  float portaSpd=0.0f;
  int arpX=0, arpY=0, arpSpd=1, arpTicks=1, arpStage=0;
  int vibD=0, vibR=0, vibPos=0;
  float fine=0.0f;
  for (int r=0; r<c.len; r++) {
    int tpr=sp.val[spPos%sp.len];
    if (tpr<1) tpr=1;
    int noteTick=0, cutTick=-1;
    bool stopRow=prIsStop(c.v[r][0]);
    int ni=idxAt[r];
    // efeitos da linha
    int e1=-1, e2=-1;
    for (int j=0; j<fxCols && j<DIV_MAX_EFFECTS; j++) {
      short fx=p->newData[r][DIV_PAT_FX(j)];
      short fv=p->newData[r][DIV_PAT_FXVAL(j)];
      if (fx<0) continue;
      if (fv<0) fv=0;
      switch (fx) {
        case 0x00: arpX=fv>>4; arpY=fv&15; if (fv==0) arpStage=0; break;
        case 0x01: if (fv>0) { slide=1; slideSpd=(float)fv/32.0f; } else if (slide==1) slide=0; break;
        case 0x02: if (fv>0) { slide=2; slideSpd=(float)fv/32.0f; } else if (slide==2) slide=0; break;
        case 0x03: portaOn=(fv>0); portaSpd=(float)fv/32.0f; if (!portaOn && slide==3) slide=0; break;
        case 0x04: vibR=fv>>4; vibD=fv&15; break;
        case 0x09: if (fv>0) { sp.val[0]=fv; } break;
        case 0x0f: if (fv>0) { if (sp.len>1) sp.val[1]=fv; else sp.val[0]=fv; } break;
        case 0xe0: if (fv>0) arpSpd=fv; break;
        case 0xe1: e1=fv; break;
        case 0xe2: e2=fv; break;
        case 0xe5: fine=(float)(fv-0x80)/128.0f; break;
        case 0xec: cutTick=fv; break;
        case 0xed: if (ni>=0) noteTick=MIN(fv,tpr-1); break;
      }
    }
    for (int t=0; t<tpr; t++) {
      if (t==0 && stopRow) cur=-1;
      if (t==noteTick && ni>=0) {
        int nt=notes[ni].note;
        if (portaOn && havePitch && cur>=0) {
          slide=3; slideSpd=portaSpd; target=(float)nt;
        } else {
          pitch=(float)nt;
          if (slide>=3) slide=0;
        }
        havePitch=true;
        cur=ni;
        vibPos=0;
        arpStage=0;
        arpTicks=arpSpd;
        if (noteTick>0 && ni>=0) out.pts[ni].clear();
      }
      if (t==0 && (e1>=0 || e2>=0) && cur>=0) {
        int v=(e1>=0)?e1:e2;
        if ((v>>4)>0) {
          slide=4;
          slideSpd=(float)(v>>4)/8.0f;
          target=pitch+(float)((e1>=0)?(v&15):-(v&15));
        }
      }
      if (t==cutTick && cur>=0) {
        out.endPos[cur]=(float)r+(float)t/(float)tpr;
        cur=-1;
      }
      if (cur>=0) {
        float arpOff=0.0f;
        if (arpX!=0 || arpY!=0) arpOff=(float)((arpStage==1)?arpX:(arpStage==2)?arpY:0);
        float vib=(vibD>0 && vibR>0)?((float)vibD/16.0f)*(127.0f/128.0f)*sinf((float)vibPos/64.0f*2.0f*(float)M_PI):0.0f;
        float off=pitch+arpOff+vib+fine-(float)notes[cur].note;
        if (fabsf(off)>0.01f) out.bent[cur]=true;
        out.pts[cur].push_back(ImVec2((float)r+(float)t/(float)tpr,off));
      }
      // o que muda até o próximo tick
      if (slide==1) pitch+=slideSpd;
      else if (slide==2) pitch-=slideSpd;
      else if (slide==3 || slide==4) {
        if (pitch<target) { pitch+=slideSpd; if (pitch>=target) { pitch=target; slide=0; } }
        else if (pitch>target) { pitch-=slideSpd; if (pitch<=target) { pitch=target; slide=0; } }
        else slide=0;
      }
      if (pitch<0.0f) pitch=0.0f;
      if (pitch>(float)(PR_NOTES-1)) pitch=(float)(PR_NOTES-1);
      if (arpX!=0 || arpY!=0) {
        if (--arpTicks<1) { arpTicks=arpSpd; arpStage=(arpStage+1)%3; }
      }
      vibPos=(vibPos+vibR)&63;
    }
    spPos++;
  }
}

// ---------------------------------------------------------------- estado da janela
enum RGPRTool { PR_PENCIL=0, PR_ERASER, PR_SELECT };
enum RGPRDrag { PR_DRAG_NONE=0, PR_DRAG_MOVE, PR_DRAG_SIZE, PR_DRAG_ERASE, PR_DRAG_VOL, PR_DRAG_BOX, PR_DRAG_GROUP };

static struct {
  int tool=PR_PENCIL;
  int snap=1;
  int lastLen=0;
  float zoomX=1.0f, zoomY=1.0f;
  bool centered=false;
  int lastChan=-1, lastOrder=-1;
  // arrasto
  int drag=PR_DRAG_NONE;
  RGPRCols orig;
  RGPRNote dn;
  int grabRow=0, grabNote=0;
  int curStart=0, curNote=0, curLen=0;
  int volIdx=-1;
  bool changed=false;
  int dragChan=-1, dragOrder=-1;
  int preview=-1, previewChan=-1;
  float scrollX=0.0f;
  // seleção (pelas linhas onde as notas começam; um canal tem uma nota por linha)
  std::set<int> sel;
  int selChan=-1, selOrder=-1;
  float boxR0=0, boxN0=0;
  std::vector<RGPRNote> grp;
  bool grpCopy=false;
  int grpDr=0, grpDn=0;
  // notas fantasma de outro canal
  int ghost=-1;
  bool fxTipShown=false;
  // janela de propriedades da nota (duplo clique)
  bool propReq=false, propOpen=false, propChanged=false;
  int propStart=-1, propChan=-1, propOrder=-1;
  char rawBuf[DIV_MAX_EFFECTS][2][4];
  int rawRow=-1;
} pr;

// efeitos que dá para ligar na janela da nota
struct RGPRFxDef {
  unsigned char code;
  const char* name;
  int kind;            // 0: xy (dois números), 1: xx, 2: com sinal (centro 80)
  const char* xName;
  const char* yName;
  int xMax, yMax;
  short def;           // valor ao ligar
  short stop;          // valor que desliga onde a nota acaba (-1: não precisa)
};
static const RGPRFxDef prFxDefs[]={
  {0x00, "arpeggio##pr", 0, "1st note +##pr", "2nd note +##pr", 15, 15, 0x47, 0x00},
  {0x04, "vibrato##pr", 0, "speed##pr", "depth##pr", 15, 15, 0x44, 0x00},
  {0x01, "pitch slide up##pr", 1, "speed##pr", NULL, 255, 0, 0x08, 0x00},
  {0x02, "pitch slide down##pr", 1, "speed##pr", NULL, 255, 0, 0x08, 0x00},
  {0x03, "glide from the previous note##pr", 1, "speed##pr", NULL, 255, 0, 0x10, 0x00},
  {0xe1, "slide up to a note##pr", 0, "speed##pr", "semitones##pr", 15, 15, 0x34, -1},
  {0xe2, "slide down to a note##pr", 0, "speed##pr", "semitones##pr", 15, 15, 0x34, -1},
  {0xe5, "fine pitch##pr", 2, "pitch##pr", NULL, 0, 0, 0x90, 0x80},
  {0x0a, "volume slide##pr", 0, "up##pr", "down##pr", 15, 15, 0x01, 0x00},
  {0xec, "note cut##pr", 1, "tick##pr", NULL, 63, 0, 0x03, -1},
  {0xed, "note delay##pr", 1, "tick##pr", NULL, 63, 0, 0x02, -1},
};
#define PR_FXDEFS (int)(sizeof(prFxDefs)/sizeof(prFxDefs[0]))

void FurnaceGUI::drawRgPianoRoll() {
  if (!rgPianoRollOpen) return;
  {
    ImVec2 ds=ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize(ImVec2(ds.x*0.8f,ds.y*0.6f),ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(ds.x*0.5f,ds.y*0.55f),ImGuiCond_FirstUseEver,ImVec2(0.5f,0.5f));
  }
  if (!ImGui::Begin("Piano Roll",&rgPianoRollOpen,globalWinFlags,_("Piano Roll"))) {
    ImGui::End();
    return;
  }

  int chans=e->getTotalChannelCount();
  int ch=cursor.xCoarse;
  if (ch<0 || ch>=chans || e->curSubSong==NULL) {
    ImGui::TextUnformatted(_("no channel selected"));
    ImGui::End();
    return;
  }
  int ord=curOrder;
  int len=e->curSubSong->patLen;
  if (len>PR_ROWS) len=PR_ROWS;
  DivPattern* pat=e->curPat[ch].getPattern(e->curOrders->ord[ch][ord],true);
  int maxVol=e->getMaxVolumeChan(ch);
  if (maxVol<1) maxVol=1;

  // ---- barra de ferramentas
  if (ImGui::RadioButton(_("pencil"),pr.tool==PR_PENCIL)) pr.tool=PR_PENCIL;
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",_("click: new note (or change the note that starts there)\ndrag a note: move it\ndrag its right edge: change the length\nright click: delete"));
  ImGui::SameLine();
  if (ImGui::RadioButton(_("eraser"),pr.tool==PR_ERASER)) pr.tool=PR_ERASER;
  ImGui::SameLine();
  if (ImGui::RadioButton(_("select"),pr.tool==PR_SELECT)) pr.tool=PR_SELECT;
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",_("drag on an empty area: select notes in a box (Shift: add)\ndrag selected notes: move them (Ctrl: copy)\nDelete: delete · Up/Down: transpose (Shift: octave)\nCtrl+A: select all · Ctrl+D: duplicate · Esc: clear the selection"));
  ImGui::SameLine();
  ImGui::Text("|");
  ImGui::SameLine();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(_("grid"));
  ImGui::SameLine();
  ImGui::SetNextItemWidth(70.0f*dpiScale);
  {
    const int snaps[5]={1,2,4,8,16};
    char lbl[32];
    snprintf(lbl,32,"%d",pr.snap);
    if (ImGui::BeginCombo("##prSnap",lbl)) {
      for (int i=0; i<5; i++) {
        snprintf(lbl,32,"%d",snaps[i]);
        if (ImGui::Selectable(lbl,pr.snap==snaps[i])) {
          pr.snap=snaps[i];
          // nota nova passa a ter o tamanho de um passo da grade
          if (snaps[i]>1) pr.lastLen=snaps[i];
        }
      }
      ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",_("grid step (in rows): new notes start on the step and are one step long;\nmoving and stretching also stick to it. 1 = free"));
  }
  ImGui::SameLine();
  ImGui::Text("|");
  ImGui::SameLine();
  ImGui::Text("%s: %s",_("channel"),e->getChannelName(ch));
  ImGui::SameLine();
  {
    DivInstrument* ins=e->getIns(curIns);
    if (curIns>=0 && curIns<(int)e->song.ins.size() && ins!=NULL) {
      ImGui::Text("· %s: %.2X %s",_("instrument"),curIns,ins->name.c_str());
    } else {
      ImGui::Text("· %s: --",_("instrument"));
    }
  }
  ImGui::SameLine();
  ImGui::Text("· %s %.2X",_("order"),ord);
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",_("zoom: Ctrl + wheel (Ctrl+Shift: height)\nscroll sideways: Shift + wheel\nthe piano roll edits the pattern of the channel under the cursor;\nchange the channel or the order in the pattern and orders windows"));

  // ações sobre a seleção (ou todas as notas, se nada estiver selecionado)
  int prAction=0, prArg=0;
  if (ImGui::SmallButton("-12")) { prAction=1; prArg=-12; }
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",_("transpose the selection (or all notes) one octave down"));
  ImGui::SameLine();
  if (ImGui::SmallButton("-1")) { prAction=1; prArg=-1; }
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",_("transpose the selection (or all notes) one semitone down"));
  ImGui::SameLine();
  if (ImGui::SmallButton("+1")) { prAction=1; prArg=1; }
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",_("transpose the selection (or all notes) one semitone up"));
  ImGui::SameLine();
  if (ImGui::SmallButton("+12")) { prAction=1; prArg=12; }
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",_("transpose the selection (or all notes) one octave up"));
  ImGui::SameLine();
  if (ImGui::SmallButton(_("quantize"))) prAction=2;
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",_("move the start of the selected notes (or all) to the nearest grid step"));
  ImGui::SameLine();
  if (ImGui::SmallButton(_("duplicate##pr"))) prAction=3;
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",_("copy the selected notes right after themselves (Ctrl+D)"));
  ImGui::SameLine();
  if (ImGui::SmallButton(_("delete##pr"))) prAction=4;
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",_("delete the selected notes (Delete)"));
  ImGui::SameLine();
  if (ImGui::SmallButton(_("effects...##pr"))) prAction=5;
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",_("note, instrument, volume and effects of the selected notes\n(or double-click a note)"));
  ImGui::SameLine();
  ImGui::Text("|");
  ImGui::SameLine();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(_("ghost"));
  ImGui::SameLine();
  ImGui::SetNextItemWidth(140.0f*dpiScale);
  if (pr.ghost>=chans || pr.ghost==ch) pr.ghost=-1;
  if (ImGui::BeginCombo("##prGhost",(pr.ghost>=0)?e->getChannelName(pr.ghost):_("none"))) {
    if (ImGui::Selectable(_("none"),pr.ghost<0)) pr.ghost=-1;
    for (int i=0; i<chans; i++) {
      if (i==ch) continue;
      if (ImGui::Selectable(e->getChannelName(i),pr.ghost==i)) pr.ghost=i;
    }
    ImGui::EndCombo();
  }
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",_("shows the notes of another channel behind, for reference"));

  // aviso para quem vem de programas que empilham notas
  if (!e->getConfBool("rgPianoRollHintSeen",false)) {
    if (ImGui::SmallButton(_("got it"))) e->setConf("rgPianoRollHintSeen",true);
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text,uiColors[GUI_COLOR_WARNING]);
    ImGui::TextWrapped("%s",_("each chip channel plays one note at a time: a new note cuts the one that was playing, and clicking where a note starts changes its pitch (notes are not stacked). for chords, use more than one channel."));
    ImGui::PopStyleColor();
  }

  // ---- notas do padrão
  RGPRCols cols;
  prRead(pat,len,cols);
  std::vector<RGPRNote> notes;
  prCollect(cols,notes);

  if (pr.selChan!=ch || pr.selOrder!=ord) {
    pr.sel.clear();
    pr.selChan=ch;
    pr.selOrder=ord;
  }
  // a seleção só vale para notas que ainda existem
  {
    std::set<int> ok;
    for (RGPRNote& n: notes) if (pr.sel.count(n.start)) ok.insert(n.start);
    pr.sel.swap(ok);
  }
  if (pr.lastChan!=ch || pr.lastOrder!=ord) {
    if (pr.lastChan!=ch) pr.centered=false;
    pr.lastChan=ch;
    pr.lastOrder=ord;
  }

  float cw=floorf(16.0f*dpiScale*pr.zoomX);
  float rh=floorf(14.0f*dpiScale*pr.zoomY);
  if (cw<4.0f) cw=4.0f;
  if (rh<6.0f) rh=6.0f;
  float keysW=48.0f*dpiScale;
  float rulerH=ImGui::GetFontSize()+4.0f*dpiScale;
  float volH=56.0f*dpiScale;
  float gridW=keysW+cw*len;
  float gridH=rulerH+rh*PR_NOTES;

  ImU32 colBg=ImGui::GetColorU32(uiColors[GUI_COLOR_PATTERN_BG]);
  ImVec4 bgv=uiColors[GUI_COLOR_PATTERN_BG];
  float lum=bgv.x*0.3f+bgv.y*0.59f+bgv.z*0.11f;
  ImU32 colBlack=ImGui::GetColorU32(lum>0.5f?ImVec4(bgv.x*0.88f,bgv.y*0.88f,bgv.z*0.88f,1.0f):ImVec4(bgv.x*0.6f,bgv.y*0.6f,bgv.z*0.6f,1.0f));
  ImU32 colLine=ImGui::GetColorU32(ImGuiCol_Separator,0.35f);
  ImU32 colBeat=ImGui::GetColorU32(uiColors[GUI_COLOR_PATTERN_HI_1]);
  ImU32 colBar=ImGui::GetColorU32(uiColors[GUI_COLOR_PATTERN_ROW_INDEX_HI1]);
  // skin Pistas: notas de pontas redondas, na cor do canal
  ImVec4 noteV=rgPistas?channelColor(ch):uiColors[GUI_COLOR_ACCENT_PRIMARY];
  float noteRound=rgPistas?((rh-3.0f)*0.5f):(3.0f*dpiScale);
  if (rgPistas) colBlack=ImGui::GetColorU32(ImVec4(0.765f,0.79f,0.875f,1.0f));
  ImU32 colNoteBorder=ImGui::GetColorU32(ImVec4(noteV.x,noteV.y,noteV.z,1.0f));
  ImU32 colHead=ImGui::GetColorU32(uiColors[GUI_COLOR_PATTERN_PLAY_HEAD]);
  ImU32 colText=ImGui::GetColorU32(ImGuiCol_Text);
  ImU32 colTextDark=ImGui::GetColorU32(lum>0.5f?ImVec4(1,1,1,1):ImVec4(0,0,0,1));
  ImU32 colKeyW=IM_COL32(220,224,220,255), colKeyB=IM_COL32(24,24,24,255);

  float avail=ImGui::GetContentRegionAvail().y-volH-ImGui::GetStyle().ItemSpacing.y;
  if (avail<80.0f*dpiScale) avail=80.0f*dpiScale;

  ImGui::BeginChild("##prGrid",ImVec2(0,avail),true,ImGuiWindowFlags_HorizontalScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
  ImDrawList* dl=ImGui::GetWindowDrawList();
  ImVec2 org=ImGui::GetCursorScreenPos();
  ImVec2 winPos=ImGui::GetWindowPos();
  float scrollX=ImGui::GetScrollX(), scrollY=ImGui::GetScrollY();
  ImVec2 view=ImGui::GetWindowSize();

  // centraliza nas notas na primeira vez (ou no C-4)
  if (!pr.centered) {
    int lo=PR_NOTES, hi=-1;
    for (RGPRNote& n: notes) { if (n.note<lo) lo=n.note; if (n.note>hi) hi=n.note; }
    int mid=(hi>=0)?(lo+hi)/2:(60+48);
    float y=rulerH+(PR_NOTES-1-mid)*rh-view.y*0.5f;
    ImGui::SetScrollY(y<0?0:y);
    pr.centered=true;
  }

  // área clicável do tamanho do conteúdo
  ImGui::InvisibleButton("##prArea",ImVec2(gridW,gridH),ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonRight);
  bool hovered=ImGui::IsItemHovered();
  ImVec2 mouse=ImGui::GetIO().MousePos;

  // rolagem e zoom com a roda
  if (ImGui::IsWindowHovered()) {
    float wheel=ImGui::GetIO().MouseWheel;
    if (wheel!=0.0f) {
      if (ImGui::GetIO().KeyCtrl && ImGui::GetIO().KeyShift) {
        pr.zoomY=CLAMP(pr.zoomY*(wheel>0?1.15f:1.0f/1.15f),0.5f,3.0f);
      } else if (ImGui::GetIO().KeyCtrl) {
        pr.zoomX=CLAMP(pr.zoomX*(wheel>0?1.15f:1.0f/1.15f),0.25f,4.0f);
      } else if (ImGui::GetIO().KeyShift) {
        ImGui::SetScrollX(scrollX-wheel*cw*4.0f);
      } else {
        ImGui::SetScrollY(scrollY-wheel*rh*3.0f);
      }
    }
  }

  float gx=org.x+keysW, gy=org.y+rulerH;
  auto rowAt=[&](float x) -> int { return (int)floorf((x-gx)/cw); };
  auto noteAt=[&](float y) -> int { return PR_NOTES-1-(int)floorf((y-gy)/rh); };
  auto xOf=[&](int r) -> float { return gx+r*cw; };
  auto yOf=[&](int n) -> float { return gy+(PR_NOTES-1-n)*rh; };

  // visível
  int nTop=CLAMP(noteAt(winPos.y+rulerH)+1,0,PR_NOTES-1);
  int nBot=CLAMP(noteAt(winPos.y+view.y),0,PR_NOTES-1);
  int r0=CLAMP(rowAt(winPos.x+keysW)-1,0,len);
  int r1=CLAMP(rowAt(winPos.x+view.x)+1,0,len);

  // fundo: linhas das teclas
  for (int n=nBot; n<=nTop; n++) {
    int s=n%12;
    bool black=(s==1 || s==3 || s==6 || s==8 || s==10);
    float y=yOf(n);
    dl->AddRectFilled(ImVec2(gx,y),ImVec2(gx+cw*len,y+rh),black?colBlack:colBg);
    if (s==0) dl->AddLine(ImVec2(gx,y+rh),ImVec2(gx+cw*len,y+rh),colLine);
  }
  // linhas das colunas (linhas do padrão), destaque de tempo e compasso
  int hA=e->curSubSong->hilightA, hB=e->curSubSong->hilightB;
  // grade: faixas alternadas a cada passo, para ver onde as notas vão "grudar"
  if (pr.snap>1) {
    ImU32 colStep=ImGui::GetColorU32(ImVec4(1.0f,1.0f,1.0f,0.045f));
    for (int r=(r0/pr.snap)*pr.snap; r<=r1; r+=pr.snap) {
      if ((r/pr.snap)&1) dl->AddRectFilled(ImVec2(xOf(r),gy),ImVec2(xOf(MIN(r+pr.snap,len)),gy+rh*PR_NOTES),colStep);
    }
  }
  ImU32 colLineDim=ImGui::GetColorU32(ImGuiCol_Separator,0.12f);
  ImU32 colStepLine=ImGui::GetColorU32(ImGuiCol_Separator,0.75f);
  for (int r=r0; r<=r1; r++) {
    ImU32 c=colLine;
    float th=1.0f;
    if (pr.snap>1) c=(r%pr.snap==0)?colStepLine:colLineDim;
    if (hB>0 && r%hB==0) { c=colBar; th=2.0f; } else if (hA>0 && r%hA==0) { c=colBeat; }
    dl->AddLine(ImVec2(xOf(r),gy),ImVec2(xOf(r),gy+rh*PR_NOTES),c,th);
  }

  // ---- interação
  ImGuiIO& io=ImGui::GetIO();
  auto snapRow=[&](int r) -> int { return (pr.snap>1)?(r/pr.snap)*pr.snap:r; };
  int mRow=rowAt(mouse.x), mNote=noteAt(mouse.y);
  bool inGrid=hovered && mouse.x>=gx && mouse.y>=gy && mRow>=0 && mRow<len && mNote>=0 && mNote<PR_NOTES;
  int hitIdx=-1;
  bool hitEdge=false;
  if (inGrid) {
    for (size_t i=0; i<notes.size(); i++) {
      RGPRNote& n=notes[i];
      if (n.note!=mNote) continue;
      if (mRow<n.start || mRow>=n.end) continue;
      hitIdx=(int)i;
      hitEdge=(mouse.x>=xOf(n.end)-6.0f*dpiScale);
      break;
    }
    // a borda direita pega também um pouco para fora da nota
    if (hitIdx<0) {
      for (size_t i=0; i<notes.size(); i++) {
        RGPRNote& n=notes[i];
        if (n.note!=mNote) continue;
        if (fabsf(mouse.x-xOf(n.end))<=5.0f*dpiScale) {
          hitIdx=(int)i;
          hitEdge=true;
          break;
        }
      }
    }
  }
  if (inGrid && pr.drag==PR_DRAG_NONE) {
    if (hitIdx>=0 && hitEdge && pr.tool==PR_PENCIL) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    else if (hitIdx>=0 && pr.tool==PR_PENCIL) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
  }

  auto startPreview=[&](int note) {
    if (pr.preview==note) return;
    if (pr.preview>=0) {
      int old=pr.preview;
      e->synchronized([this,old]() { e->autoNoteOff(-1,old); });
    }
    pr.preview=note;
    pr.previewChan=ch;
    if (note>=0) previewNote(ch,note);
  };
  auto beginEdit=[&]() {
    pr.orig=cols;
    pr.changed=false;
    pr.dragChan=ch;
    pr.dragOrder=ord;
    prepareUndo(GUI_UNDO_PATTERN_EDIT,UndoRegion(ord,ch,0,ord,ch,len-1));
  };
  auto endEdit=[&]() {
    if (pr.changed) {
      makeUndo(GUI_UNDO_PATTERN_EDIT,UndoRegion(pr.dragOrder,pr.dragChan,0,pr.dragOrder,pr.dragChan,len-1));
      MARK_MODIFIED;
    }
    pr.drag=PR_DRAG_NONE;
    startPreview(-1);
  };
  auto eraseAt=[&](int idx) {
    if (idx<0) return;
    prRemove(cols,notes[idx]);
    prWrite(pat,cols);
    pr.changed=true;
    prCollect(cols,notes);
    // a lista mudou: o índice achado antes não vale mais neste quadro
    hitIdx=-1;
  };
  // notas selecionadas (ou todas, se pedido e nada estiver selecionado)
  auto selectedNotes=[&](bool allIfEmpty) -> std::vector<RGPRNote> {
    std::vector<RGPRNote> g;
    for (RGPRNote& n: notes) if (pr.sel.count(n.start) || (allIfEmpty && pr.sel.empty())) g.push_back(n);
    return g;
  };

  // ---- teclado (com a janela em foco)
  if (pr.drag==PR_DRAG_NONE && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput) {
    bool ctrl=io.KeyCtrl, shift=io.KeyShift;
    if (!pr.sel.empty()) {
      if (ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace)) prAction=4;
      if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) { prAction=1; prArg=shift?12:1; }
      if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) { prAction=1; prArg=shift?-12:-1; }
      if (ctrl && ImGui::IsKeyPressed(ImGuiKey_D)) prAction=3;
      if (ImGui::IsKeyPressed(ImGuiKey_Escape)) pr.sel.clear();
    }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_A)) {
      pr.sel.clear();
      for (RGPRNote& n: notes) pr.sel.insert(n.start);
    }
  }

  // ---- ações (barra ou teclado)
  if (prAction==5) {
    // janela de efeitos: a primeira nota selecionada (ou a do cursor, ou a primeira do padrão)
    prAction=0;
    int st=-1;
    if (!pr.sel.empty()) st=*pr.sel.begin();
    else {
      for (RGPRNote& n: notes) if (cursor.y>=n.start && cursor.y<n.end) st=n.start;
      if (st<0 && !notes.empty()) st=notes[0].start;
    }
    if (st>=0) { pr.propReq=true; pr.propStart=st; }
  }
  if (prAction!=0 && pr.drag==PR_DRAG_NONE) {
    std::vector<RGPRNote> g=selectedNotes(prAction==1 || prAction==2);
    if (!g.empty()) {
      beginEdit();
      std::set<int> ns;
      if (prAction==1) {
        // transpor
        for (RGPRNote& n: g) cols.v[n.start][0]=CLAMP(n.note+prArg,0,PR_NOTES-1);
        if (g.size()==1) startPreview(CLAMP(g[0].note+prArg,0,PR_NOTES-1));
      } else if (prAction==2) {
        // quantizar: começo de cada nota no passo da grade mais perto
        std::sort(g.begin(),g.end(),[](const RGPRNote& a, const RGPRNote& b) { return a.start<b.start; });
        for (int i=(int)g.size()-1; i>=0; i--) prRemove(cols,g[i]);
        int q=MAX(1,pr.snap);
        for (RGPRNote& n: g) {
          int st=((n.start+q/2)/q)*q;
          if (st>=len) st=(len-1)/q*q;
          prInsert(cols,st,n.end-n.start,n.note,n.ins,n.vol);
          ns.insert(st);
        }
        if (!pr.sel.empty()) pr.sel=ns;
      } else if (prAction==3) {
        // duplicar logo depois
        int lo=len, hi=0;
        for (RGPRNote& n: g) { lo=MIN(lo,n.start); hi=MAX(hi,n.end); }
        prGroup(cols,g,hi-lo,0,true,&ns);
        pr.sel=ns;
      } else if (prAction==4) {
        std::sort(g.begin(),g.end(),[](const RGPRNote& a, const RGPRNote& b) { return a.start<b.start; });
        for (int i=(int)g.size()-1; i>=0; i--) prRemove(cols,g[i]);
        pr.sel.clear();
      }
      prWrite(pat,cols);
      pr.changed=true;
      prCollect(cols,notes);
      hitIdx=-1;
      endEdit();
    }
  }

  if (pr.drag==PR_DRAG_NONE && inGrid) {
    bool onSelGroup=(hitIdx>=0 && !hitEdge && pr.sel.count(notes[hitIdx].start) && pr.sel.size()>1);
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && hitIdx>=0 && pr.tool!=PR_ERASER) {
      // duplo clique numa nota: propriedades e efeitos dela
      pr.propReq=true;
      pr.propStart=notes[hitIdx].start;
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && pr.tool==PR_SELECT && hitIdx<0) {
      // caixa de seleção
      if (!io.KeyShift) pr.sel.clear();
      pr.boxR0=(mouse.x-gx)/cw;
      pr.boxN0=(mouse.y-gy)/rh;
      pr.drag=PR_DRAG_BOX;
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hitIdx>=0 && !hitEdge && (pr.tool==PR_SELECT || onSelGroup)) {
      // arrastar a seleção (Ctrl: copiar)
      int st=notes[hitIdx].start;
      if (!pr.sel.count(st)) {
        if (!io.KeyShift) pr.sel.clear();
        pr.sel.insert(st);
      }
      beginEdit();
      pr.grp=selectedNotes(false);
      pr.grpCopy=io.KeyCtrl;
      pr.grabRow=mRow;
      pr.grabNote=mNote;
      pr.grpDr=0;
      pr.grpDn=0;
      pr.dn=notes[hitIdx];
      pr.drag=PR_DRAG_GROUP;
      startPreview(pr.dn.note);
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      if (hitIdx<0 || !pr.sel.count(notes[hitIdx].start)) pr.sel.clear();
      if (pr.tool==PR_ERASER) {
        beginEdit();
        pr.drag=PR_DRAG_ERASE;
        eraseAt(hitIdx);
      } else if (hitIdx>=0) {
        // pega uma nota: arrastar move, a borda direita muda o tamanho
        beginEdit();
        pr.dn=notes[hitIdx];
        pr.grabRow=mRow-pr.dn.start;
        pr.grabNote=mNote;
        pr.curStart=pr.dn.start;
        pr.curNote=pr.dn.note;
        pr.curLen=pr.dn.end-pr.dn.start;
        pr.drag=hitEdge?PR_DRAG_SIZE:PR_DRAG_MOVE;
        startPreview(pr.dn.note);
        cursor.y=pr.dn.start;
        selStart=cursor;
        selEnd=cursor;
      } else {
        // nota nova (ou troca a altura da nota que começa nesta linha)
        beginEdit();
        int row=snapRow(mRow);
        int sameStart=-1;
        for (size_t i=0; i<notes.size(); i++) if (notes[i].start==row) sameStart=(int)i;
        int l=pr.lastLen>0?pr.lastLen:(hA>0?hA:4);
        int insV=curIns, volV=-1;
        if (sameStart>=0) {
          l=notes[sameStart].end-notes[sameStart].start;
          insV=notes[sameStart].ins;
          volV=notes[sameStart].vol;
          prRemove(cols,notes[sameStart]);
        }
        prInsert(cols,row,l,mNote,insV,volV);
        prWrite(pat,cols);
        pr.changed=true;
        prCollect(cols,notes);
        pr.orig=cols;
        for (size_t i=0; i<notes.size(); i++) if (notes[i].start==row) pr.dn=notes[i];
        pr.grabRow=mRow-row;
        pr.grabNote=mNote;
        pr.curStart=row;
        pr.curNote=mNote;
        pr.curLen=pr.dn.end-pr.dn.start;
        pr.drag=PR_DRAG_MOVE;
        startPreview(mNote);
        cursor.y=row;
        selStart=cursor;
        selEnd=cursor;
      }
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      beginEdit();
      pr.drag=PR_DRAG_ERASE;
      eraseAt(hitIdx);
    }
  }

  if (pr.drag==PR_DRAG_MOVE || pr.drag==PR_DRAG_SIZE) {
    if (pr.dragChan!=ch || pr.dragOrder!=ord) {
      endEdit();
    } else if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      int ns=pr.curStart, nn=pr.curNote, nl=pr.curLen;
      int r=rowAt(mouse.x);
      if (pr.drag==PR_DRAG_MOVE) {
        ns=snapRow(CLAMP(r-pr.grabRow,0,len-1));
        nn=CLAMP(pr.dn.note+(noteAt(mouse.y)-pr.grabNote),0,PR_NOTES-1);
      } else {
        int endR=(int)floorf((mouse.x-gx)/cw+0.5f);
        if (pr.snap>1) endR=((endR+pr.snap/2)/pr.snap)*pr.snap;
        nl=CLAMP(endR-pr.dn.start,1,len-pr.dn.start);
      }
      if (ns!=pr.curStart || nn!=pr.curNote || nl!=pr.curLen) {
        RGPRCols w=pr.orig;
        prRemove(w,pr.dn);
        prInsert(w,ns,nl,nn,pr.dn.ins,pr.dn.vol);
        prWrite(pat,w);
        cols=w;
        prCollect(cols,notes);
        pr.curStart=ns;
        pr.curNote=nn;
        pr.curLen=nl;
        pr.changed=true;
        if (pr.drag==PR_DRAG_MOVE) startPreview(nn);
        cursor.y=ns;
        selStart=cursor;
        selEnd=cursor;
      }
    } else {
      if (pr.drag==PR_DRAG_SIZE || pr.changed) pr.lastLen=pr.curLen;
      endEdit();
    }
  } else if (pr.drag==PR_DRAG_GROUP) {
    if (pr.dragChan!=ch || pr.dragOrder!=ord) {
      endEdit();
    } else if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      int dr=rowAt(mouse.x)-pr.grabRow;
      if (pr.snap>1) dr=(int)roundf((float)dr/pr.snap)*pr.snap;
      int dn=noteAt(mouse.y)-pr.grabNote;
      int lo=len, hi=0, nlo=PR_NOTES, nhi=0;
      for (RGPRNote& n: pr.grp) { lo=MIN(lo,n.start); hi=MAX(hi,n.start); nlo=MIN(nlo,n.note); nhi=MAX(nhi,n.note); }
      dr=CLAMP(dr,-lo,len-1-hi);
      dn=CLAMP(dn,-nlo,PR_NOTES-1-nhi);
      if (dr!=pr.grpDr || dn!=pr.grpDn) {
        RGPRCols w=pr.orig;
        std::set<int> ns;
        prGroup(w,pr.grp,dr,dn,pr.grpCopy,&ns);
        prWrite(pat,w);
        cols=w;
        prCollect(cols,notes);
        pr.sel=ns;
        pr.grpDr=dr;
        pr.grpDn=dn;
        pr.changed=(dr!=0 || dn!=0);
        startPreview(CLAMP(pr.dn.note+dn,0,PR_NOTES-1));
      }
    } else {
      endEdit();
    }
  } else if (pr.drag==PR_DRAG_BOX) {
    float r1f=(mouse.x-gx)/cw, n1f=(mouse.y-gy)/rh;
    float ra=MIN(pr.boxR0,r1f), rb=MAX(pr.boxR0,r1f);
    float na=MIN(pr.boxN0,n1f), nb=MAX(pr.boxN0,n1f);
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      dl->AddRectFilled(ImVec2(gx+ra*cw,gy+na*rh),ImVec2(gx+rb*cw,gy+nb*rh),ImGui::GetColorU32(ImGuiCol_Text,0.08f));
      dl->AddRect(ImVec2(gx+ra*cw,gy+na*rh),ImVec2(gx+rb*cw,gy+nb*rh),ImGui::GetColorU32(ImGuiCol_Text,0.6f));
    } else {
      for (RGPRNote& n: notes) {
        float top=(float)(PR_NOTES-1-n.note), bot=top+1.0f;
        if ((float)n.end>ra && (float)n.start<rb && bot>na && top<nb) pr.sel.insert(n.start);
      }
      pr.drag=PR_DRAG_NONE;
    }
  } else if (pr.drag==PR_DRAG_ERASE) {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
      if (inGrid && hitIdx>=0) eraseAt(hitIdx);
    } else {
      endEdit();
    }
  }

  // ---- notas fantasma (outro canal, só de referência)
  if (pr.ghost>=0 && pr.ghost<chans) {
    DivPattern* gp=e->curPat[pr.ghost].getPattern(e->curOrders->ord[pr.ghost][ord],false);
    RGPRCols gc;
    prRead(gp,len,gc);
    std::vector<RGPRNote> gn;
    prCollect(gc,gn);
    ImU32 gFill=ImGui::GetColorU32(ImGuiCol_TextDisabled,0.18f), gLine=ImGui::GetColorU32(ImGuiCol_TextDisabled,0.7f);
    for (RGPRNote& n: gn) {
      if (n.note<nBot-1 || n.note>nTop+1 || n.end<r0 || n.start>r1) continue;
      float x0=xOf(n.start)+1.0f, x1=xOf(n.end)-1.0f, y0=yOf(n.note)+2.0f, y1=y0+rh-4.0f;
      dl->AddRectFilled(ImVec2(x0,y0),ImVec2(x1,y1),gFill,3.0f*dpiScale);
      dl->AddRect(ImVec2(x0,y0),ImVec2(x1,y1),gLine,3.0f*dpiScale);
    }
  }

  // ---- notas
  int playOrd=-1, playRow=-1;
  bool playing=e->isPlaying();
  if (playing) e->getPlayPos(playOrd,playRow);
  RGPRBend bend;
  prSimPitch(e,pat,e->curPat[ch].effectCols,cols,notes,bend);
  for (size_t i=0; i<notes.size(); i++) {
    RGPRNote& n=notes[i];
    bool bent=(i<bend.bent.size() && bend.bent[i]);
    if ((n.note<nBot-1 || n.note>nTop+1) && !bent) continue;
    if (n.end<r0 || n.start>r1) continue;
    float x0=xOf(n.start)+1.0f, x1=xOf(n.end)-1.0f;
    float y0=yOf(n.note)+1.0f, y1=y0+rh-2.0f;
    float a=(n.vol>=0)?(0.45f+0.55f*(float)n.vol/(float)maxVol):1.0f;
    bool sounding=playing && playOrd==ord && playRow>=n.start && playRow<n.end;
    ImVec4 fill=ImVec4(noteV.x,noteV.y,noteV.z,a);
    if (sounding) fill=ImVec4(MIN(1.0f,noteV.x+0.35f),MIN(1.0f,noteV.y+0.35f),MIN(1.0f,noteV.z+0.35f),1.0f);
    bool grabbed=((pr.drag==PR_DRAG_MOVE || pr.drag==PR_DRAG_SIZE) && n.start==pr.curStart && n.note==pr.curNote) || pr.sel.count(n.start);
    if (bent) {
      // nota com efeito: a nota escrita fica apagada, e por cima vai a altura de verdade, tick a tick
      // (vibrato ondula, slide sobe/desce, arpejo pula, portamento escorrega)
      ImVec4 faint=fill;
      faint.w*=0.28f;
      dl->AddRectFilled(ImVec2(x0,y0),ImVec2(x1,y1),ImGui::GetColorU32(faint),noteRound);
      dl->AddRect(ImVec2(x0,y0),ImVec2(x1,y1),grabbed?colText:ImGui::GetColorU32(ImVec4(noteV.x,noteV.y,noteV.z,0.6f)),noteRound,0,grabbed?2.0f:1.0f);
      const std::vector<ImVec2>& pts=bend.pts[i];
      float endP=bend.endPos[i];
      float bh=MAX(2.0f,rh-2.0f);
      ImU32 bandC=ImGui::GetColorU32(fill);
      std::vector<ImVec2> line;
      for (size_t k=0; k<pts.size(); k++) {
        float pa=pts[k].x, pb=(k+1<pts.size())?pts[k+1].x:endP;
        if (pb<=pa) continue;
        float xa=gx+pa*cw, xb=gx+pb*cw;
        if (xb<xOf(r0) || xa>xOf(r1)) continue;
        float ya=gy+((float)(PR_NOTES-1-n.note)-pts[k].y)*rh;
        dl->AddRectFilled(ImVec2(xa,ya+1.0f),ImVec2(xb+0.7f,ya+1.0f+bh),bandC);
        line.push_back(ImVec2(xa,ya+rh*0.5f));
        line.push_back(ImVec2(xb,ya+rh*0.5f));
      }
      // linha no meio da faixa: deixa o desenho do efeito fácil de ver
      if (line.size()>=2) {
        ImU32 lc=sounding?IM_COL32(255,255,255,255):ImGui::GetColorU32(ImVec4(1.0f,1.0f,1.0f,0.7f));
        dl->AddPolyline(line.data(),(int)line.size(),lc,0,(sounding?1.6f:1.0f)*dpiScale);
      }
    } else {
      dl->AddRectFilled(ImVec2(x0,y0),ImVec2(x1,y1),ImGui::GetColorU32(fill),noteRound);
      dl->AddRect(ImVec2(x0,y0),ImVec2(x1,y1),grabbed?colText:colNoteBorder,noteRound,0,grabbed?2.0f:1.0f);
    }
    // borda de esticar
    dl->AddRectFilled(ImVec2(MAX(x0,x1-4.0f*dpiScale),y0+2.0f),ImVec2(x1-1.0f,y1-2.0f),IM_COL32(0,0,0,70),2.0f);
    if (x1-x0>28.0f*dpiScale && rh>=ImGui::GetFontSize()-2.0f) {
      dl->PushClipRect(ImVec2(x0,y0),ImVec2(x1-4.0f,y1),true);
      dl->AddText(ImVec2(x0+3.0f,y0+(rh-2.0f-ImGui::GetFontSize())*0.5f),colTextDark,noteNameNormal(n.note));
      dl->PopClipRect();
    }
  }

  // ---- efeitos do padrão, em cima da nota que está soando naquela linha
  {
    int fxCols=e->curPat[ch].effectCols;
    float fs=ImGui::GetFontSize();
    float bh=fs+2.0f*dpiScale;
    const RGPRNote* prevNote=NULL;
    String fxTip;
    for (int r=0; r<len && r<=r1; r++) {
      const RGPRNote* sn=NULL;
      for (RGPRNote& n: notes) if (r>=n.start && r<n.end) { sn=&n; break; }
      if (sn==NULL) {
        // sem nota soando: usa a altura da última nota antes desta linha
        for (RGPRNote& n: notes) if (n.start<=r) prevNote=&n;
      }
      const RGPRNote* at=sn?sn:prevNote;
      int k=0;
      for (int j=0; j<fxCols && j<DIV_MAX_EFFECTS; j++) {
        short fx=pat->newData[r][DIV_PAT_FX(j)];
        if (fx<0 || fx>0xff) continue;
        short fv=pat->newData[r][DIV_PAT_FXVAL(j)];
        if (at==NULL || r<r0) { k++; continue; }
        ImU32 fc=ImGui::GetColorU32(uiColors[fxColors[fx]]);
        float ny=yOf(at->note);
        // (o desenho do efeito em si — slide, vibrato, arpejo — vai na própria nota, pela simulação acima)
        // etiqueta com o código (empilhadas para cima)
        char lbl[8];
        snprintf(lbl,8,"%.2X",fx);
        float tw=ImGui::CalcTextSize(lbl).x+4.0f*dpiScale;
        ImVec2 b0(xOf(r)+1.0f,ny-bh*(k+1)-3.0f*dpiScale);
        ImVec2 b1(b0.x+tw,b0.y+bh);
        dl->AddRectFilled(b0,b1,ImGui::GetColorU32(ImGuiCol_PopupBg,0.9f),3.0f*dpiScale);
        dl->AddRect(b0,b1,fc,3.0f*dpiScale);
        dl->AddText(ImVec2(b0.x+2.0f*dpiScale,b0.y+1.0f*dpiScale),fc,lbl);
        if (hovered && pr.drag==PR_DRAG_NONE && mouse.x>=b0.x && mouse.x<b1.x && mouse.y>=b0.y && mouse.y<b1.y) {
          const char* desc=e->getEffectDesc((unsigned char)fx,ch,true);
          if (fv>=0) fxTip+=fmt::sprintf("%.2X%.2X  %s\n",fx,fv,desc?desc:"");
          else fxTip+=fmt::sprintf("%.2X..  %s\n",fx,desc?desc:"");
        }
        k++;
      }
      if (sn!=NULL) prevNote=sn;
    }
    if (!fxTip.empty()) {
      fxTip.pop_back();
      ImGui::SetTooltip("%s",fxTip.c_str());
      pr.fxTipShown=true;
    } else {
      pr.fxTipShown=false;
    }
  }

  // posição tocando
  if (playing && playOrd==ord) {
    float x=xOf(playRow);
    dl->AddLine(ImVec2(x,gy),ImVec2(x,gy+rh*PR_NOTES),colHead,2.0f);
  }

  // régua (fixa no alto) e teclado (fixo à esquerda)
  float topY=winPos.y;
  dl->AddRectFilled(ImVec2(winPos.x,topY),ImVec2(winPos.x+view.x,topY+rulerH),ImGui::GetColorU32(ImGuiCol_FrameBg));
  for (int r=r0; r<r1; r++) {
    if (hA>0 && r%hA!=0) continue;
    char buf[8];
    snprintf(buf,8,"%.2X",r);
    dl->AddText(ImVec2(xOf(r)+3.0f,topY+2.0f*dpiScale),(hB>0 && r%hB==0)?colText:ImGui::GetColorU32(ImGuiCol_TextDisabled),buf);
  }
  float kx=winPos.x;
  for (int n=nBot; n<=nTop; n++) {
    int s=n%12;
    bool black=(s==1 || s==3 || s==6 || s==8 || s==10);
    float y=yOf(n);
    if (y+rh<topY+rulerH) continue;
    dl->AddRectFilled(ImVec2(kx,y),ImVec2(kx+(black?keysW*0.62f:keysW-1.0f),y+rh-1.0f),black?colKeyB:colKeyW,2.0f);
    if (s==0 && rh>=ImGui::GetFontSize()-2.0f) dl->AddText(ImVec2(kx+3.0f,y+(rh-ImGui::GetFontSize())*0.5f),IM_COL32(30,40,30,255),noteNameNormal(n));
  }
  dl->AddRectFilled(ImVec2(kx,topY),ImVec2(kx+keysW,topY+rulerH),ImGui::GetColorU32(ImGuiCol_FrameBg));
  // clicar no teclado toca a nota
  if (hovered && mouse.x<winPos.x+keysW && mouse.y>topY+rulerH && pr.drag==PR_DRAG_NONE) {
    int kn=noteAt(mouse.y);
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && kn>=0 && kn<PR_NOTES) startPreview(kn);
  }
  if (pr.drag==PR_DRAG_NONE && pr.preview>=0 && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) startPreview(-1);

  // lápis num lugar vazio: mostra onde a nota nova vai entrar (já no passo da grade) e o tamanho dela
  if (inGrid && pr.drag==PR_DRAG_NONE && pr.tool==PR_PENCIL && hitIdx<0) {
    int gr=snapRow(mRow);
    int gl=pr.lastLen>0?pr.lastLen:(hA>0?hA:4);
    float ga=MAX(xOf(gr)+1.0f,winPos.x+keysW), gb=xOf(MIN(gr+gl,len))-1.0f;
    float gyy=yOf(mNote)+1.0f;
    if (gb>ga) {
      dl->AddRectFilled(ImVec2(ga,gyy),ImVec2(gb,gyy+rh-2.0f),ImGui::GetColorU32(ImVec4(noteV.x,noteV.y,noteV.z,0.25f)),3.0f*dpiScale);
      dl->AddRect(ImVec2(ga,gyy),ImVec2(gb,gyy+rh-2.0f),ImGui::GetColorU32(ImVec4(noteV.x,noteV.y,noteV.z,0.8f)),3.0f*dpiScale);
    }
  }
  // dica da nota debaixo do mouse
  if (inGrid && pr.drag==PR_DRAG_NONE && !pr.fxTipShown) {
    ImGui::SetTooltip("%s · %.2X",noteNameNormal(mNote),mRow);
  }
  pr.scrollX=scrollX;
  ImGui::EndChild();

  // ---- volume de cada nota (coluna de volume)
  ImGui::BeginChild("##prVol",ImVec2(0,volH),true,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
  {
    ImDrawList* vl=ImGui::GetWindowDrawList();
    ImVec2 vp=ImGui::GetWindowPos();
    ImVec2 vs=ImGui::GetWindowSize();
    float vx=vp.x+keysW-pr.scrollX;
    float pad=6.0f*dpiScale;
    float top=vp.y+pad, bot=vp.y+vs.y-pad;
    vl->AddText(ImVec2(vp.x+4.0f,vp.y+2.0f),ImGui::GetColorU32(ImGuiCol_TextDisabled),_("volume"));
    vl->PushClipRect(ImVec2(vp.x+keysW,vp.y),ImVec2(vp.x+vs.x,vp.y+vs.y),true);
    ImGui::InvisibleButton("##prVolArea",vs,ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonRight);
    bool vh=ImGui::IsItemHovered();
    int near=-1;
    float best=1e9f;
    for (size_t i=0; i<notes.size(); i++) {
      float x=vx+notes[i].start*cw+3.0f*dpiScale;
      float d=fabsf(mouse.x-x);
      if (d<best && d<cw*0.75f+6.0f*dpiScale) { best=d; near=(int)i; }
    }
    for (size_t i=0; i<notes.size(); i++) {
      RGPRNote& n=notes[i];
      float x=vx+n.start*cw+3.0f*dpiScale;
      float frac=(n.vol>=0)?((float)n.vol/(float)maxVol):1.0f;
      float y=bot-(bot-top)*frac;
      ImU32 c=(n.vol>=0)?colNoteBorder:ImGui::GetColorU32(ImGuiCol_TextDisabled);
      vl->AddLine(ImVec2(x,bot),ImVec2(x,y),c,3.0f*dpiScale);
      vl->AddCircleFilled(ImVec2(x,y),3.5f*dpiScale,c);
    }
    vl->PopClipRect();
    if (pr.drag==PR_DRAG_NONE && vh && near>=0) {
      if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        beginEdit();
        pr.drag=PR_DRAG_VOL;
        pr.volIdx=notes[near].start;
      } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        // volume padrão (sem valor na coluna)
        beginEdit();
        cols.v[notes[near].start][2]=-1;
        prWrite(pat,cols);
        pr.changed=true;
        endEdit();
      }
    }
    if (pr.drag==PR_DRAG_VOL) {
      if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && pr.dragChan==ch && pr.dragOrder==ord) {
        float frac=CLAMP((bot-mouse.y)/(bot-top),0.0f,1.0f);
        int v=(int)roundf(frac*maxVol);
        if (pr.volIdx>=0 && pr.volIdx<len && cols.v[pr.volIdx][2]!=v) {
          cols.v[pr.volIdx][2]=v;
          prWrite(pat,cols);
          pr.changed=true;
        }
        ImGui::SetTooltip("%s: %.2X",_("volume"),v);
      } else {
        endEdit();
      }
    }
    if (vh && pr.drag==PR_DRAG_NONE) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
  }
  ImGui::EndChild();

  // ---- propriedades da nota (duplo clique ou botão "efeitos..."): nota, instrumento, volume e efeitos
  if (pr.propReq) {
    pr.propReq=false;
    if (!pr.propOpen) {
      prepareUndo(GUI_UNDO_PATTERN_EDIT,UndoRegion(ord,ch,0,ord,ch,len-1));
      pr.propChanged=false;
      pr.propChan=ch;
      pr.propOrder=ord;
    }
    pr.rawRow=-1;
    ImGui::OpenPopup("##prNoteProps");
  }
  bool propVisible=ImGui::BeginPopup("##prNoteProps");
  if (propVisible && pr.propOpen && (pr.propChan!=ch || pr.propOrder!=ord)) {
    ImGui::CloseCurrentPopup();
  } else if (propVisible) {
    pr.propOpen=true;
    // a nota (e as outras selecionadas, se ela fizer parte da seleção)
    prRead(pat,len,cols);
    prCollect(cols,notes);
    int pi=-1;
    for (size_t i=0; i<notes.size(); i++) if (notes[i].start==pr.propStart) pi=(int)i;
    if (pi<0) {
      ImGui::TextUnformatted(_("the note is gone"));
      if (ImGui::Button(_("close##pr"))) ImGui::CloseCurrentPopup();
    } else {
      RGPRNote pn=notes[pi];
      std::vector<RGPRNote> tg;
      if (pr.sel.count(pn.start) && pr.sel.size()>1) {
        for (RGPRNote& n: notes) if (pr.sel.count(n.start)) tg.push_back(n);
      } else {
        tg.push_back(pn);
      }
      unsigned char& efc=e->curPat[ch].effectCols;
      // coluna de efeito para um código numa linha: a que já tem o código, uma vazia, ou uma nova
      auto fxCol=[&](int row, int code, bool create) -> int {
        for (int j=0; j<efc && j<DIV_MAX_EFFECTS; j++) if (pat->newData[row][DIV_PAT_FX(j)]==code) return j;
        if (!create) return -1;
        for (int j=0; j<efc && j<DIV_MAX_EFFECTS; j++) if (pat->newData[row][DIV_PAT_FX(j)]==-1) return j;
        while (efc<DIV_MAX_EFFECTS) {
          efc++;
          int j=efc-1;
          if (pat->newData[row][DIV_PAT_FX(j)]==-1) return j;
        }
        return -1;
      };
      auto setFx=[&](int row, int code, int val) -> bool {
        if (row<0 || row>=len) return false;
        int j=fxCol(row,code,true);
        if (j<0) return false;
        pat->newData[row][DIV_PAT_FX(j)]=code;
        pat->newData[row][DIV_PAT_FXVAL(j)]=val;
        return true;
      };
      auto clearFx=[&](int row, int code, int onlyVal) {
        if (row<0 || row>=len) return;
        for (int j=0; j<efc && j<DIV_MAX_EFFECTS; j++) {
          if (pat->newData[row][DIV_PAT_FX(j)]!=code) continue;
          if (onlyVal>=0 && pat->newData[row][DIV_PAT_FXVAL(j)]!=onlyVal) continue;
          pat->newData[row][DIV_PAT_FX(j)]=-1;
          pat->newData[row][DIV_PAT_FXVAL(j)]=-1;
        }
      };
      auto changed=[&]() {
        pr.propChanged=true;
        MARK_MODIFIED;
      };

      ImGui::Text("%s · %s %.2X",noteNameNormal(pn.note),_("row"),pn.start);
      if (tg.size()>1) {
        ImGui::SameLine();
        ImGui::TextColored(uiColors[GUI_COLOR_ACCENT_PRIMARY],_("(changes go to the %d selected notes)"),(int)tg.size());
      }
      ImGui::Separator();
      // nota (só uma de cada vez), instrumento e volume
      if (tg.size()==1) {
        int nv=pn.note;
        ImGui::SetNextItemWidth(220.0f*dpiScale);
        if (ImGui::SliderInt(_("note##pr"),&nv,0,PR_NOTES-1,noteNameNormal(nv))) {
          pat->newData[pn.start][DIV_PAT_NOTE]=nv;
          changed();
          startPreview(nv);
        }
        if (ImGui::IsItemDeactivated()) startPreview(-1);
      }
      {
        int iv=pn.ins;
        String insLbl=(iv>=0)?fmt::sprintf("%.2X %s",iv,(iv<(int)e->song.ins.size() && e->song.ins[iv]!=NULL)?e->song.ins[iv]->name:String("?")):String(_("(unchanged)##pr"));
        ImGui::SetNextItemWidth(220.0f*dpiScale);
        if (ImGui::BeginCombo(_("instrument##pr"),insLbl.c_str())) {
          if (ImGui::Selectable(_("(unchanged)##pr"),iv<0)) {
            for (RGPRNote& n: tg) pat->newData[n.start][DIV_PAT_INS]=-1;
            changed();
          }
          for (int k=0; k<(int)e->song.ins.size(); k++) {
            String l=fmt::sprintf("%.2X %s",k,e->song.ins[k]->name);
            if (ImGui::Selectable(l.c_str(),iv==k)) {
              for (RGPRNote& n: tg) pat->newData[n.start][DIV_PAT_INS]=k;
              changed();
            }
          }
          ImGui::EndCombo();
        }
      }
      {
        int vv=pn.vol;
        ImGui::SetNextItemWidth(220.0f*dpiScale);
        String vl=(vv>=0)?fmt::sprintf("%.2X",vv):String(_("default##prvol"));
        if (ImGui::SliderInt(_("volume##pr"),&vv,-1,maxVol,vl.c_str())) {
          for (RGPRNote& n: tg) pat->newData[n.start][DIV_PAT_VOL]=vv;
          changed();
        }
      }

      ImGui::Separator();
      ImGui::TextUnformatted(_("effects of this note"));
      if (ImGui::BeginTable("##prFxTab",2,ImGuiTableFlags_SizingFixedFit)) {
        for (int d=0; d<PR_FXDEFS; d++) {
          const RGPRFxDef& fd=prFxDefs[d];
          ImGui::PushID(d);
          ImGui::TableNextRow();
          ImGui::TableNextColumn();
          int j=fxCol(pn.start,fd.code,false);
          int val=(j>=0)?pat->newData[pn.start][DIV_PAT_FXVAL(j)]:-1;
          if (val<0 && j>=0) val=0;
          bool on=(j>=0);
          ImGui::PushStyleColor(ImGuiCol_CheckMark,uiColors[fxColors[fd.code]]);
          if (ImGui::Checkbox(_(fd.name),&on)) {
            for (RGPRNote& n: tg) {
              if (on) {
                int cv=(n.start==pn.start || val<0)?fd.def:val;
                if (setFx(n.start,fd.code,cv) && fd.stop>=0 && n.end<len && fxCol(n.end,fd.code,false)<0) setFx(n.end,fd.code,fd.stop);
              } else {
                clearFx(n.start,fd.code,-1);
                if (fd.stop>=0 && n.end<len) clearFx(n.end,fd.code,fd.stop);
              }
            }
            changed();
          }
          ImGui::PopStyleColor();
          if (ImGui::IsItemHovered()) {
            const char* desc=e->getEffectDesc(fd.code,ch,true);
            if (desc) ImGui::SetTooltip("%s",desc);
          }
          ImGui::TableNextColumn();
          if (on) {
            int nv=val;
            bool edited=false;
            if (fd.kind==0) {
              int x=val>>4, y=val&15;
              ImGui::SetNextItemWidth(110.0f*dpiScale);
              if (ImGui::SliderInt(_(fd.xName),&x,0,fd.xMax)) edited=true;
              ImGui::SameLine();
              ImGui::SetNextItemWidth(110.0f*dpiScale);
              if (ImGui::SliderInt(_(fd.yName),&y,0,fd.yMax)) edited=true;
              nv=((x&15)<<4)|(y&15);
              if (fd.code==0x00) {
                // acordes prontos
                static const struct { const char* n; int v; } chords[]={
                  {"maj##pr",0x47},{"min##pr",0x37},{"oct##pr",0xc0},{"5th##pr",0x7c},{"sus4##pr",0x57},{"dim##pr",0x36}
                };
                for (int q=0; q<6; q++) {
                  ImGui::SameLine();
                  if (ImGui::SmallButton(_(chords[q].n))) { nv=chords[q].v; edited=true; }
                }
              }
            } else if (fd.kind==1) {
              ImGui::SetNextItemWidth(230.0f*dpiScale);
              if (ImGui::SliderInt(_(fd.xName),&nv,0,fd.xMax,"%.2X")) edited=true;
            } else {
              int sv=val-0x80;
              ImGui::SetNextItemWidth(230.0f*dpiScale);
              if (ImGui::SliderInt(_(fd.xName),&sv,-128,127,"%+d")) { nv=sv+0x80; edited=true; }
            }
            if (edited) {
              for (RGPRNote& n: tg) setFx(n.start,fd.code,nv);
              changed();
            }
          }
          ImGui::PopID();
        }
        ImGui::EndTable();
      }
      ImGui::TextDisabled("%s",_("effects that keep going (arpeggio, vibrato, slides) get an \"off\" where the note ends."));

      // todas as colunas de efeito da linha, à mão (qualquer efeito do chip)
      if (ImGui::TreeNode(_("all effects of this row (by hand)"))) {
        if (pr.rawRow!=pn.start) {
          pr.rawRow=pn.start;
          for (int j=0; j<DIV_MAX_EFFECTS; j++) {
            short fx=pat->newData[pn.start][DIV_PAT_FX(j)], fv=pat->newData[pn.start][DIV_PAT_FXVAL(j)];
            if (fx>=0) snprintf(pr.rawBuf[j][0],4,"%.2X",fx); else pr.rawBuf[j][0][0]=0;
            if (fv>=0) snprintf(pr.rawBuf[j][1],4,"%.2X",fv); else pr.rawBuf[j][1][0]=0;
          }
        }
        for (int j=0; j<efc && j<DIV_MAX_EFFECTS; j++) {
          ImGui::PushID(1000+j);
          ImGui::AlignTextToFramePadding();
          ImGui::Text("%d:",j+1);
          ImGui::SameLine();
          bool ed=false;
          ImGui::SetNextItemWidth(32.0f*dpiScale);
          ed|=ImGui::InputText("##c",pr.rawBuf[j][0],3,ImGuiInputTextFlags_CharsHexadecimal|ImGuiInputTextFlags_CharsUppercase);
          ImGui::SameLine();
          ImGui::SetNextItemWidth(32.0f*dpiScale);
          ed|=ImGui::InputText("##v",pr.rawBuf[j][1],3,ImGuiInputTextFlags_CharsHexadecimal|ImGuiInputTextFlags_CharsUppercase);
          if (ed) {
            short fx=pr.rawBuf[j][0][0]?(short)strtol(pr.rawBuf[j][0],NULL,16):-1;
            short fv=pr.rawBuf[j][1][0]?(short)strtol(pr.rawBuf[j][1],NULL,16):-1;
            pat->newData[pn.start][DIV_PAT_FX(j)]=fx;
            pat->newData[pn.start][DIV_PAT_FXVAL(j)]=fv;
            changed();
          }
          short fx=pat->newData[pn.start][DIV_PAT_FX(j)];
          if (fx>=0 && fx<=0xff) {
            ImGui::SameLine();
            const char* desc=e->getEffectDesc((unsigned char)fx,ch,true);
            ImGui::TextColored(uiColors[fxColors[fx]],"%s",desc?desc:"");
          }
          ImGui::PopID();
        }
        if (efc<DIV_MAX_EFFECTS && ImGui::SmallButton(_("+ effect column##pr"))) {
          efc++;
          pr.rawRow=-1;
        }
        ImGui::TreePop();
      }
      if (ImGui::Button(_("close##pr"))) ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
  if (!propVisible && pr.propOpen) {
    // fechou: um desfazer só para tudo o que mudou na janela
    pr.propOpen=false;
    if (pr.propChanged) {
      makeUndo(GUI_UNDO_PATTERN_EDIT,UndoRegion(pr.propOrder,pr.propChan,0,pr.propOrder,pr.propChan,len-1));
      MARK_MODIFIED;
    }
    startPreview(-1);
  }

  if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) curWindow=GUI_WINDOW_NOTHING;
  ImGui::End();
}
