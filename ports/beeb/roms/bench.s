; The measuring ROM: a 16K image that stands in for the MOS at &C000 (tools/asm6502.ts assembles it; beeb -test -mos
; runs it), for the translator's differential check and for timing the emulator on work of our own. Whoever assembles
; it puts a line "WORK = n" before this text:
;   0  processor-bound: a sieve over 8K of flags, 16-bit multiplies by a subroutine, and a block exclusive-ORed and
;      summed through absolute,X, some rounds of each
;   1  screen-filling: mode 2's 20K written again and again with a pattern that changes each round
;   2  code that changes itself, run from RAM: an operand rewritten on every turn, an opcode swapped now and then, a
;      store that writes the instruction after it, and data kept beside code
;   3  the picture tried: 150 frames, each with the CRTC's displayed width, sync position, interlace and skews,
;      cursor and start address, the ULA's control register (teletext and both clock rates among its bits) and a
;      palette entry set from a pseudo-random sequence, another palette entry changed part-way down by the timer's
;      interrupt, and every frame's hash printed
; In each the machine is set as MOS 1.20 sets mode 2, with the system VIA's timer 1 interrupting 100 times a second and
; the vertical sync 50 times, both counted by the handler, as a MOS would be doing meanwhile. At the end it prints its
; sums and the interrupts counted (so that a cycle out anywhere shows), asks for a frame's hash, and ends the run.
; Copyright (c) 2026, the OSSys authors. BSD-3-Clause.

out = $FCE0
hash = $FCE1
quit = $FCE2
crtc = $FE00
ula = $FE20
sys = $FE40
usr = $FE60

ticks = $70                     ; timer interrupts, 16 bits
frames = $72                    ; vertical syncs
ptr = $74
sum = $76                       ; 16 bits
round = $78
i = $7A                         ; 16 bits
j = $7C
m1 = $80
m2 = $82
prod = $84
count = $88
str = $8A
seed = $8C                      ; 16 bits
flags = $1000                   ; the sieve's 8K
buf = $0E00                     ; a block of 256
ram = $2800                     ; where the code that changes itself runs

        .org $C000
reset:  SEI
        CLD
        LDX #$FF
        TXS
        LDA #$7F
        STA sys+14
        STA sys+13
        STA usr+14
        STA usr+13
        LDA #$0F
        STA sys+2
        LDX #7
setl:   TXA
        ORA #8
        STA sys+0
        DEX
        BPL setl
        LDA #$04
        STA sys+12
        LDA #0
        LDX #$20
zero:   STA $6F,X
        DEX
        BNE zero
; Mode 2, as MOS 1.20 sets it.
        LDY #0
crl:    STY crtc
        LDA crtcs,Y
        STA crtc+1
        INY
        CPY #14
        BNE crl
        LDA #$F4
        STA ula
        LDA #$04
        STA sys+0
        LDA #$0D
        STA sys+0
        LDY #0
pal:    TYA
        ASL A
        ASL A
        ASL A
        ASL A
        ORA pals,Y
        STA ula+1
        INY
        CPY #16
        BNE pal
; The interrupts: timer 1 free-running every 10 ms, and the vertical sync.
        LDA #$40
        STA sys+11
        LDA #<9998
        STA sys+4
        LDA #>9998
        STA sys+5
        LDA #$C2
        STA sys+14
        CLI
        LDA #WORK
        BEQ work0
        CMP #1
        BNE notfill
        JMP work1
notfill: CMP #2
        BNE notself
        JMP work2
notself: JMP work3

; ---- 0: processor-bound ----
work0:  LDA #24
        STA round
w0:     JSR sieve
        JSR mults
        JSR block
        DEC round
        BNE w0
        JMP done

; The primes below 8192 counted into sum: flags cleared, then each number not struck out strikes out its multiples.
sieve:  LDA #<flags
        STA ptr
        LDA #>flags
        STA ptr+1
        LDX #$20
        LDY #0
        TYA
sclr:   STA (ptr),Y
        INY
        BNE sclr
        INC ptr+1
        DEX
        BNE sclr
        LDA #2
        STA i
        LDA #0
        STA i+1
snext:  CLC
        LDA i
        STA ptr
        LDA i+1
        ADC #>flags
        STA ptr+1
        LDY #0
        LDA (ptr),Y
        BNE sstep
        INC sum
        BNE sno
        INC sum+1
sno:    LDA i                   ; j = i + i
        ASL A
        STA j
        LDA i+1
        ROL A
        STA j+1
smark:  LDA j+1
        CMP #$20
        BCS sstep
        ADC #>flags
        STA ptr+1
        LDA j
        STA ptr
        LDA #1
        STA (ptr),Y
        CLC
        LDA j
        ADC i
        STA j
        LDA j+1
        ADC i+1
        STA j+1
        JMP smark
sstep:  INC i
        BNE snc
        INC i+1
snc:    LDA i+1
        CMP #$20
        BNE snext
        RTS

; 512 products of 16 bits by 16, each added into sum.
mults:  LDA #0
        STA count
        STA count+1
mnext:  LDA count
        EOR #$5A
        STA m1
        LDA count+1
        ADC #$31
        STA m1+1
        LDA count
        ASL A
        ADC #$17
        STA m2
        LDA #$C3
        SBC count
        STA m2+1
        JSR mul
        CLC
        LDA prod
        ADC sum
        STA sum
        LDA prod+1
        ADC sum+1
        EOR prod+2
        STA sum+1
        INC count
        BNE mnext
        INC count+1
        LDA count+1
        CMP #2
        BNE mnext
        RTS
mul:    LDA #0
        STA prod+2
        STA prod+3
        LDX #16
mloop:  LSR m1+1
        ROR m1
        BCC mskip
        CLC
        LDA prod+2
        ADC m2
        STA prod+2
        LDA prod+3
        ADC m2+1
        STA prod+3
mskip:  ROR prod+3
        ROR prod+2
        ROR prod+1
        ROR prod
        DEX
        BNE mloop
        RTS

; A block of 256 bytes exclusive-ORed with a running value and summed, 64 times, through absolute,X and the stack.
block:  LDY #64
bouter: LDX #0
bloop:  TXA
        EOR buf,X
        ADC sum
        STA buf,X
        PHA
        ROL A
        EOR sum+1
        STA sum+1
        PLA
        CMP buf+1,X
        BCC bless
        INC sum
bless:  INX
        BNE bloop
        DEY
        BNE bouter
        RTS

; ---- 1: screen-filling ----
work1:  LDA #120
        STA round
f0:     JSR fill
        DEC round
        BNE f0
        JMP done
fill:   LDA #$00
        STA ptr
        LDA #$30
        STA ptr+1
        LDY #0
f1:     TYA
        EOR ptr+1
        ADC round
        STA (ptr),Y
        INY
        BNE f1
        INC ptr+1
        LDA ptr+1
        CMP #$80
        BNE f1
        RTS

; ---- 3: the picture tried ----
work3:  LDA #$E1
        STA seed
        LDA #$AC
        STA seed+1
        LDA #5
        STA round
        JSR fill
        LDA #150
        STA count
v0:     JSR vsync
        STA hash
        JSR rnd
        AND #$7F
        LDX #1
        JSR setreg
        JSR rnd
        AND #$7F
        LDX #2
        JSR setreg
        JSR rnd
        LDX #8
        JSR setreg
        JSR rnd
        LDX #10
        JSR setreg
        JSR rnd
        LDX #11
        JSR setreg
        JSR rnd
        AND #$3F
        LDX #12
        JSR setreg
        JSR rnd
        LDX #13
        JSR setreg
        JSR rnd
        AND #$3F
        LDX #14
        JSR setreg
        JSR rnd
        LDX #15
        JSR setreg
        JSR rnd
        STA ula
        JSR rnd
        STA ula+1
        DEC count
        BNE v0
        JMP done
setreg: STX crtc
        STA crtc+1
        RTS
rnd:    LSR seed+1
        ROR seed
        BCC rnd1
        LDA seed+1
        EOR #$B4
        STA seed+1
rnd1:   LDA seed
        RTS

; ---- 2: code that changes itself ----
work2:  LDY #0
cp:     LDA src,Y
        STA ram,Y
        INY
        BNE cp
        JSR ram
        JMP done
; (Copied to `ram`: relative branches only, and its own addresses worked out from there.)
src:    LDA #0
        STA count
        STA count+1
sturn:  LDA #0                  ; its operand rewritten on every turn
soper = ram + * - src - 1
        CLC
        ADC sum
        STA sum
        BCC s1
        INC sum+1
s1:     INC soper
        INC sdata               ; data kept beside the code
        LDA #$E8                ; INX, written over the instruction after this store
        STA snext2
snext2 = ram + * - src
        NOP
        LDA #$EA                ; and NOP put back
        STA snext2
        TXA
sswap = ram + * - src
        ADC sum+1               ; ADC zp or EOR zp, swapped every 256 turns
        STA sum+1
        INC count
        BNE sturn
        LDA sswap
        EOR #$20                ; &65 and &45
        STA sswap
        INC count+1
        LDA count+1
        CMP #200
        BNE sturn
        LDA sdata
        ADC sum
        STA sum
        RTS
sdata = ram + * - src
        .byte 0

; ---- the end: the sums and the interrupts counted, a frame's hash, and the run ended ----
done:   SEI
        LDA sum+1
        JSR phex
        LDA sum
        JSR phex
        LDA #' '
        STA out
        LDA ticks+1
        JSR phex
        LDA ticks
        JSR phex
        LDA #' '
        STA out
        LDA frames
        JSR phex
        TXA
        JSR phex
        LDA #10
        STA out
        CLI
        JSR vsync
        STA hash
        JSR vsync
        JSR vsync
        LDA #0
        STA quit
stop:   JMP stop

vsync:  LDA frames
vw:     CMP frames
        BEQ vw
        RTS

phex:   PHA
        LSR A
        LSR A
        LSR A
        LSR A
        JSR nib
        PLA
        AND #15
nib:    CMP #10
        BCC dig
        ADC #6
dig:    ADC #'0'
        STA out
        RTS

irq:    PHA
        LDA sys+13
        AND #$40
        BEQ irq2
        LDA sys+4
        INC ticks
        BNE irq1
        INC ticks+1
irq1:   LDA #WORK
        CMP #3
        BNE irq2
        LDA seed+1
        EOR ticks
        STA ula+1
irq2:   LDA sys+13
        AND #$02
        BEQ irq3
        STA sys+13
        INC frames
irq3:   PLA
nmi:    RTI

crtcs:  .byte 127, 80, 98, $28, 38, 0, 32, 35, $01, 7, $67, 8, $06, $00
pals:   .byte 7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8

        .org $FFFA
        .word nmi, reset, irq
