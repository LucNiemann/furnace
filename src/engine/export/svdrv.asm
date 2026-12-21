; driver da ROM do Watara Supervision do Tracker do Registro Gamer (65C02 a 4 MHz; só usa instruções do 6502).
; fica no fim do último banco ($C000-$FFFF, fixo); o registro ocupa bancos seguidos de 16 KB, lidos pela janela
; $8000-$BFFF (o banco vai em $2026, bits 5-7); as amostras ficam nos primeiros bancos, onde o DMA as lê.
; sem interrupções: o tique é contado em ciclos. ler um byte custa sempre o mesmo (os caminhos são igualados) e cada
; tique termina com F0 e uma espera em voltas de 27 ciclos que o exportador calcula do que o tique escreve; o tempo dos
; trechos repetidos (que depende da compressão) vira uma dívida em voltas que sai da espera seguinte.
; montar: python3 scripts/rg-asm6502.py src/engine/export/svdrv.asm svDriver "comentário" > src/engine/export/svdrv.inc
;
; registro:
;   00-3F vv          $2000+cmd = vv (som: $2010-$202A)
;   F0 lo hi          fim do tique: espera hi:lo voltas de 27 ciclos (menos a dívida)
;   E0 a0 a1 a2 nl nh toca n bytes que estão no deslocamento a do registro e volta (aninhado até 8)
;   FF                volta ao ponto de repetição (ou acaba)
; ciclos (o exportador usa os mesmos): escrita 178, tique 293 + 27n
.org $FE00
PTR = $10
CNT = $12
DEPTH = $14
TMP = $15
REG = $16
NL = $17
NH = $18
DEBT = $19
BUF = $1B
BANKV = $1F
STK = $20
INIT:
  sei
  cld
  ldx #$FF
  txs
  lda #0
  sta BUF
  sta BUF+1
  sta BUF+2
  jsr SETP
  lda #0
  sta DEPTH
  sta DEBT
  sta DEBT+1
  jmp MAIN
; parâmetros (o exportador preenche)
WIN0V:
  .byte 0
LOOPP:
  .byte 0, 0, 0
LOOPON:
  .byte 0
REFK:
  .byte 27
MAIN:
  jsr GB
  cmp #$40
  bcs C2
  sta REG
  jsr GB
  ldx REG
  sta $2000,x
  jmp MAIN
C2:
  cmp #$F0
  beq WT
  cmp #$E0
  bne C3
  jmp REF
C3:
  cmp #$FF
  bne MAIN
  jmp DOLP
; fim do tique: espera n voltas, menos a dívida dos trechos repetidos
WT:
  jsr GB
  sta NL
  jsr GB
  sta NH
  sec
  lda NL
  sbc DEBT
  sta NL
  lda NH
  sbc DEBT+1
  sta NH
  bcc WNEG
  ora NL
  beq WZERO
  lda #0
  sta DEBT
  sta DEBT+1
WL:
  lda NL
  bne W2
  dec NH
  jmp W1
W2:
  nop
  nop
  bit TMP
W1:
  dec NL
  lda NL
  ora NH
  bne WL
  jmp MAIN
WZERO:
  sta DEBT
  sta DEBT+1
  jmp MAIN
WNEG:
  sec
  lda #0
  sbc NL
  sta DEBT
  lda #0
  sbc NH
  sta DEBT+1
  jmp MAIN
DOLP:
  lda LOOPON
  beq FIM
  lda LOOPP
  sta BUF
  lda LOOPP+1
  sta BUF+1
  lda LOOPP+2
  sta BUF+2
  jsr SETP
  lda #0
  sta DEPTH
  jmp MAIN
FIM:
  lda #0
  sta $2012
  sta $2016
  sta $2029
  sta $201C
FL:
  jmp FL
; trecho repetido: a dívida cresce REFK = 27 voltas (729 ciclos: o E0 com os 6 bytes e o fim do trecho); guarda onde
; estava e vai para o deslocamento a
REF:
  clc
  lda DEBT
  adc REFK
  sta DEBT
  lda DEBT+1
  adc #0
  sta DEBT+1
  nop
  nop
  nop
  nop
  nop
  nop
  nop
  bit TMP
  jsr GB
  sta BUF
  jsr GB
  sta BUF+1
  jsr GB
  sta BUF+2
  jsr GB
  sta NL
  jsr GB
  sta NH
  lda DEPTH
  asl
  asl
  clc
  adc DEPTH
  tax
  lda PTR
  sta STK,x
  lda PTR+1
  sta STK+1,x
  lda BANKV
  sta STK+2,x
  lda CNT
  sta STK+3,x
  lda CNT+1
  sta STK+4,x
  inc DEPTH
  lda NL
  sta CNT
  lda NH
  sta CNT+1
  jsr SETP
  jmp MAIN
; deslocamento linear BUF..BUF+2 -> PTR ($8000 + os 14 bits de baixo) e banco (WIN0 + o resto; no máximo 8 bancos)
SETP:
  lda BUF
  sta PTR
  lda BUF+1
  and #$3F
  ora #$80
  sta PTR+1
  lda BUF+2
  lsr
  lda BUF+1
  and #$C0
  ror
  clc
  adc WIN0V
  sta BANKV
  sta $2026
  rts
; um byte do registro em A; custa sempre o mesmo, menos no fim de um trecho (que o E0 paga)
GB:
  ldx #0
  lda (PTR,x)
  sta TMP
  inc PTR
  bne GA
  inc PTR+1
  lda PTR+1
  cmp #$C0
  beq GBK
  jmp GB0
GA:
  nop
  nop
  nop
  nop
  bit TMP
  jmp GB0
GBK:
  lda #$80
  sta PTR+1
  lda BANKV
  clc
  adc #$20
  sta BANKV
  sta $2026
GB0:
  ldy DEPTH
  bne GR
  bit TMP
  bit TMP
  bit TMP
  bit TMP
  bit TMP
  bit TMP
  bit TMP
  bit TMP
  bit TMP
  lda TMP
  rts
GR:
  lda CNT
  bne GC
  dec CNT+1
  jmp GD
GC:
  nop
  nop
  bit TMP
GD:
  dec CNT
  lda CNT
  ora CNT+1
  beq GE
  lda TMP
  rts
GE:
  dec DEPTH
  lda DEPTH
  asl
  asl
  clc
  adc DEPTH
  tax
  lda STK,x
  sta PTR
  lda STK+1,x
  sta PTR+1
  lda STK+2,x
  sta BANKV
  sta $2026
  lda STK+3,x
  sta CNT
  lda STK+4,x
  sta CNT+1
  lda TMP
  rts
NMIV:
  rti
DRVEND:
