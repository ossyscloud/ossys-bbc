; The test ROM: a 16K image that stands in for the MOS at &C000, written for the component's tests (tools/asm6502.ts
; assembles it; beeb -test -mos runs it). It drives the hardware directly and reports through the debug port that beeb
; has only with -test: a byte written to &FCE0 is printed, a write to &FCE1 asks for the hash of the frame then being
; drawn, and a write to &FCE2 ends the run with that status.
;
; In turn it: sets each of modes 0 to 7 by programming the CRTC, the video ULA, the palette and the screen's wrap-around
; as the MOS would, fills the screen (a pattern in modes 0 to 6, a teletext page using every kind of control code in
; mode 7), and asks for that frame's hash; reads two keys of the keyboard matrix and the keyboard's interrupt (CA2) with
; a key held by the test; and counts the interrupts of the system VIA's timer 1, free-running at 16 a frame, over one
; frame, and the one interrupt of the user VIA's timer 2. It prints what it found, one line each.
; Copyright (c) 2026, the OSSys authors. BSD-3-Clause.

out = $FCE0
hash = $FCE1
quit = $FCE2

crtc = $FE00
ula = $FE20
sys = $FE40
usr = $FE60
ORB = 0
ORA = 1
DDRB = 2
DDRA = 3
T1CL = 4
T1CH = 5
T1LL = 6
T1LH = 7
T2CL = 8
T2CH = 9
ACR = 11
PCR = 12
IFR = 13
IER = 14
ORANH = 15

t1count = $70
t2count = $71
ptr = $72
mode = $74
tmp = $75
str = $76
nidx = $78
nres = $79
ndone = $7A
nwr = $7B
sum = $7C

fdc = $FE80
FSTAT = 0
FRES = 1
FCMD = 0
FPAR = 1
FDATA = 4

        .org $C000

reset:  SEI
        CLD
        LDX #$FF
        TXS
        LDA #$7F                ; no interrupts from either VIA, all flags clear
        STA sys+IER
        STA sys+IFR
        STA usr+IER
        STA usr+IFR
        LDA #$0F                ; port B's low half drives the addressable latch
        STA sys+DDRB
        LDX #7                  ; every latch bit high: sound and speech idle, the keyboard scanning by itself
setl:   TXA
        ORA #8
        STA sys+ORB
        DEX
        BPL setl
        LDA #$04                ; CA1 on its falling edge (vertical sync), CA2 on its rising edge (a key)
        STA sys+PCR
        LDA #0
        STA t1count
        STA t2count
        LDX #<hello
        LDY #>hello
        JSR print

; ---- the screen modes ----
        LDA #0
        STA mode
nextm:  JSR setmode
        LDA mode
        CMP #7
        BEQ fill7
        JSR fillgfx
        JMP shown
fill7:  JSR page7
shown:  JSR vsync
        JSR vsync
        LDA #'M'
        STA out
        LDA mode
        CLC
        ADC #'0'
        STA out
        LDA #10
        STA out
        STA hash                ; the hash of the frame now being drawn, printed when it ends
        JSR vsync
        JSR vsync
        INC mode
        LDA mode
        CMP #8
        BNE nextm

; ---- the keyboard ----
        LDA #$7F                ; port A's low seven bits name a key
        STA sys+DDRA
        LDA #$03                ; latch bit 3 low: the keyboard read through port A
        STA sys+ORB
        LDA #$41                ; A, which the test holds
        JSR key
        LDA #$42                ; X, which it does not
        JSR key
        LDA #$01                ; CA2's flag cleared, then the keyboard scanning by itself again
        STA sys+IFR
        LDA #$0B
        STA sys+ORB
        LDX #<ca2s
        LDY #>ca2s
        JSR print
        LDA sys+IFR
        AND #1
        JSR phex
        LDA #10
        STA out

; ---- the timers' interrupts ----
        LDA #$40                ; system VIA timer 1 free-running
        STA sys+ACR
        LDA #$C0
        STA sys+IER
        LDA #<1246              ; 1248 microseconds a period: 16 in a frame of 312 lines of 64
        STA sys+T1CL
        LDA #>1246
        STA sys+T1CH
        LDA #$A0                ; user VIA timer 2, once
        STA usr+IER
        LDA #<1000
        STA usr+T2CL
        LDA #>1000
        STA usr+T2CH
        JSR vsync               ; from one frame's start
        LDA sys+T1CL            ; (an underflow before it is not counted)
        LDA #0
        STA t1count
        CLI
        JSR vsync               ; to the next
        SEI
        LDX #<t1s
        LDY #>t1s
        JSR print
        LDA t1count
        JSR phex
        LDX #<t2s
        LDY #>t2s
        JSR print
        LDA t2count
        JSR phex
        LDA #10
        STA out

; ---- the disc: the 8271, byte by byte by NMI ----
; Specify (fast steps), then: read track 0 sector 0 and print its first four bytes; write track 1 sector 1 with the
; bytes 0 to 255; read it back and print the sum of its bytes; seek to track 5 and print the current track register;
; read the drive's status. Each command's result is printed after it: "D" then the lot on one line.
        LDA #'D'
        STA out
        LDA #$35                ; Specify the initialisation: step 1, settle 1, head load 0
        JSR fdccmd
        LDA #$0D
        JSR fdcpar
        LDA #1
        JSR fdcpar
        LDA #1
        JSR fdcpar
        LDA #0
        JSR fdcpar
        LDA #0                  ; read track 0 sector 0, one sector of 256 bytes (drive 0: &40 + &13)
        STA nwr
        LDA #$53
        LDX #0
        LDY #0
        JSR xfer
        LDA $0400
        JSR phex
        LDA $0401
        JSR phex
        LDA $0402
        JSR phex
        LDA $0403
        JSR phex
        LDX #0                  ; write track 1 sector 1 with 0 to 255 (&40 + &0B)
wfill:  TXA
        STA $0500,X
        INX
        BNE wfill
        LDA #1
        STA nwr
        LDA #$4B
        LDX #1
        LDY #1
        JSR xfer
        LDA #0                  ; and read it back over the first copy
        STA nwr
        LDA #$53
        LDX #1
        LDY #1
        JSR xfer
        LDA #0
        STA sum
        LDX #0
csum:   LDA $0400,X
        CLC
        ADC sum
        STA sum
        INX
        BNE csum
        LDA #' '
        STA out
        LDA sum
        JSR phex
        LDA #$69                ; Seek to track 5 (&40 + &29), then read the special register &12, its track
        JSR fdccmd
        LDA #5
        JSR fdcpar
        JSR fwait
        LDA #$7D
        JSR fdccmd
        LDA #$12
        JSR fdcpar
        JSR fresult
        LDA #$6C                ; Read Drive Status (&40 + &2C)
        JSR fdccmd
        JSR fresult
        LDA #10
        STA out
        LDA #0
        STA quit
stop:   JMP stop

; Gives the 8271 the command in A, waiting until it is not busy.
fdccmd: PHA
fcw:    LDA fdc+FSTAT
        BMI fcw
        PLA
        STA fdc+FCMD
        RTS
; Gives it a parameter, waiting until the last was taken.
fdcpar: PHA
fpw:    LDA fdc+FSTAT
        AND #$20
        BNE fpw
        PLA
        STA fdc+FPAR
        RTS
; A transfer of one 256-byte sector by NMI: command A, track X, sector Y; then prints " " and the result.
xfer:   PHA
        LDA #0
        STA nidx
        STA ndone
        PLA
        JSR fdccmd
        TXA
        JSR fdcpar
        TYA
        JSR fdcpar
        LDA #$21
        JSR fdcpar
xw:     LDA ndone
        BEQ xw
        LDA #' '
        STA out
        LDA nres
        JMP phex
; Waits for a command's end by its NMI (the seek's), then prints " " and the result.
fwait:  LDA #0
        STA ndone
        LDA #$FF
        STA nidx
fw:     LDA ndone
        BEQ fw
        LDA #' '
        STA out
        LDA nres
        JMP phex
; Prints " " and the result of a command that gives one without an interrupt.
fresult:
        LDA fdc+FSTAT
        AND #$10
        BEQ fresult
        LDA #' '
        STA out
        LDA fdc+FRES
        JMP phex

; Prints whether the key A names is pressed: "K<key>=<0 or 1>".
key:    STA tmp
        STA sys+ORANH
        LDA #'K'
        STA out
        LDA tmp
        JSR phex
        LDA #'='
        STA out
        LDA sys+ORANH
        ROL A
        LDA #0
        ROL A
        JSR phex
        LDA #10
        STA out
        RTS

; Waits for the start of the next vertical sync (CA1's flag).
vsync:  LDA #2
        STA sys+IFR
vwait:  LDA sys+IFR
        AND #2
        BEQ vwait
        RTS

; Prints the zero-terminated string at Y:X.
print:  STX str
        STY str+1
        LDY #0
ploop:  LDA (str),Y
        BEQ pdone
        STA out
        INY
        BNE ploop
pdone:  RTS

; Prints A in hexadecimal.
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

; Sets the mode in `mode`: the CRTC's registers 0 to 13, the ULA's control register, the palette and the latch's
; wrap-around bits (bit 4 and bit 5).
setmode:
        LDA mode
        ASL A
        ASL A
        ASL A
        ASL A                   ; 16 bytes a mode in crtcs
        TAX
        LDY #0
crl:    STY crtc
        LDA crtcs,X
        STA crtc+1
        INX
        INY
        CPY #14
        BNE crl
        LDX mode
        LDA ulas,X
        STA ula
        LDA wrap4,X             ; latch bit 4
        STA sys+ORB
        LDA wrap5,X             ; latch bit 5
        STA sys+ORB
        LDA mode
        ASL A
        ASL A
        ASL A
        ASL A
        TAX
        LDY #0
pal:    TYA
        ASL A
        ASL A
        ASL A
        ASL A
        ORA pals,X
        STA ula+1
        INX
        INY
        CPY #16
        BNE pal
        RTS

; Fills the screen from its start to &7FFF with the low byte of each address divided by 8: a different byte in each
; character cell.
fillgfx:
        LDX mode
        LDA starts,X
        STA ptr+1
        LDA #0
        STA ptr
        LDY #0
fl:     LDA ptr+1
        STA tmp
        LDA ptr
        LSR tmp
        ROR A
        LSR tmp
        ROR A
        LSR tmp
        ROR A
        STA (ptr),Y
        INC ptr
        BNE fl
        INC ptr+1
        LDA ptr+1
        CMP #$80
        BNE fl
        RTS

; Mode 7's page: the lines below at &7C00, 40 bytes each, then the characters &20 to &7F in turn to the end.
page7:  LDA #$00
        STA ptr
        LDA #$7C
        STA ptr+1
        LDY #0
p7a:    LDA ttpage,Y            ; (the first 240 bytes from the table)
        STA (ptr),Y
        INY
        CPY #240
        BNE p7a
        LDA #$20
        STA tmp
p7b:    LDA tmp
        STA (ptr),Y
        INC tmp
        LDA tmp
        CMP #$80
        BNE p7c
        LDA #$20
        STA tmp
p7c:    INY
        BNE p7b
        INC ptr+1
        LDA ptr+1
        CMP #$80
        BNE p7b
        RTS

irq:    PHA
        LDA sys+IFR
        AND #$40
        BEQ irq2
        LDA sys+T1CL
        INC t1count
irq2:   LDA usr+IFR
        AND #$20
        BEQ irq3
        LDA usr+T2CL
        INC t2count
irq3:   PLA
        RTI

; The 8271's NMI: a byte to take or give (status bit 2), else the command's end, whose result is kept.
nmi:    PHA
        LDA fdc+FSTAT
        AND #$04
        BEQ nend
        TXA
        PHA
        LDX nidx
        LDA nwr
        BNE ngive
        LDA fdc+FDATA
        STA $0400,X
        JMP nnext
ngive:  LDA $0500,X
        STA fdc+FDATA
nnext:  INC nidx
        PLA
        TAX
        PLA
        RTI
nend:   LDA fdc+FRES
        STA nres
        LDA #1
        STA ndone
        PLA
        RTI

hello:  .text "testrom 1"
        .byte 10, 0
ca2s:   .text "CA2="
        .byte 0
t1s:    .text "T1="
        .byte 0
t2s:    .text " T2="
        .byte 0

; The CRTC's registers 0 to 13 for each mode (two bytes over, to make 16), as MOS 1.20 sets them (read from it running).
crtcs:  .byte 127, 80, 98, $28, 38, 0, 32, 35, $01, 7, $67, 8, $06, $00, 0, 0
        .byte 127, 80, 98, $28, 38, 0, 32, 35, $01, 7, $67, 8, $06, $00, 0, 0
        .byte 127, 80, 98, $28, 38, 0, 32, 35, $01, 7, $67, 8, $06, $00, 0, 0
        .byte 127, 80, 98, $28, 30, 2, 25, 28, $01, 9, $67, 9, $08, $00, 0, 0
        .byte 63, 40, 49, $24, 38, 0, 32, 35, $01, 7, $67, 8, $0B, $00, 0, 0
        .byte 63, 40, 49, $24, 38, 0, 32, 35, $01, 7, $67, 8, $0B, $00, 0, 0
        .byte 63, 40, 49, $24, 30, 2, 25, 28, $01, 9, $67, 9, $0C, $00, 0, 0
        .byte 63, 40, 51, $24, 30, 2, 25, 28, $93, 18, $72, 19, $28, $00, 0, 0
ulas:   .byte $9C, $D8, $F4, $9C, $88, $C4, $88, $4B
starts: .byte $30, $30, $30, $40, $58, $58, $60, $7C
; The wrap-around (latch bits 4 and 5, written as "value, bit"), as MOS 1.20 sets them: 20K (bit 5 alone), 16K
; (neither), 10K (both), 8K (bit 4 alone), and mode 7's (neither).
wrap4:  .byte $04, $04, $04, $04, $0C, $0C, $0C, $04
wrap5:  .byte $0D, $0D, $0D, $05, $0D, $0D, $05, $05
; The palette: for each mode, the physical colour (exclusive-ORed with 7, as the ULA takes it) of each of the 16
; logical entries. Mode 0, 3, 4, 6: black and white by bit 3; 1, 5: black, red, yellow, white by bits 3 and 1; 2: each
; its own (8 to 15 flashing); 7: unused.
pals:   .byte 7, 7, 7, 7, 7, 7, 7, 7, 0, 0, 0, 0, 0, 0, 0, 0
        .byte 7, 7, 6, 6, 7, 7, 6, 6, 4, 4, 0, 0, 4, 4, 0, 0
        .byte 7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8
        .byte 7, 7, 7, 7, 7, 7, 7, 7, 0, 0, 0, 0, 0, 0, 0, 0
        .byte 7, 7, 7, 7, 7, 7, 7, 7, 0, 0, 0, 0, 0, 0, 0, 0
        .byte 7, 7, 6, 6, 7, 7, 6, 6, 4, 4, 0, 0, 4, 4, 0, 0
        .byte 7, 7, 7, 7, 7, 7, 7, 7, 0, 0, 0, 0, 0, 0, 0, 0
        .byte 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7

; Mode 7's first six lines: double height, the seven colours, contiguous and separated mosaics, flashing, a new
; background, held graphics.
ttpage: .byte $8D, $83, "Teletext: the SAA5050's codes", $20, $20, $20, $20, $20, $20, $20, $20, $20
        .byte $8D, $83, "Teletext: the SAA5050's codes", $20, $20, $20, $20, $20, $20, $20, $20, $20
        .byte $81, "red", $82, "green", $83, "yellow", $84, "blue", $85, "mag", $86, "cyan", $87, "white", $20, $20, $20
        .byte $92, $20, $21, $22, $23, $24, $25, $26, $27, $28, $29, $2A, $2B, $2C, $2D, $2E, $2F, $30, $31, $32, $33, $34, $35, $36, $37, $38, $39, $3A, $3B, $3C, $3D, $3E, $3F, $7F, $7E, $7D, $7C, $7B, $7A, $79
        .byte $96, $9A, $7F, $7E, $7D, $7C, $7B, $7A, $79, $78, $77, $76, $75, $74, $73, $72, $71, $70, $6F, $6E, $6D, $6C, $6B, $6A, $69, $68, $67, $66, $65, $64, $63, $62, $61, $60, $3F, $3E, $3D, $3C, $3B, $3A
        .byte $88, "flash", $89, "steady", $84, $9D, $83, "on blue", $9C, $94, $9E, $7F, $81, $82, $83, $9F, $95, $6A, $20, $20, $20, $20, $20, $20, $20

ttend:
        .org $FFFA
        .word nmi, reset, irq
