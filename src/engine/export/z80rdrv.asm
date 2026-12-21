; driver de ROM/programa Z80 do Tracker do Registro Gamer: Casio PV-1000 (cartucho, ;@PV) e Enterprise 64/128
; (programa EXOS tipo 5, ;@EP). Sem rotina de interrupção: o tique é contado em ciclos. Cada tique termina com F0 e
; uma espera que o exportador calcula a partir do que o tique escreve. Ler um byte custa sempre o mesmo (o caminho
; fora de trecho repetido é encompridado), e o tempo dos trechos repetidos (E0 e a volta no fim dele), que depende de
; como o registro foi comprimido, vira uma dívida em voltas que sai da espera seguinte: assim o mesmo tique gera sempre
; os mesmos bytes (a compressão acha as repetições) e o tempo não escorrega.
; montar: python3 scripts/rg-z80rdrv.py (gera z80rdrv_pv.inc e z80rdrv_ep.inc)
;
; registro:
;   00-3F vv          porta PORTA+cmd = vv (PV-1000: F8-FB; Enterprise/DAVE: A0-AF)
;   F0 lo hi          fim do tique: espera hi:lo voltas de 26 ciclos
;   E0 lo hi nl nh    toca n bytes que estão em hi:lo e volta (aninhado até 8)
;   FF                volta ao ponto de repetição (ou acaba)
;
; ciclos (o exportador usa os mesmos números): GB 162 (o fim de um trecho custa 163 a mais, pago pelo E0);
; escrita 79, tique 174+26n (sem contar os GB); E0 inteiro (com os 5 GB e o fim do trecho) = 55 voltas de 26

PORTA: equ $f8                           ;@PV
PORTA: equ $a0                           ;@EP
VARS: equ $bf00
PTR: equ VARS
CNT: equ VARS+2
DEPTH: equ VARS+4
T1: equ VARS+5
DEBT: equ VARS+6
STK: equ VARS+8

        org $0000                       ;@PV
        org $0100                       ;@EP

INIT:   di
        ld sp,$c000                     ;@PV
        ld sp,$0100                     ;@EP
        jr init_

; parâmetros (o exportador preenche)
LOG:    defw 0
LOOPP:  defw 0
        defb "Registro Gamer"

init_:  ld hl,(LOG)
        ld (PTR),hl
        xor a
        ld (DEPTH),a
        ld hl,0
        ld (DEBT),hl
main:   call GB
        cp $40
        jr nc,c2
        add a,PORTA             ; 00-3F: porta
        ld (T1),a
        call GB
        ld b,a
        ld a,(T1)
        ld c,a
        out (c),b
        jr main
c2:     cp $e0
        jp z,ref
        cp $f0
        jr z,wt
        cp $ff
        jr z,dolp
        jr main
wt:     call GB                 ; fim do tique: espera
        push af
        call GB
        ld h,a
        pop af
        ld l,a
        ld de,(DEBT)            ; a dívida dos trechos sai da espera
        or a
        sbc hl,de
        jr c,wneg
        jr z,wneg
        ld de,0
        ld (DEBT),de
wl:     dec hl
        ld a,h
        or l
        jr nz,wl
        jr main
wneg:   ex de,hl                ; a dívida passa da espera: o que sobra fica para o próximo tique
        ld hl,0
        or a
        sbc hl,de
        ld (DEBT),hl
        jp main
dolp:   ld hl,(LOOPP)
        ld a,h
        or l
        jr z,fim
        ld (PTR),hl
        xor a
        ld (DEPTH),a
        jp main
fim:
        ld a,$3f                ;@PV
        out ($f8),a             ;@PV
        out ($f9),a             ;@PV
        out ($fa),a             ;@PV
        xor a                   ;@EP
        ld b,8                  ;@EP
        ld c,$a8                ;@EP
fz:     out (c),a               ;@EP
        inc c                   ;@EP
        djnz fz                 ;@EP
fl:     jr fl

; trecho repetido: guarda onde estava e vai para hi:lo
ref:    ld hl,(DEBT)            ; este trecho custa 55 voltas (com o byte E0, os 4 do endereço e o fim dele)
        ld de,55
        add hl,de
        ld (DEBT),hl
        nop
        nop
        nop
        nop
        nop
        nop
        nop
        nop
        nop
        nop
        nop
        nop
        call GB
        ld (T1),a
        call GB
        push af
        call GB
        push af
        call GB                 ; nh
        ld b,a
        pop af                  ; nl
        ld c,a
        push bc
        ld a,(DEPTH)            ; empilha ponteiro e contador (4 bytes)
        add a,a
        add a,a
        ld e,a
        ld d,0
        ld hl,STK
        add hl,de
        ld de,(PTR)
        ld (hl),e
        inc hl
        ld (hl),d
        inc hl
        ld de,(CNT)
        ld (hl),e
        inc hl
        ld (hl),d
        ld a,(DEPTH)
        inc a
        ld (DEPTH),a
        pop bc
        ld (CNT),bc
        pop af                  ; hi
        ld h,a
        ld a,(T1)
        ld l,a
        ld (PTR),hl
        jp main

; um byte do registro em A (no fim de um trecho repetido, volta)
GB:     ld hl,(PTR)
        ld a,(hl)
        inc hl
        ld (PTR),hl
        ld c,a
        ld a,(DEPTH)
        or a
        jr z,gb0
        ld hl,(CNT)
        dec hl
        ld (CNT),hl
        ld a,h
        or l
        jr nz,gb9
        ld a,(DEPTH)            ; acabou o trecho: volta
        dec a
        ld (DEPTH),a
        add a,a
        add a,a
        ld e,a
        ld d,0
        ld hl,STK
        add hl,de
        ld e,(hl)
        inc hl
        ld d,(hl)
        inc hl
        ld (PTR),de
        ld e,(hl)
        inc hl
        ld d,(hl)
        ld (CNT),de
        jr gb9
gb0:    ld a,(DEPTH)            ; fora de trecho: espera para custar o mesmo que dentro (162)
        ld a,(DEPTH)
        ld a,(DEPTH)
        nop
        nop
        inc de
gb9:    ld a,c
        ret
DRVEND:
