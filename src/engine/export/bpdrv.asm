; driver de beeper do ZX Spectrum (ZXAYEMUL sem rotina de interrupção) do Tracker do Registro Gamer (Z80).
; o motor de 6 vozes do Furnace ("pulse interleaving"): cada passo atualiza uma voz (acumulador de 16 bits; quando
; transborda, soma a largura do pulso no contador C) e põe o bit do beeper ligado enquanto C não zera. 6 passos de
; 124 ciclos + 56 de laço = 800 ciclos por volta; o exportador converte as frequências e as larguras para esse passo.
; entre as voltas lê o registro: cada tique diz quantas voltas tocar. o player do AY chama INIT e ele nunca volta
; (interrupções desligadas), como as músicas de beeper do Spectrum.
; montar: python3 scripts/rg-z80inc.py src/engine/export/bpdrv.asm bpDriver "comentário"
;
; registro:
;   00-05 lo hi       frequência da voz cmd
;   10-15 vv          largura do pulso da voz cmd-10h (0 = calada)
;   F0 lo hi          toca hi:lo voltas (o tique)
;   E0 lo hi nl nh    toca n bytes que estão em hi:lo e volta (aninhado até 8)
;   FF                volta ao ponto de repetição (ou acaba)

        org $4100

INIT:   jp init_

; parâmetros (o exportador preenche)
LOG:    defw 0
LOOPP:  defw 0

; estado
PTR:    defw 0
CNT:    defw 0
ITER:   defw 0
DEPTH:  defb 0
T1:     defb 0
ACC0:   defw 0
ACC1:   defw 0
ACC2:   defw 0
ACC3:   defw 0
ACC4:   defw 0
ACC5:   defw 0
STK:    defs 32
FTAB:   defw F0+1, F1+1, F2+1, F3+1, F4+1, F5+1
DTAB:   defw D0+1, D1+1, D2+1, D3+1, D4+1, D5+1

init_:  di
        ld hl,(LOG)
        ld (PTR),hl
        xor a
        ld (DEPTH),a
        ld c,0
main:   push bc
        call CMDS
        pop bc
loop:
; voz 1
        ld hl,(ACC0)          ; 16
F0:      ld de,0                 ; 10  frequência (o exportador/registro escreve aqui)
        add hl,de               ; 11
        ld (ACC0),hl          ; 16
        sbc a,a                 ; 4   transbordou: soma o pulso
D0:      and 0                   ; 7   largura do pulso em passos (0 = voz calada)
        add a,c                 ; 4
        ld c,a                  ; 4
        neg                     ; 8   saída ligada enquanto houver pulso
        sbc a,a                 ; 4
        and $10                 ; 7
        out ($fe),a             ; 11
        ld a,c                  ; 4
        sub 1                   ; 7
        adc a,0                 ; 7
        ld c,a                  ; 4   = 124 ciclos
; voz 2
        ld hl,(ACC1)          ; 16
F1:      ld de,0                 ; 10  frequência (o exportador/registro escreve aqui)
        add hl,de               ; 11
        ld (ACC1),hl          ; 16
        sbc a,a                 ; 4   transbordou: soma o pulso
D1:      and 0                   ; 7   largura do pulso em passos (0 = voz calada)
        add a,c                 ; 4
        ld c,a                  ; 4
        neg                     ; 8   saída ligada enquanto houver pulso
        sbc a,a                 ; 4
        and $10                 ; 7
        out ($fe),a             ; 11
        ld a,c                  ; 4
        sub 1                   ; 7
        adc a,0                 ; 7
        ld c,a                  ; 4   = 124 ciclos
; voz 3
        ld hl,(ACC2)          ; 16
F2:      ld de,0                 ; 10  frequência (o exportador/registro escreve aqui)
        add hl,de               ; 11
        ld (ACC2),hl          ; 16
        sbc a,a                 ; 4   transbordou: soma o pulso
D2:      and 0                   ; 7   largura do pulso em passos (0 = voz calada)
        add a,c                 ; 4
        ld c,a                  ; 4
        neg                     ; 8   saída ligada enquanto houver pulso
        sbc a,a                 ; 4
        and $10                 ; 7
        out ($fe),a             ; 11
        ld a,c                  ; 4
        sub 1                   ; 7
        adc a,0                 ; 7
        ld c,a                  ; 4   = 124 ciclos
; voz 4
        ld hl,(ACC3)          ; 16
F3:      ld de,0                 ; 10  frequência (o exportador/registro escreve aqui)
        add hl,de               ; 11
        ld (ACC3),hl          ; 16
        sbc a,a                 ; 4   transbordou: soma o pulso
D3:      and 0                   ; 7   largura do pulso em passos (0 = voz calada)
        add a,c                 ; 4
        ld c,a                  ; 4
        neg                     ; 8   saída ligada enquanto houver pulso
        sbc a,a                 ; 4
        and $10                 ; 7
        out ($fe),a             ; 11
        ld a,c                  ; 4
        sub 1                   ; 7
        adc a,0                 ; 7
        ld c,a                  ; 4   = 124 ciclos
; voz 5
        ld hl,(ACC4)          ; 16
F4:      ld de,0                 ; 10  frequência (o exportador/registro escreve aqui)
        add hl,de               ; 11
        ld (ACC4),hl          ; 16
        sbc a,a                 ; 4   transbordou: soma o pulso
D4:      and 0                   ; 7   largura do pulso em passos (0 = voz calada)
        add a,c                 ; 4
        ld c,a                  ; 4
        neg                     ; 8   saída ligada enquanto houver pulso
        sbc a,a                 ; 4
        and $10                 ; 7
        out ($fe),a             ; 11
        ld a,c                  ; 4
        sub 1                   ; 7
        adc a,0                 ; 7
        ld c,a                  ; 4   = 124 ciclos
; voz 6
        ld hl,(ACC5)          ; 16
F5:      ld de,0                 ; 10  frequência (o exportador/registro escreve aqui)
        add hl,de               ; 11
        ld (ACC5),hl          ; 16
        sbc a,a                 ; 4   transbordou: soma o pulso
D5:      and 0                   ; 7   largura do pulso em passos (0 = voz calada)
        add a,c                 ; 4
        ld c,a                  ; 4
        neg                     ; 8   saída ligada enquanto houver pulso
        sbc a,a                 ; 4
        and $10                 ; 7
        out ($fe),a             ; 11
        ld a,c                  ; 4
        sub 1                   ; 7
        adc a,0                 ; 7
        ld c,a                  ; 4   = 124 ciclos
        ld hl,(ITER)            ; 16
        dec hl                  ; 6
        ld (ITER),hl            ; 16
        ld a,h                  ; 4
        or l                    ; 4
        jp nz,loop              ; 10
        jp main

; lê o registro até o comando de tocar (F0)
CMDS:   call GB
        cp $06
        jr nc,c1
        ld (T1),a               ; 00-05: frequência
        call GB
        push af
        call GB
        ld d,a
        pop af
        ld e,a
        ld a,(T1)
        ld hl,FTAB
        jr setw
c1:     cp $10
        jr c,CMDS
        cp $16
        jr nc,c2
        sub $10                 ; 10-15: largura do pulso
        ld (T1),a
        call GB
        ld e,a
        ld a,(T1)
        ld hl,DTAB
        add a,a
        ld c,a
        ld b,0
        add hl,bc
        ld a,(hl)
        inc hl
        ld h,(hl)
        ld l,a
        ld (hl),e
        jr CMDS
setw:   add a,a
        ld c,a
        ld b,0
        add hl,bc
        ld a,(hl)
        inc hl
        ld h,(hl)
        ld l,a
        ld (hl),e
        inc hl
        ld (hl),d
        jr CMDS
c2:     cp $e0
        jp z,ref
        cp $f0
        jr z,run
        cp $ff
        jr z,dolp
        jr CMDS
run:    call GB
        push af
        call GB
        ld h,a
        pop af
        ld l,a
        ld (ITER),hl
        ret
dolp:   ld hl,(LOOPP)
        ld a,h
        or l
        jr z,fim
        ld (PTR),hl
        xor a
        ld (DEPTH),a
        jp CMDS
fim:    xor a
        out ($fe),a
fl:     jr fl

; trecho repetido: guarda onde estava e vai para hi:lo
ref:    call GB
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
        jp CMDS

; um byte do registro em A (no fim de um trecho repetido, volta)
GB:     ld hl,(PTR)
        ld a,(hl)
        inc hl
        ld (PTR),hl
        ld c,a
        ld a,(DEPTH)
        or a
        jr z,gb9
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
gb9:    ld a,c
        ret
DRVEND:
