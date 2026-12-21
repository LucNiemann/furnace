; driver WSR do Tracker do Registro Gamer (WonderSwan, NEC V30MZ)
; lê o registro de comandos (bytes, na ROM) e escreve nas portas de som e na RAM das ondas. a interrupção do timer
; de HBlank (12000 Hz: uma por linha) conta os tiques (acumulador 16.16 de linhas por tique) e toca o PCM do canal 2
; (modo voz: um byte por linha na porta 89h, andando no sample com passo 16.16, então qualquer taxa sai certa).
; comandos:
;   $00-$3F vv          escreve vv na porta 80h+cmd ($8F também muda a base das ondas)
;   $40-$7F vv          escreve vv na RAM das ondas: base + cmd-$40
;   $80 a0 a1 a2 n0 n1 n2 l0 l1 l2 m0 m1 m2   PCM: toca o sample em a2:a1:a0 (endereço linear), n amostras; loop em l
;                       com m amostras (m=0: sem loop)
;   $81 f0 f1 f2        PCM: passo por linha (16.16: f2 inteiro, f1:f0 fração)
;   $82                 PCM: para
;   $E0 a0 a1 a2 nl nh  toca nh:nl bytes de comandos que estão em a2:a1:a0 (linear) e volta (pode aninhar)
;   $F0-$FD             fim do tique, e espera mais cmd-$F0 tiques
;   $FE nn              fim do tique, e espera mais nn tiques
;   $FF                 volta ao ponto de loop (ou para, se não tiver)
; cabeçalho (em +4, o exportador preenche): registro (linear, 3 bytes), loop (3 bytes, 0 = sem), linhas por tique (16.16)
; montar: python3 scripts/rg-nasminc.py src/engine/export/wsrdrv.asm wsrDriver "..." (o exportador põe o driver no fim da ROM, antes do rodapé, num
; endereço múltiplo de 16; CS = endereço/16, IP = 0)
  cpu 186
  bits 16
  org 0

  jmp near start
  nop
hdr_log:  db 0,0,0
hdr_loop: db 0,0,0
hdr_lpt:  dd 0x00C80000

; variáveis na RAM (segmento 0)
V_TICKS  equ 0x0200   ; tiques prontos (a interrupção soma)
V_ACC    equ 0x0202   ; acumulador de linhas (32 bits)
V_LPT    equ 0x0206   ; linhas por tique (32 bits)
V_PON    equ 0x020A   ; PCM tocando
V_POFF   equ 0x020C   ; posição do PCM: offset, segmento, fração
V_PSEG   equ 0x020E
V_PFR    equ 0x0210
V_STFR   equ 0x0212   ; passo: fração, inteiro
V_STIN   equ 0x0214
V_REM    equ 0x0216   ; amostras que faltam (32 bits)
V_LOFF   equ 0x021A   ; loop: offset, segmento, tamanho (32 bits; 0 = sem loop)
V_LSEG   equ 0x021C
V_LLEN   equ 0x021E
V_WBASE  equ 0x0222   ; base das ondas na RAM
V_CNT    equ 0x0224   ; bytes que faltam no trecho chamado
V_DEPTH  equ 0x0226   ; profundidade das chamadas (0 = fora)
V_LOOPF  equ 0x0228   ; tem loop
IVT_HB   equ (0x20+7)*4

start:
  cli
  ; só a música 0 (AX = número da música): as outras ficam em silêncio, para o player não achar 256 cópias
  or ax,ax
  jz song0
quiet:
  jmp quiet
song0:
  xor ax,ax
  mov ds,ax
  mov es,ax
  mov ss,ax
  mov sp,0x2000
  mov di,0x0200
  mov cx,0x40
  rep stosw
  mov word [IVT_HB],isr
  mov [IVT_HB+2],cs
  mov ax,[cs:hdr_lpt]
  mov [V_LPT],ax
  mov ax,[cs:hdr_lpt+2]
  mov [V_LPT+2],ax
  mov al,0x20
  out 0xB0,al         ; base dos vetores de interrupção
  mov ax,1
  out 0xA4,ax         ; timer de HBlank: a cada linha
  mov al,0x03
  out 0xA2,al         ; liga, repetindo
  mov al,0xFF
  out 0xB6,al
  mov al,0x80
  out 0xB2,al         ; só a interrupção do timer de HBlank
  ; ponteiro do registro em DS:SI
  mov bx,hdr_log
  call linptr
  sti

cmd:
  ; fim de um trecho chamado: volta
  cmp word [es:V_DEPTH],0
  je fetch
  cmp word [es:V_CNT],0
  jne fetch
  pop word [es:V_CNT]
  pop si
  pop ds
  dec word [es:V_DEPTH]
  jmp cmd
fetch:
  call getb
  cmp al,0x40
  jb port
  cmp al,0x80
  jb wave
  cmp al,0x80
  je pcmon
  cmp al,0x81
  je pcmstep
  cmp al,0x82
  je pcmoff
  cmp al,0xE0
  je call_
  cmp al,0xFE
  je waitn
  ja doloop
  cmp al,0xF0
  jb cmd
  sub al,0xEF
  xor ah,ah
  jmp ticks
waitn:
  call getb
  xor ah,ah
  inc ax
  jmp ticks
port:
  mov dl,al
  add dl,0x80
  xor dh,dh
  call getb
  out dx,al
  cmp dl,0x8F
  jne cmd
  xor ah,ah
  mov cl,6
  shl ax,cl
  mov [es:V_WBASE],ax
  jmp cmd
wave:
  and al,0x3F
  xor ah,ah
  mov di,ax
  add di,[es:V_WBASE]
  call getb
  mov [es:di],al
  jmp cmd
pcmon:
  cli
  mov word [es:V_PON],0
  sti
  call get3            ; início
  call lin2so
  mov [es:V_POFF],bx
  mov [es:V_PSEG],dx
  call get3            ; tamanho
  mov [es:V_REM],bx
  mov [es:V_REM+2],dx
  call get3            ; loop
  call lin2so
  mov [es:V_LOFF],bx
  mov [es:V_LSEG],dx
  call get3
  mov [es:V_LLEN],bx
  mov [es:V_LLEN+2],dx
  mov word [es:V_PFR],0
  cli
  mov word [es:V_PON],1
  sti
  jmp cmd
pcmstep:
  call getb
  mov bl,al
  call getb
  mov bh,al            ; bx = fração
  push bx
  call getb
  pop bx
  xor ah,ah
  cli
  mov [es:V_STFR],bx
  mov [es:V_STIN],ax
  sti
  jmp cmd
pcmoff:
  mov word [es:V_PON],0
  jmp cmd
call_:
  call get3            ; dx:bx = endereço linear
  push dx
  push bx
  call getb
  mov cl,al
  call getb
  mov ch,al            ; cx = tamanho
  pop bx
  pop dx
  push ds
  push si
  push word [es:V_CNT]
  inc word [es:V_DEPTH]
  mov [es:V_CNT],cx
  call lin2so
  mov ds,dx
  mov si,bx
  jmp cmd
; ax = tiques a esperar
ticks:
  mov cx,ax
tw:
  cmp word [es:V_TICKS],0
  je tw
  dec word [es:V_TICKS]
  loop tw
  jmp cmd
doloop:
  mov bx,hdr_loop
  cmp byte [cs:bx],0
  jne dl1
  cmp word [cs:bx+1],0
  je halt
dl1:
  call linptr
  mov word [es:V_DEPTH],0
  mov sp,0x2000
  jmp cmd
halt:
  mov word [es:V_PON],0
hl:
  jmp hl

; lê o endereço linear de 3 bytes em CS:BX para DS:SI
linptr:
  mov ax,[cs:bx]
  mov dl,[cs:bx+2]
  xor dh,dh
  mov bx,ax
  call lin2so
  mov ds,dx
  mov si,bx
  ret
; dx:bx linear (20 bits) -> dx = segmento, bx = offset (0-15)
lin2so:
  mov ax,bx
  mov cl,4
  shr ax,cl
  mov cl,12
  shl dx,cl
  or dx,ax
  and bx,0x0F
  ret
; próximo byte do registro (DS:SI), normalizando a cada 32 KB
getb:
  lodsb
  cmp word [es:V_DEPTH],0
  je gb0
  dec word [es:V_CNT]
gb0:
  test si,0x8000
  jz gb1
  and si,0x7FFF
  push ax
  mov ax,ds
  add ax,0x800
  mov ds,ax
  pop ax
gb1:
  ret
; 3 bytes -> dx:bx
get3:
  call getb
  mov bl,al
  call getb
  mov bh,al
  call getb
  xor ah,ah
  mov dx,ax
  ret

; interrupção do timer de HBlank (12000 Hz)
isr:
  push ax
  push bx
  push ds
  push es
  xor ax,ax
  mov ds,ax
  ; tiques: acumula 1.0 linha e conta um tique a cada "linhas por tique"
  add word [V_ACC+2],1
  mov ax,[V_ACC]
  cmp ax,[V_LPT]
  mov ax,[V_ACC+2]
  sbb ax,[V_LPT+2]
  jb nt
  mov [V_ACC+2],ax
  mov ax,[V_ACC]
  sub ax,[V_LPT]
  mov [V_ACC],ax
  inc word [V_TICKS]
nt:
  cmp word [V_PON],0
  je ie
  les bx,[V_POFF]
  mov al,[es:bx]
  out 0x89,al
  ; anda: fração e inteiro do passo
  mov ax,[V_PFR]
  add ax,[V_STFR]
  mov [V_PFR],ax
  mov ax,[V_STIN]
  adc ax,0
  add [V_POFF],ax
  sub [V_REM],ax
  sbb word [V_REM+2],0
  jg pn            ; ainda falta (positivo)
  jl pe
  cmp word [V_REM],0
  jne pn
pe:
  ; fim: volta ao loop, se tiver
  mov ax,[V_LLEN]
  or ax,[V_LLEN+2]
  jz ps
  mov ax,[V_LOFF]
  mov [V_POFF],ax
  mov ax,[V_LSEG]
  mov [V_PSEG],ax
  mov ax,[V_LLEN]
  mov [V_REM],ax
  mov ax,[V_LLEN+2]
  mov [V_REM+2],ax
  jmp ie
ps:
  mov word [V_PON],0
  jmp ie
pn:
  ; mantém o offset abaixo de 8000h
  test word [V_POFF],0x8000
  jz ie
  and word [V_POFF],0x7FFF
  add word [V_PSEG],0x800
ie:
  mov al,0x80
  out 0xB6,al
  pop es
  pop ds
  pop bx
  pop ax
  iret
