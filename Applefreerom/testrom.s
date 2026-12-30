; testrom.s - a small Apple //e monitor for testing appleiie.
;
; Written for this project; none of it is Apple's code. It has the
; monitor's routines at their usual addresses (text output with a window and
; scrolling, keyboard input with a cursor, line input, lo-res graphics,
; paddles, delays, the reset and interrupt handling), enough for DOS 3.3 to
; boot and BRUN a program and for most games. There is no BASIC: a
; "]" prompt reads lines so that DOS commands work (CATALOG, BRUN...),
; PR#6 boots the disk, and anything that needs Applesoft says so.
;
; Build: ca65 -D ENHANCED=1 testrom.s && ld65 -C testrom.cfg -o TESTENH.bin testrom.o
;        (ENHANCED=0 for TESTIIE.bin, the unenhanced //e with its 6502)

        .setcpu "6502"
        .ifndef ENHANCED
ENHANCED = 1
        .endif

; Zero page and page 3, as the Apple's own monitor uses them
WNDLFT  = $20
WNDWDTH = $21
WNDTOP  = $22
WNDBTM  = $23
CH      = $24
CV      = $25
GBASL   = $26
GBASH   = $27
BASL    = $28
BASH    = $29
BAS2L   = $2A
BAS2H   = $2B
H2      = $2C
V2      = $2D
MASK    = $2E
COLOR   = $30
INVFLG  = $32
PROMPT  = $33
YSAV    = $34
YSAV1   = $35
CSWL    = $36
CSWH    = $37
KSWL    = $38
KSWH    = $39
ACC     = $45
XREG    = $46
YREG    = $47
STATUS  = $48
SPNT    = $49
RNDL    = $4E
RNDH    = $4F
CURLINH = $76           ; Applesoft: $FF = typing commands, not running a program
PTR     = $00
BUF     = $0200
BRKV    = $03F0
SOFTEV  = $03F2
PWREDUP = $03F4
USRADR  = $03F8
NMIV    = $03FB
IRQLOC  = $03FE

KBD     = $C000
KBDSTRB = $C010
SPKR    = $C030

; Pad with RTS up to a fixed address (the next routine must start there)
.macro  AT addr
        .if * > addr
        .error "code runs past the next fixed address"
        .endif
        .res addr - *, $60
.endmacro

        .org $C000

; ------------------------------------------------------------------ Applesoft
; DOS 3.3 takes these for Applesoft's entry points. There is no BASIC here.

        AT $D43C                ; restart (back to the prompt)
        jmp BWARM
        AT $D865                ; RUN
        jmp NORUN

        AT $E000                ; cold start; DOS checks that this isn't $20
        jmp BCOLD
        jmp BWARM               ; $E003 warm start

; The "]" prompt: reads lines so DOS sees its commands
BCOLD:  lda #0
        sta $D8                 ; Applesoft's ONERR flag
BWARM:  ldx #$FF
        txs
        cld
        lda #$FF
        sta CURLINH
        sta INVFLG
@line:  lda #']'|$80
        sta PROMPT
        jsr GETLNZ
        txa
        beq @line               ; empty, or a DOS command that DOS has run
        jsr PRSLOT              ; PR#n / IN#n: boot slot n (no return)
        bcs @line               ; PR#0 / IN#0
        ldx #<MSGNOBASIC
        jsr PRMSG
        jmp @line

; PR#n or IN#n (n = 1-7) starts the card in slot n, so PR#6 boots the disk
; in slot 6 as it does in BASIC. PR#0 / IN#0 put the screen and keyboard back
; (returns with C set). Anything else returns with C clear.
PRSLOT: ldy #0
        jsr NEXTCH
        cmp #'P'|$80
        bne @in
        jsr NEXTCH
        cmp #'R'|$80
        bne @no
        beq @hash
@in:    cmp #'I'|$80
        bne @no
        jsr NEXTCH
        cmp #'N'|$80
        bne @no
@hash:  jsr NEXTCH
        cmp #'#'|$80
        bne @no
        jsr NEXTCH
        sec
        sbc #'0'|$80
        cmp #8
        bcs @no
        sta YSAV1
        jsr NEXTCH
        cmp #$8D                ; nothing after the slot number
        bne @no
        lda YSAV1
        beq @zero
        ora #$C0
        sta PTR+1
        lda #0
        sta PTR
        jmp (PTR)
@zero:  jsr SETVID
        jsr SETKBD
        sec
        rts
@no:    clc
        rts

; The next character of BUF that isn't a space, in upper case
NEXTCH: lda BUF,y
        iny
        cmp #$A0
        beq NEXTCH
        cmp #$E0
        bcc @done
        and #$DF
@done:  rts

NORUN:  ldx #<MSGNORUN
        jsr PRMSG
        jmp BWARM

; Print the message at MSGS+X (high-bit ASCII, ends with 0), then a return
PRMSG:  jsr CROUT
@c:     lda MSGS,x
        beq @done
        ora #$80
        jsr COUT
        inx
        bne @c
@done:  jmp CROUT

MSGS:
MSGNOBASIC = * - MSGS
        .byte "?NO BASIC IN THIS TEST ROM"
        .byte 0
MSGNORUN = * - MSGS
        .byte "?BASIC PROGRAMS NEED A REAL APPLE ROM"
        .byte 0
MSGTITLE = * - MSGS
        .if ENHANCED
        .byte "APPLE //E TEST ROM (ENHANCED)"
        .else
        .byte "APPLE //E TEST ROM"
        .endif
        .byte 0

; ------------------------------------------------------------------ text

; A = text row (0-23): BASL/BASH = its address on text page 1
.macro  BASEOF lo, hi
        pha
        lsr                     ; C = row is odd
        and #3
        ora #4
        sta hi                  ; $04-$07 by row / 2
        pla
        pha
        and #$18                ; 8 * (row / 8)
        sta lo
        asl
        asl                     ; 32 * (row / 8)
        adc lo                  ; (C is clear)
        sta lo                  ; 40 * (row / 8)
        pla
        lsr
        lda #0
        ror                     ; $80 for odd rows
        ora lo
        sta lo
        rts
.endmacro

BASCALCB:
        BASEOF BASL, BASH
GBASCALCB:
        BASEOF GBASL, GBASH

; A = row: BASL/BASH = the start of the window on that row
VTABZB: jsr BASCALCB
        clc
        lda BASL
        adc WNDLFT
        sta BASL
        rts

; Y = column: blank the rest of the line in the window
CLEOLZB:
        lda #$A0
@c:     cpy WNDWDTH
        bcs @done
        sta (BASL),y
        iny
        bne @c
@done:  rts

; Blank from the cursor to the end of the window
CLREOPB:
        ldy CH
        lda CV
@row:   pha
        jsr VTABZB
        jsr CLEOLZB
        ldy #0
        pla
        clc
        adc #1
        cmp WNDBTM
        bcc @row
        lda CV
        jmp VTABZB

HOMEB:  lda WNDTOP
        sta CV
        lda #0
        sta CH
        jmp CLREOPB

; Move the window's lines up one and blank the bottom one
SCROLLB:
        lda WNDTOP
@row:   pha
        jsr VTABZB              ; the line moved into
        lda BASL
        sta BAS2L
        lda BASH
        sta BAS2H
        pla
        clc
        adc #1
        cmp WNDBTM
        bcs @last
        pha
        jsr VTABZB              ; the line below it
        ldy WNDWDTH
        dey
@c:     lda (BASL),y
        sta (BAS2L),y
        dey
        bpl @c
        pla
        jmp @row
@last:  lda BAS2L
        sta BASL
        lda BAS2H
        sta BASH
        ldy #0
        jsr CLEOLZB
        lda CV
        jmp VTABZB

CRB:    lda #0
        sta CH
LFB:    inc CV
        lda CV
        cmp WNDBTM
        bcc @ok
        dec CV
        jmp SCROLLB
@ok:    jmp VTABZB

BSB:    dec CH
        bpl BSRTS
        lda WNDWDTH
        sta CH
        dec CH
UPB:    lda WNDTOP
        cmp CV
        bcs BSRTS
        dec CV
        lda CV
        jmp VTABZB
BSRTS:  rts

; The character in A (high-bit ASCII) on the screen; A, X and Y kept
COUT1B: sty YSAV
        pha
        cmp #$A0
        bcc @ctrl
        and INVFLG
        ldy CH
        sta (BASL),y
        iny
        sty CH
        cpy WNDWDTH
        bcc @done
        jsr CRB
@done:  pla
        ldy YSAV
        rts
@ctrl:  cmp #$8D
        bne @1
        jsr CRB
        jmp @done
@1:     cmp #$8A
        bne @2
        jsr LFB
        jmp @done
@2:     cmp #$88
        bne @3
        jsr BSB
        jmp @done
@3:     cmp #$87
        bne @done
        jsr BELL1B
        jmp @done

; KEYIN: RDKEY has put the cursor up and passes the character under it in A,
; with Y = CH (DOS's input hook relies on that too). Wait for a key, counting
; RNDL/H meanwhile (games use them for random numbers), put the character
; back and return the key in A; X kept.
KEYINB:
@wait:  inc RNDL
        bne @k
        inc RNDH
@k:     bit KBD
        bpl @wait
        sta (BASL),y
        lda KBD
        bit KBDSTRB
        rts

; Read a line into BUF, echoing it through COUT (DOS watches that for its
; commands). X = its length; the return is in BUF too.
GETLNB: lda PROMPT
        jsr COUT
GETLN1B:
        ldx #0
@key:   jsr RDKEY
        cmp #$88                ; left arrow / delete: back one
        bne @notbs
        txa
        beq @key
        dex
        lda #$88
        jsr COUT
        jmp @key
@notbs: cmp #$98                ; Ctrl-X: start the line again
        bne @notx
        lda #'\'|$80
        jsr COUT
        jsr CROUT
        jmp GETLNB
@notx:  sta BUF,x
        cmp #$8D
        beq @cr
        jsr COUT
        inx
        bne @key
        dex                     ; full: stay on the last character
        jmp @key
@cr:    jmp COUT

PRBYTEB:
        pha
        lsr
        lsr
        lsr
        lsr
        jsr PRHEXB
        pla
PRHEXB: and #$0F
        ora #'0'|$80
        cmp #('9'|$80)+1
        bcc @p
        adc #6
@p:     jmp COUT

; ------------------------------------------------------------------ lo-res

; A = y (0-47), Y = x: plot COLOR there
PLOTB:  lsr
        php
        jsr GBASCALCB
        plp
        lda #$0F
        bcc @even
        lda #$F0
@even:  sta MASK
        lda (GBASL),y
        eor COLOR
        and MASK
        eor (GBASL),y
        sta (GBASL),y
        rts

; A = y, Y = x to H2
HLINEB: pha
        jsr PLOTB
        pla
        cpy H2
        bcs @done
        iny
        bne HLINEB
@done:  rts

; A = y to V2, Y = x
VLINEB: pha
        jsr PLOTB
        pla
        cmp V2
        bcs @done
        adc #1
        bne VLINEB
@done:  rts

CLRTOPB:
        lda #20
        bne CLRROWS
CLRSCRB:
        lda #24
CLRROWS:
        sta MASK
        lda #0
@row:   pha
        jsr GBASCALCB
        ldy #39
        lda #0
@c:     sta (GBASL),y
        dey
        bpl @c
        pla
        clc
        adc #1
        cmp MASK
        bcc @row
        rts

NXTCOLB:
        lda COLOR
        clc
        adc #3
SETCOLB:
        and #$0F
        sta COLOR
        asl
        asl
        asl
        asl
        ora COLOR
        sta COLOR
        rts

; A = y, Y = x: the colour there
SCRNB:  lsr
        php
        jsr GBASCALCB
        lda (GBASL),y
        plp
        bcc @lo
        lsr
        lsr
        lsr
        lsr
@lo:    and #$0F
        rts

; ------------------------------------------------------------------ the rest

; X = paddle 0-3: Y = its position, 0-255 (about 11 cycles a step)
PREADB: lda $C070
        ldy #0
        nop
        nop
@p:     lda $C064,x
        bpl @done
        iny
        bne @p
        dey
@done:  rts

INITB:  lda #0
        sta STATUS
        bit $C056               ; lo-res, page 1
        bit $C054
SETTXTB:
        bit $C051               ; text
        lda #0
SETWNDB:
        sta WNDTOP
        lda #0
        sta WNDLFT
        lda #40
        sta WNDWDTH
        lda #24
        sta WNDBTM
        lda #23
        sta CV
        jmp VTABZB

SETGRB: bit $C050               ; graphics, mixed
        bit $C053
        jsr CLRTOPB
        lda #20
        jmp SETWNDB

; A short beep
BELL1B: ldy #$C0
@b:     lda #$0C
        jsr WAITB
        lda SPKR
        dey
        bne @b
        rts

; Wait about (26 + 27A + 5A*A) / 2 cycles; returns A = 0
WAITB:  sec
@outer: pha
@inner: sbc #1
        bne @inner
        pla
        sbc #1
        bne @outer
        rts

IOSAVEB:
        sta ACC
        stx XREG
        sty YREG
        php
        pla
        sta STATUS
        tsx
        stx SPNT
        cld
        rts

IORESTB:
        lda STATUS
        pha
        lda ACC
        ldx XREG
        ldy YREG
        plp
        rts

; No monitor command line here: a "*" prompt that only takes DOS commands
MONB:   cld
        jsr BELL
MONZB:  ldx #$FF
        txs
        lda #$FF
        sta INVFLG
@line:  lda #'*'|$80
        sta PROMPT
        jsr GETLNZ
        jmp @line

PRERRB: lda #'E'|$80
        jsr COUT
        lda #'R'|$80
        jsr COUT
        jsr COUT
        jmp BELL

; Power on and Ctrl-Reset
RESETB: cld
        ldx #$FF
        txs
        bit KBDSTRB
        sta $C000               ; //e: 80STORE off
        sta $C00C               ; 40 columns
        sta $C00E               ; standard character set
        bit $C082               ; language card: ROM
        jsr SETNORM
        jsr INIT
        jsr SETVID
        jsr SETKBD
        lda SOFTEV+1            ; warm start: the program's own reset vector
        eor #$A5
        cmp PWREDUP
        bne @cold
        jmp (SOFTEV)
@cold:  lda #<BWARM             ; cold: set the vectors up
        sta SOFTEV
        lda #>BWARM
        sta SOFTEV+1
        eor #$A5
        sta PWREDUP
        lda #<MON
        sta BRKV
        sta USRADR+1
        sta IRQLOC
        lda #>MON
        sta BRKV+1
        sta USRADR+2
        sta IRQLOC+1
        lda #$4C                ; JMP
        sta USRADR
        sta NMIV
        lda #<MON
        sta NMIV+1
        lda #>MON
        sta NMIV+2
        jsr HOME
        ldx #MSGTITLE
@t:     lda MSGS,x
        beq @boot
        ora #$80
        jsr COUT
        inx
        bne @t
@boot:  lda #0                  ; boot the first disk controller, slot 7 down
        sta PTR
        lda #$C7
        sta PTR+1
@slot:  ldy #1
        lda (PTR),y
        cmp #$20
        bne @next
        ldy #3
        lda (PTR),y
        bne @next
        ldy #5
        lda (PTR),y
        cmp #$03
        bne @next
        jmp (PTR)
@next:  dec PTR+1
        lda PTR+1
        cmp #$C0
        bne @slot
        jmp BCOLD               ; no disk: the prompt

; IRQ and BRK
IRQB:   sta ACC
        pla
        pha
        and #$10                ; B flag: BRK
        bne @brk
        lda ACC
        jmp (IRQLOC)
@brk:   lda ACC
        jmp (BRKV)

; ------------------------------------------------------------------ fixed addresses

        AT $F800
PLOT:   jmp PLOTB
        AT $F819
HLINE:  jmp HLINEB
        AT $F828
VLINE:  jmp VLINEB
        AT $F832
CLRSCR: jmp CLRSCRB
        AT $F836
CLRTOP: jmp CLRTOPB
        AT $F847
GBASCALC: jmp GBASCALCB
        AT $F85F
NXTCOL: jmp NXTCOLB
        AT $F864
SETCOL: jmp SETCOLB
        AT $F871
SCRN:   jmp SCRNB
        AT $FA40
IRQ:    jmp IRQB
        AT $FA62
RESET:  jmp RESETB
        AT $FB1E
PREAD:  jmp PREADB
        AT $FB2F
INIT:   jmp INITB
        AT $FB39
SETTXT: jmp SETTXTB
        AT $FB40
SETGR:  jmp SETGRB
        AT $FB4B
SETWND: jmp SETWNDB
        AT $FBB3
        .byte $06               ; //e ID bytes
        AT $FBC0
        .if ENHANCED
        .byte $E0
        .else
        .byte $EA
        .endif
        AT $FBC1
BASCALC: jmp BASCALCB
        AT $FBDD
BELL1:  jmp BELL1B
        AT $FC10
BS:     jmp BSB
        AT $FC1A
UP:     jmp UPB
        AT $FC22
VTAB:   lda CV                  ; (2 bytes, then VTABZ)
        AT $FC24
VTABZ:  jmp VTABZB
        AT $FC42
CLREOP: jmp CLREOPB
        AT $FC58
HOME:   jmp HOMEB
        AT $FC62
CR:     jmp CRB
        AT $FC66
LF:     jmp LFB
        AT $FC70
SCROLL: jmp SCROLLB
        AT $FC9C
CLREOL: ldy CH                  ; (2 bytes, then CLEOLZ)
        AT $FC9E
CLEOLZ: jmp CLEOLZB
        AT $FCA8
WAIT:   jmp WAITB
        AT $FD0C
RDKEY:  ldy CH                  ; a flashing cursor, then the input hook
        lda (BASL),y
        pha
        and #$3F
        ora #$40
        sta (BASL),y
        pla
        jmp (KSWL)
        AT $FD1B
KEYIN:  jmp KEYINB
        AT $FD35
RDCHAR: jmp RDKEY
        AT $FD67
GETLNZ: jsr CROUT
        AT $FD6A
GETLN:  jmp GETLNB
        AT $FD6F
GETLN1: jmp GETLN1B
        AT $FD8B
CROUT1: jsr CLREOL
        AT $FD8E
CROUT:  lda #$8D
        jmp COUT
        AT $FDDA
PRBYTE: jmp PRBYTEB
        AT $FDE3
PRHEX:  jmp PRHEXB
        AT $FDED
COUT:   jmp (CSWL)
        AT $FDF0
COUT1:  jmp COUT1B
        AT $FE80
SETINV: ldy #$3F
        bne SETFLG
        AT $FE84
SETNORM: ldy #$FF
SETFLG: sty INVFLG
        rts
        AT $FE89
SETKBD: lda #<KEYIN
        sta KSWL
        lda #>KEYIN
        sta KSWH
        rts
        AT $FE93
SETVID: lda #<COUT1
        sta CSWL
        lda #>COUT1
        sta CSWH
        rts
        AT $FF2D
PRERR:  jmp PRERRB
        AT $FF3A
BELL:   lda #$87
        jmp COUT
        AT $FF3F
IOREST: jmp IORESTB
        AT $FF4A
IOSAVE: jmp IOSAVEB
        AT $FF58
IORTS:  rts
OLDRST: jmp RESET               ; $FF59
        AT $FF65
MON:    jmp MONB
        AT $FF69
MONZ:   jmp MONZB

        AT $FFFA
        .word NMIV              ; NMI: through page 3
        .word RESET
        .word IRQ
