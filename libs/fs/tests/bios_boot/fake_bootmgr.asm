; SPDX-License-Identifier: GPL-3.0-or-later
; Copyright (C) 2026 The DeckCast authors
;
; A test file that takes the place of BOOTMGR. tools/bios_boot_check.py makes it larger with a pattern and sets
; the fields below. When the boot code starts it at 2000:0000, it checks what BOOTMGR needs:
;   - DL is the drive number of the boot sector (80h).
;   - The boot sector at 0000:7C00 ends with 55h AAh and its BPB has the drive number and the hidden sectors.
;   - All of the file is in memory: the sum of all its 16-bit words is 0.
; It writes a line to COM1 and stops QEMU with the isa-debug-exit device (port F4h): 10h when all is correct.
; Assemble with: nasm -f bin -o fake_bootmgr.bin fake_bootmgr.asm

        bits    16
        org     0

        jmp     short start
        nop
        db      0
words   dd      0               ; Set by the script: the 16-bit words of the file.
hidden  dd      0               ; Set by the script: the expected hidden sectors.

start:
        movzx   bp, dl                  ; Keep DL in BP: the file must not change before its sum is known.
        mov     ax, cs
        mov     ds, ax

        mov     si, msg_start
        call    print
        mov     ax, bp
        call    print_hex8
        mov     si, msg_hidden
        call    print
        xor     ax, ax
        mov     es, ax
        mov     eax, [es:0x7C00 + 28]
        call    print_hex32

        ; The sum of the words, from 2000:0000, 64 KiB at a time.
        mov     ecx, [words]
        mov     bx, cs
        mov     es, bx
        xor     si, si
        xor     dx, dx
.sum:
        add     dx, [es:si]
        add     si, 2
        jnz     .same
        mov     bx, es
        add     bx, 0x1000
        mov     es, bx
.same:
        dec     ecx
        jnz     .sum
        mov     [sum], dx
        mov     si, msg_sum
        call    print
        mov     ax, [sum]
        call    print_hex16

        xor     ax, ax
        mov     es, ax
        mov     bl, 0x11                ; Bad, until all checks pass.
        cmp     bp, 0x80
        jne     .report
        cmp     word [es:0x7DFE], 0xAA55
        jne     .report
        cmp     byte [es:0x7C00 + 64], 0x80
        jne     .report
        mov     eax, [hidden]
        cmp     eax, [es:0x7C00 + 28]
        jne     .report
        cmp     word [sum], 0
        jne     .report
        mov     bl, 0x10
.report:
        mov     si, msg_ok
        cmp     bl, 0x10
        je      .write
        mov     si, msg_bad
.write:
        call    print
        mov     al, bl
        out     0xF4, al
.halt:
        cli
        hlt
        jmp     .halt

; Writes the text at DS:SI (ends with 0) to COM1.
print:
        lodsb
        test    al, al
        jz      .done
        call    put
        jmp     print
.done:
        ret

; Writes AL to COM1.
put:
        push    dx
        push    ax
        mov     dx, 0x3FD               ; Wait until the transmitter is empty.
.wait:
        in      al, dx
        test    al, 0x20
        jz      .wait
        pop     ax
        mov     dx, 0x3F8
        out     dx, al
        pop     dx
        ret

; Writes EAX, AX or AL as hexadecimal digits to COM1.
print_hex32:
        push    eax
        shr     eax, 16
        call    print_hex16
        pop     eax
print_hex16:
        push    ax
        mov     al, ah
        call    print_hex8
        pop     ax
print_hex8:
        push    ax
        shr     al, 4
        call    .digit
        pop     ax
        and     al, 0x0F
.digit:
        and     al, 0x0F
        add     al, '0'
        cmp     al, '9'
        jbe     .put
        add     al, 7
.put:
        jmp     put

sum             dw      0
msg_start       db      "FAKE BOOTMGR DL=", 0
msg_hidden      db      " HIDDEN=", 0
msg_sum         db      " SUM=", 0
msg_ok          db      " RESULT=OK", 13, 10, 0
msg_bad         db      " RESULT=BAD", 13, 10, 0

        align   2
