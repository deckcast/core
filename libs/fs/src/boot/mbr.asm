; SPDX-License-Identifier: GPL-3.0-or-later
; Copyright (C) 2026 The DeckCast authors
;
; The BIOS boot code of the master boot record (MBR) that DeckCast writes. Written from the public MBR layout.
; The BIOS loads this sector at 0000:7C00 and starts it with DL set to the drive number. The code:
;   1. Moves itself to 0000:0600.
;   2. Finds the first partition with the boot flag (80h).
;   3. Reads the first sector of that partition to 0000:7C00 with INT 13h AH=42h (LBA).
;      If the BIOS has no LBA functions, it uses INT 13h AH=02h with the CHS fields of the partition.
;   4. Makes sure that the sector ends with 55h AAh.
;   5. Jumps to 0000:7C00 with DL = drive number and DS:SI = the partition entry.
; The code must be 440 bytes or less: the disk signature starts at byte 440.
; Assemble with: nasm -f bin -o mbr.bin mbr.asm

        bits    16
        org     0x0600

kTable  equ     0x0600 + 446            ; The partition table after the move.

start:
        cli
        xor     ax, ax
        mov     ss, ax
        mov     sp, 0x7C00
        mov     ds, ax
        mov     es, ax
        sti
        cld
        mov     si, 0x7C00              ; Move the 512 bytes of this sector to 0000:0600.
        mov     di, 0x0600
        mov     cx, 256
        rep     movsw
        jmp     0x0000:moved

moved:
        test    dl, 0x80                ; Some BIOSes give a drive number below 80h for a USB drive.
        jnz     .drive_ok
        mov     dl, 0x80
.drive_ok:
        mov     [drive], dl

        mov     si, kTable              ; Find the active partition.
        mov     cx, 4
.find:
        cmp     byte [si], 0x80
        je      found
        add     si, 16
        loop    .find
        mov     si, msg_no_active
        jmp     fail

found:
        mov     bp, si                  ; BP = the partition entry.
        mov     ah, 0x41                ; Are the LBA functions there?
        mov     bx, 0x55AA
        mov     dl, [drive]
        int     0x13
        jc      chs
        cmp     bx, 0xAA55
        jne     chs
        test    cl, 1
        jz      chs

        push    dword 0                 ; The disk address packet, on the stack.
        push    dword [bp + 8]          ; The first sector of the partition.
        push    word 0                  ; Segment of the buffer.
        push    word 0x7C00             ; Offset of the buffer.
        push    word 1                  ; One sector.
        push    word 16                 ; The size of the packet.
        mov     si, sp
        mov     ah, 0x42
        mov     dl, [drive]
        int     0x13
        lea     sp, [si + 16]
        jc      read_error
        jmp     check

chs:
        mov     ax, 0x0201              ; Read one sector with CHS.
        mov     bx, 0x7C00
        mov     dh, [bp + 1]
        mov     cx, [bp + 2]
        mov     dl, [drive]
        int     0x13
        jc      read_error

check:
        cmp     word [0x7DFE], 0xAA55
        jne     no_system
        mov     si, bp
        mov     dl, [drive]
        jmp     0x0000:0x7C00

read_error:
        mov     si, msg_read
        jmp     fail
no_system:
        mov     si, msg_no_system

; Writes the text at DS:SI (ends with 0), then gives control back to the BIOS with INT 18h.
fail:
        lodsb
        test    al, al
        jz      .done
        mov     ah, 0x0E
        mov     bx, 7
        int     0x10
        jmp     fail
.done:
        int     0x18
.halt:
        hlt
        jmp     .halt

drive           db      0x80
msg_no_active   db      "No active partition", 0
msg_read        db      "Disk read error", 0
msg_no_system   db      "No boot code on the partition", 0

%if ($ - $$) > 440
%error "The MBR code is longer than 440 bytes"
%endif
