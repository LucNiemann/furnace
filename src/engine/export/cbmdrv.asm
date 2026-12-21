; driver PRG do Tracker do Registro Gamer para VIC-20, PET e Plus/4 (6502). um fonte só; as linhas com ;@VIC, ;@PET ou
; ;@TED são só daquela máquina (scripts/rg-cbmdrv.py monta as três). o programa começa com uma linha de BASIC (SYS),
; desliga as interrupções e fica tocando: o timer 1 (VIA no VIC-20 e no PET, TED no Plus/4) conta o tique, olhado em
; laço (STEPS estouros de PERIOD ciclos por tique). escreve nos registradores de som a partir de IOB.
; registro:
;   00-3F vv          IOB+cmd = vv (no PET o ACR mantém o timer 1 contínuo)
;   50 vv             PET: modo do programa (vv=1): a cada estouro do T2 põe o bit do padrão no CB2 (PCR) e gira
;   40-42 6 bytes, ff VIC-20: carrega a forma de onda da voz cmd-40 (escritas a cada 16 ciclos) e põe a frequência ff
;   E0 lo hi nl nh    toca n bytes que estão em hi:lo e volta (aninhado até 8)
;   F0-FD             fim do tique; espera cmd-F0 tiques a mais
;   FE nn             fim do tique; espera nn tiques a mais
;   FF                volta ao ponto de repetição (ou acaba)
.org $1201                              ;@VIC
.org $0401                              ;@PET
.org $1001                              ;@TED
IOB = $9000                             ;@VIC
IOB = $E840                             ;@PET
IOB = $FF00                             ;@TED
T1L = $9124                             ;@VIC
T1H = $9125                             ;@VIC
ACR = $912B                             ;@VIC
IFR = $912D                             ;@VIC
IER = $912E                             ;@VIC
T1L = $E844                             ;@PET
T1H = $E845                             ;@PET
ACR = $E84B                             ;@PET
IFR = $E84D                             ;@PET
IER = $E84E                             ;@PET
PTR = $FB
CNT = $FD
DEPTH = $F9
WAIT = $FA
SC = $F8
BUF = $F0
XS = $F7
SWON = $E8                              ;@PET
PATT = $E9                              ;@PET
NL = $EA                                ;@PET
NH = $EB                                ;@PET
TT = $EC                                ;@PET
WL = $EE                                ;@PET
WH = $EF                                ;@PET
; linha de BASIC: 10 SYS <START>
  .byte LINE2 & 255, LINE2 >> 8, 10, 0, $9E
  .byte $34, $36, $32, $31, 0           ;@VIC
  .byte $31, $30, $33, $37, 0           ;@PET
  .byte $34, $31, $30, $39, 0           ;@TED
LINE2:
  .byte 0, 0
START:
  jmp INIT
; parâmetros (o exportador preenche)
LOG:
  .byte 0, 0
LOOPP:
  .byte 0, 0
PERIOD:
  .byte 0, 0
STEPS:
  .byte 1
STK:
  .byte 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
INIT:
  sei
  cld
  ldx #$FF
  txs
  lda LOG
  sta PTR
  lda LOG+1
  sta PTR+1
  lda #0
  sta DEPTH
  sta WAIT
  sta SWON                              ;@PET
  lda #$7F                              ;@VIC
  sta IER                               ;@VIC
  lda #$7F                              ;@PET
  sta IER                               ;@PET
  lda #$40                              ;@VIC
  sta ACR                               ;@VIC
  lda #$40                              ;@PET
  sta ACR                               ;@PET
  lda PERIOD                            ;@VIC
  sta T1L                               ;@VIC
  lda PERIOD+1                          ;@VIC
  sta T1H                               ;@VIC
  lda PERIOD                            ;@PET
  sta T1L                               ;@PET
  lda PERIOD+1                          ;@PET
  sta T1H                               ;@PET
  lda #0                                ;@TED
  sta $FF0A                             ;@TED
  lda PERIOD                            ;@TED
  sta $FF00                             ;@TED
  lda PERIOD+1                          ;@TED
  sta $FF01                             ;@TED
  lda #$08                              ;@TED
  sta $FF09                             ;@TED
TLOOP:
  lda STEPS
  sta SC
TW:
  lda SWON                              ;@PET
  beq TW0                               ;@PET
  lda #$20                              ;@PET
  bit IFR                               ;@PET
  beq TW0                               ;@PET
  jsr SWB                               ;@PET
TW0:                                    ;@PET
  lda #$40                              ;@VIC
  bit IFR                               ;@VIC
  beq TW                                ;@VIC
  lda T1L                               ;@VIC
  lda #$40                              ;@PET
  bit IFR                               ;@PET
  beq TW                                ;@PET
  lda T1L                               ;@PET
  lda #$08                              ;@TED
  bit $FF09                             ;@TED
  beq TW                                ;@TED
  sta $FF09                             ;@TED
  dec SC
  bne TW
  jsr TICK
  jmp TLOOP

TICK:
  lda WAIT
  beq RD
  dec WAIT
  rts
RD:
  jsr GB
  cmp #$F0
  bcs CTL
  cmp #$E0
  bne RD1
  jmp REF
RD1:
  cmp #$50                              ;@PET
  bne RD3                               ;@PET
  jsr GB                                ;@PET
  sta SWON                              ;@PET
  jmp RD                                ;@PET
RD3:
  cmp #$40
  bcc RD2
  jmp WAV
RD2:
  tax
  jsr GB
  cpx #$0B                              ;@PET
  bne WR                                ;@PET
  ora #$40                              ;@PET
WR:
  sta IOB,x
  cpx #$0A                              ;@PET
  bne WR1                               ;@PET
  sta PATT                              ;@PET
WR1:                                    ;@PET
  cpx #$08                              ;@PET
  bne WR2                               ;@PET
  sta NL                                ;@PET
WR2:                                    ;@PET
  cpx #$09                              ;@PET
  bne WR3                               ;@PET
  sta NH                                ;@PET
WR3:                                    ;@PET
  jmp RD
CTL:
  cmp #$FE
  bcc WK
  beq WN
  lda LOOPP+1
  beq FIM
  sta PTR+1
  lda LOOPP
  sta PTR
  lda #0
  sta DEPTH
  jmp RD
WK:
  sec
  sbc #$F0
  sta WAIT
  rts
WN:
  jsr GB
  sta WAIT
  rts
FIM:
  lda #0
  sta IOB+$0E                           ;@VIC
  sta IOB+$11                           ;@TED
  sta IOB+$0B                           ;@PET
FL:
  jmp FL
; VIC-20: forma de onda da voz (A = 40..42): lê os 7 bytes antes, depois as escritas no tempo certo
WAV:
  and #$03
  pha
  ldx #0
WV1:
  stx SC
  jsr GB
  ldx SC
  sta BUF,x
  inx
  cpx #7
  bne WV1
  pla
  tax
  lda #126
  sta IOB+$0A,x
  ldy #208
WD1:
  dey
  bne WD1
  ldy #208
WD2:
  dey
  bne WD2
  lda BUF
  sta IOB+$0A,x
  nop
  nop
  nop
  nop
  lda BUF+1
  sta IOB+$0A,x
  nop
  nop
  nop
  nop
  lda BUF+2
  sta IOB+$0A,x
  nop
  nop
  nop
  nop
  lda BUF+3
  sta IOB+$0A,x
  nop
  nop
  nop
  nop
  lda BUF+4
  sta IOB+$0A,x
  nop
  nop
  nop
  nop
  lda BUF+5
  sta IOB+$0A,x
  nop
  nop
  nop
  nop
  lda BUF+6
  sta IOB+$0A,x
  jmp RD
; PET, modo do programa: o bit 0 do padrão no CB2 (PCR: $C0 baixo, $E0 alto), gira o padrão e recomeça o T2 para o
; próximo bit cair 2*(N+2) ciclos depois do estouro anterior (o período do Furnace): o T2 continua contando depois de
; estourar, então o que ele marca agora diz quanto já passou (34 ciclos da leitura até a escrita entram na conta)
SWB:                                    ;@PET
  lda PATT                              ;@PET
  lsr                                   ;@PET
  bcc SW1                               ;@PET
  ora #$80                              ;@PET
SW1:                                    ;@PET
  sta PATT                              ;@PET
  lda #$C0                              ;@PET
  bcc SW2                               ;@PET
  lda #$E0                              ;@PET
SW2:                                    ;@PET
  sta $E84C                             ;@PET
  lda NL                                ;@PET
  asl                                   ;@PET
  sta WL                                ;@PET
  lda NH                                ;@PET
  rol                                   ;@PET
  sta WH                                ;@PET
  lda WL                                ;@PET
  sec                                   ;@PET
  sbc #31                               ;@PET
  sta WL                                ;@PET
  lda WH                                ;@PET
  sbc #0                                ;@PET
  sta WH                                ;@PET
  lda $E848                             ;@PET
  sta TT                                ;@PET
  lda $E849                             ;@PET
  sta TT+1                              ;@PET
  clc                                   ;@PET
  lda TT                                ;@PET
  adc WL                                ;@PET
  sta $E848                             ;@PET
  lda TT+1                              ;@PET
  adc WH                                ;@PET
  sta $E849                             ;@PET
  rts                                   ;@PET
; trecho repetido: guarda ponteiro e contador e vai para hi:lo
REF:
  jsr GB
  sta BUF
  jsr GB
  sta BUF+1
  jsr GB
  sta BUF+2
  jsr GB
  sta BUF+3
  lda DEPTH
  asl
  asl
  tax
  lda PTR
  sta STK,x
  lda PTR+1
  sta STK+1,x
  lda CNT
  sta STK+2,x
  lda CNT+1
  sta STK+3,x
  inc DEPTH
  lda BUF+2
  sta CNT
  lda BUF+3
  sta CNT+1
  lda BUF
  sta PTR
  lda BUF+1
  sta PTR+1
  jmp RD
; um byte do registro em A (no fim de um trecho repetido, volta)
GB:
  ldy #0
  lda (PTR),y
  inc PTR
  bne GB1
  inc PTR+1
GB1:
  ldy DEPTH
  beq GB9
  pha
  lda CNT
  bne GB2
  dec CNT+1
GB2:
  dec CNT
  lda CNT
  ora CNT+1
  bne GB8
  stx XS
  dec DEPTH
  lda DEPTH
  asl
  asl
  tax
  lda STK,x
  sta PTR
  lda STK+1,x
  sta PTR+1
  lda STK+2,x
  sta CNT
  lda STK+3,x
  sta CNT+1
  ldx XS
GB8:
  pla
GB9:
  rts
DRVEND:
