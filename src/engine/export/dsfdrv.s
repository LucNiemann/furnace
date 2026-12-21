@ driver DSF do Tracker do Registro Gamer (ARM7 do som do Dreamcast)
@ lê o registro de comandos (bytes) e escreve nos registradores do AICA ($800000 para o ARM); o tique é contado em
@ amostras de 44100 Hz com o timer A do AICA, sem interrupção: o ARM espera olhando o bit do timer A em SCIPD. cada
@ espera conta a partir do fim da anterior (o contador do timer diz quanto já passou), então não acumula atraso; a
@ fração de amostra de cada tique fica num acumulador 16.16.
@ comandos (como os do SSF):
@   $00-$0B ii hh ll   escreve hh:ll no registrador $800000 + ((cmd<<8)|ii)*4
@   $E0 a0 a1 a2 nl nh toca nh:nl bytes de comandos que estão em a2:a1:a0 e volta (pode aninhar)
@   $F0-$FD            fim do tique, e espera mais cmd-$F0 tiques
@   $FE nn             fim do tique, e espera mais nn tiques
@   $FF                volta ao ponto de loop (ou para, se não tiver)
@ cabeçalho em $40: endereço do registro, endereço do loop (0 = sem loop), amostras por tique (16.16)
@ (o ARM7DI do Dreamcast é ARMv3: sem LDRH/STRH; os registradores do AICA são lidos e escritos em 32 bits)
@ montar: sh scripts/rg-mkdrv-arm.sh src/engine/export/dsfdrv.s 0 dsfDriver src/engine/export/dsfdrv.inc "..."
  .syntax unified
  .arm
  .global _start
  .text
_start:
  b start
  b halt
  b halt
  b halt
  b halt
  b halt
  b halt
  b halt
  .space 0x40-(.-_start)
hdr_log:  .word 0
hdr_loop: .word 0
hdr_spt:  .word 0x02DF0000
  .space 0x60-(.-_start)
@ r4 = registradores do AICA, r9 = registradores comuns ($802800), r5 = comando, r6 = fim do trecho chamado
@ ($FFFFFFFF fora de chamada), r7 = acumulador da fração de amostra, r8 = amostras por tique (16.16)
start:
  mov sp, #0xF000
  mov r4, #0x800000
  add r9, r4, #0x2800
  mov r0, #0
  str r0, [r9, #0x9C]      @ SCIEB: sem interrupções
  str r0, [r9, #0x90]      @ timer A: escala 1 amostra, contador 0
  ldr r0, =0x7FF
  str r0, [r9, #0xA4]      @ SCIRE: limpa o que estiver pendente
  mov r7, #0
  ldr r8, hdr_spt
  ldr r5, hdr_log
  mvn r6, #0
cmd:
  cmp r5, r6
  bne fetch
  pop {r5, r6}
  b cmd
fetch:
  ldrb r0, [r5], #1
  cmp r0, #0xE0
  blo reg
  beq call
  cmp r0, #0xFE
  beq waitn
  bhi doloop
  cmp r0, #0xF0
  blo cmd
  sub r0, r0, #0xEF
  b ticks
waitn:
  ldrb r0, [r5], #1
  add r0, r0, #1
  b ticks
reg:
  ldrb r1, [r5], #1
  orr r0, r1, r0, lsl #8
  ldrb r1, [r5], #1
  ldrb r2, [r5], #1
  orr r1, r2, r1, lsl #8
  add r0, r4, r0, lsl #2
  str r1, [r0]
  b cmd
call:
  ldrb r1, [r5]
  ldrb r2, [r5, #1]
  orr r1, r1, r2, lsl #8
  ldrb r2, [r5, #2]
  orr r1, r1, r2, lsl #16
  ldrb r2, [r5, #3]
  ldrb r3, [r5, #4]
  orr r2, r2, r3, lsl #8
  add r5, r5, #5
  push {r5, r6}
  mov r5, r1
  add r6, r1, r2
  b cmd
@ r0 = tiques a esperar: soma as amostras de cada tique
ticks:
  mov r2, #0
tl:
  add r7, r7, r8
  add r2, r2, r7, lsr #16
  lsl r7, r7, #16
  lsr r7, r7, #16
  subs r0, r0, #1
  bne tl
  cmp r2, #0
  beq cmd
@ espera r2 amostras contadas do fim da espera anterior (quando o timer passou de $FF: o contador diz quanto já passou)
  ldr r3, [r9, #0x90]
  and r3, r3, #0xFF
wl:
  cmp r2, #256
  movhi r0, #256
  movls r0, r2
  sub r2, r2, r0
  rsb r0, r0, #256
  add r0, r0, r3
  cmp r0, #255
  movhi r0, #255
  mov r3, #0x40
  str r3, [r9, #0xA4]      @ SCIRE: limpa o timer A
  str r0, [r9, #0x90]
poll:
  ldr r3, [r9, #0xA0]       @ SCIPD
  tst r3, #0x40
  beq poll
  cmp r2, #0
  beq cmd
  ldr r3, [r9, #0x90]
  and r3, r3, #0xFF
  b wl
doloop:
  ldr r0, hdr_loop
  cmp r0, #0
  beq halt
  mov r5, r0
  mvn r6, #0
  mov sp, #0xF000
  b cmd
halt:
  b halt
  .ltorg
