| Registro Gamer: player de SSF do Furnace (68000 do som do Saturn).
| lê o registro de comandos (bytes) e escreve nos registradores do SCSP; o tique é contado em amostras de 44100 Hz
| com o Timer A (sem acumular atraso: cada espera conta a partir do fim da anterior; a fração de amostra fica num
| acumulador 16.16).
| comandos:
|   $00-$05 ii hh ll   escreve hh:ll no registrador $100000 + ((cmd<<8)|ii)*2
|   $E0 a0 a1 a2 nl nh toca nh:nl bytes de comandos que estão em a2:a1:a0 e volta (pode aninhar)
|   $F0-$FD            fim do tique, e espera mais cmd-$F0 tiques
|   $FE nn             fim do tique, e espera mais nn tiques
|   $FF                volta ao ponto de loop (ou para, se não tiver)
| cabeçalho em $400: endereço do registro, endereço do loop (0 = sem loop), amostras por tique (16.16)
| montar: m68k-linux-gnu-as ssfdrv.s -o ssfdrv.o; m68k-linux-gnu-ld -Ttext=0 ssfdrv.o -o ssfdrv.elf;
|         m68k-linux-gnu-objcopy -O binary ssfdrv.elf ssfdrv.bin
        .text
        .org    0
        .long   0x00001000
        .long   start
        .rept   23
        .long   dummy
        .endr
        .long   isr
        .rept   6
        .long   dummy
        .endr
        .org    0x400
hdr_log:   .long 0
hdr_loop:  .long 0
hdr_spt:   .long 0x02DF0000
acc:       .long 0
remain:    .long 0
done:      .word 0
        .org    0x500
start:  move.w  #0x2700,%sr
        lea     0x100000,%a1
        move.w  #0x0040,0x424(%a1)
        move.w  #0x0000,0x426(%a1)
        move.w  #0x0000,0x428(%a1)
        move.w  #0x0000,0x418(%a1)
        move.w  #0x07FF,0x422(%a1)
        move.w  #0x0040,0x41E(%a1)
        clr.l   acc
        movea.l hdr_log,%a0
        movea.l #0xFFFFFFFF,%a3
cmd:    cmpa.l  %a3,%a0
        bne.s   fetch
        movea.l (%sp)+,%a3
        movea.l (%sp)+,%a0
        bra.s   cmd
fetch:  moveq   #0,%d0
        move.b  (%a0)+,%d0
        cmpi.b  #0xE0,%d0
        bcs.s   reg
        beq.s   call
        cmpi.b  #0xFE,%d0
        beq.s   waitn
        bhi.w   doloop
        cmpi.b  #0xF0,%d0
        bcs.s   cmd
        subi.w  #0xEF,%d0
        bra.s   ticks
waitn:  move.b  (%a0)+,%d0
        addq.w  #1,%d0
        bra.s   ticks
reg:    lsl.w   #8,%d0
        move.b  (%a0)+,%d0
        add.w   %d0,%d0
        move.b  (%a0)+,%d1
        lsl.w   #8,%d1
        move.b  (%a0)+,%d1
        move.w  %d1,0(%a1,%d0.w)
        bra.s   cmd
call:   moveq   #0,%d1
        move.b  2(%a0),%d1
        swap    %d1
        move.b  1(%a0),%d1
        lsl.w   #8,%d1
        move.b  (%a0),%d1
        moveq   #0,%d2
        move.b  4(%a0),%d2
        lsl.w   #8,%d2
        move.b  3(%a0),%d2
        addq.l  #5,%a0
        move.l  %a0,-(%sp)
        move.l  %a3,-(%sp)
        movea.l %d1,%a0
        add.l   %d2,%d1
        movea.l %d1,%a3
        bra.s   cmd
| d0 = tiques a esperar: soma as amostras de cada tique (acumulador 16.16)
ticks:  subq.w  #1,%d0
        moveq   #0,%d2
        move.l  acc,%d3
tloop:  add.l   hdr_spt,%d3
        move.l  %d3,%d4
        clr.w   %d4
        swap    %d4
        add.l   %d4,%d2
        andi.l  #0xFFFF,%d3
        dbra    %d0,tloop
        move.l  %d3,acc
        move.l  %d2,%d0
        beq.w   cmd
| espera d0 amostras
        move.w  #0x2700,%sr
        clr.w   done
        move.w  0x418(%a1),%d1
        andi.w  #0xFF,%d1
        cmpi.l  #256,%d0
        bhi.s   longw
        move.w  #256,%d2
        sub.w   %d0,%d2
        add.w   %d1,%d2
        cmpi.w  #255,%d2
        bls.s   setw
        move.w  #255,%d2
setw:   move.w  %d2,0x418(%a1)
        clr.l   remain
        bra.s   dowait
longw:  move.w  %d1,0x418(%a1)
        subi.l  #256,%d0
        move.l  %d0,remain
| (tst com endereço relativo ao PC não existe no 68000: o move existe)
| espera em laço, sem stop: no Highly Theoretical, um stop com a interrupção já pendente (o tique levou mais que o
| tempo do Timer A, como a 1000 Hz) entrava na interrupção mas deixava o 68000 parado para sempre
dowait: move.w  #0x2000,%sr
wloop:  move.w  done,%d5
        beq.s   wloop
        move.w  #0x2700,%sr
        bra.w   cmd
doloop: move.l  hdr_loop,%d0
        beq.s   halt
        movea.l %d0,%a0
        movea.l #0xFFFFFFFF,%a3
        movea.l #0x1000,%sp
        bra.w   cmd
halt:   stop    #0x2700
        bra.s   halt
isr:    move.w  #0x0040,0x100422
        move.l  %d0,-(%sp)
        move.l  %d1,-(%sp)
        move.l  remain,%d0
        beq.s   isrend
        cmpi.l  #256,%d0
        bhi.s   isrmore
        move.w  #256,%d1
        sub.w   %d0,%d1
        move.w  %d1,0x100418
        clr.l   remain
        bra.s   isrret
isrmore: subi.l #256,%d0
        move.l  %d0,remain
        bra.s   isrret
isrend: move.w  #1,done
isrret: move.l  (%sp)+,%d1
        move.l  (%sp)+,%d0
        rte
dummy:  rte
