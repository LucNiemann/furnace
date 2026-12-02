; driver SPC do Registro Gamer, segunda parte (no topo da RAM, $F808): vibrato feito pelo próprio driver.
; estado de cada voz em LFOS+voz*8: +0 ligado, +1/+2 tabela (64 alturas de 2 bytes), +3 velocidade, +4 fração (1/256),
; +5 posição (0-63), +6 acumulador da fração, +7 "primeiro tique" (escreve sem andar)
; $86 tl th vel fração pos acum: liga o vibrato desta voz · $87: desliga (a altura fica a última escrita)
LFOS = $0100
LT1 = $21
LPL = $22
LPH = $23
LY = $24
.org $F808
LFOON:
  mov a,SIDX
  asl a
  asl a
  asl a
  inc a
  mov LY,a
  mov LT1,#6
lfl:
  call !GB
  mov y,LY
  mov !LFOS+y,a
  inc LY
  dbnz LT1,lfl
  mov y,LY
  mov a,#1
  mov !LFOS+y,a
  mov a,LY
  setc
  sbc a,#7
  mov y,a
  mov a,#1
  mov !LFOS+y,a
  ret
LFOOFF:
  mov a,SIDX
  asl a
  asl a
  asl a
  mov y,a
  mov a,#0
  mov !LFOS+y,a
  ret
LFO:
  mov a,SIDX
  cmp a,#8
  bcs lret
  asl a
  asl a
  asl a
  mov y,a
  mov a,!LFOS+y
  beq lret
  mov a,!LFOS+7+y
  beq lstep
  mov a,#0
  mov !LFOS+7+y,a
  bra lwr
lstep:
  mov a,!LFOS+4+y
  mov LT1,a
  mov a,!LFOS+6+y
  clrc
  adc a,LT1
  mov !LFOS+6+y,a
  mov a,!LFOS+5+y
  adc a,#0
  mov LT1,a
  mov a,!LFOS+3+y
  clrc
  adc a,LT1
  and a,#63
  mov !LFOS+5+y,a
lwr:
  mov a,!LFOS+1+y
  mov LPL,a
  mov a,!LFOS+2+y
  mov LPH,a
  mov a,!LFOS+5+y
  asl a
  mov LT1,a
  mov a,SIDX
  asl a
  asl a
  asl a
  asl a
  or a,#2
  mov $F2,a
  mov y,LT1
  mov a,[LPL]+y
  mov $F3,a
  inc $F2
  inc y
  mov a,[LPL]+y
  mov $F3,a
lret:
  ret
