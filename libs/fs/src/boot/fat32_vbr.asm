; SPDX-License-Identifier: GPL-3.0-or-later
; Copyright (C) 2026 The DeckCast authors
;
; The BIOS boot code of a FAT32 volume that DeckCast writes. It starts the Windows boot manager (BOOTMGR) of
; the root folder. Written from the Microsoft FAT32 File System Specification (version 1.03) and the public
; description of how a loader starts BOOTMGR: the file is loaded at 2000:0000 and started there, with
; DL = drive number and the boot sector of the volume, with a correct BPB, at 0000:7C00.
;
; The output is 1024 bytes:
;   bytes 0 to 511     sector 0 of the volume. The FAT writer keeps bytes 0 to 89 (the jump and the BPB)
;                      and bytes 510 and 511 of its own boot sector, and copies bytes 90 to 509 from here.
;   bytes 512 to 1023  the second part, for sector 2 of the volume (and its copy at sector 8).
; The first part loads the second part to 0000:7E00. The second part finds BOOTMGR in the root folder, loads
; all of it with the FAT, and starts it. The code uses INT 13h AH=42h (LBA) and 386 instructions.
; Assemble with: nasm -f bin -o fat32_vbr.bin fat32_vbr.asm

        bits    16
        org     0x7C00

; The fields of the BPB (FAT32 specification, section 3).
bpb_bytes_per_sector    equ     0x7C00 + 11     ; word
bpb_sectors_per_cluster equ     0x7C00 + 13     ; byte
bpb_reserved_sectors    equ     0x7C00 + 14     ; word
bpb_fat_count           equ     0x7C00 + 16     ; byte
bpb_hidden_sectors      equ     0x7C00 + 28     ; dword
bpb_fat_size            equ     0x7C00 + 36     ; dword
bpb_root_cluster        equ     0x7C00 + 44     ; dword
bpb_drive_number        equ     0x7C00 + 64     ; byte

kFolderBuffer   equ     0xA000          ; One sector of the root folder (up to 4096 bytes).
kFatBuffer      equ     0xB000          ; One sector of the FAT (up to 4096 bytes).
kLoadSegment    equ     0x2000          ; BOOTMGR goes to 2000:0000.

; ---------------------------------------------------------------------------------------------------------------
; Sector 0.
        jmp     short start
        nop
        times   90 - ($ - $$) db 0      ; The OEM name and the BPB: the FAT writer puts them here.

start:
        cli
        xor     ax, ax
        mov     ds, ax
        mov     es, ax
        mov     ss, ax
        mov     sp, 0x7C00
        sti
        cld
        mov     [bpb_drive_number], dl  ; BOOTMGR reads the drive number from the BPB.

        mov     ah, 0x41                ; The LBA functions are necessary.
        mov     bx, 0x55AA
        int     0x13
        jc      no_lba
        cmp     bx, 0xAA55
        jne     no_lba
        test    cl, 1
        jz      no_lba

        mov     eax, 2                  ; Load the second part from sector 2 of the volume.
        mov     bx, 0x7E00
        call    read_sector
        cmp     word [0x7E00 + 510], 0xAA55
        jne     no_second_part
        jmp     second_part

no_lba:
        mov     si, msg_no_lba
        jmp     fail
no_second_part:
        mov     si, msg_no_second_part
        jmp     fail

; Reads one sector of the volume. EAX = the sector from the start of the volume, ES:BX = the buffer.
; It keeps all registers. It stops with a message after a read error.
read_sector:
        pushad
        add     eax, [bpb_hidden_sectors]
        push    dword 0
        push    eax
        push    es
        push    bx
        push    word 1
        push    word 16
        mov     si, sp
        mov     ah, 0x42
        mov     dl, [bpb_drive_number]
        int     0x13
        lea     sp, [si + 16]
        jc      .error
        popad
        ret
.error:
        mov     si, msg_read
        ; Continue to fail.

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

msg_no_lba              db      "No LBA BIOS", 0
msg_no_second_part      db      "Boot code missing", 0
msg_read                db      "Disk read error", 0

%if ($ - $$) > 510
%error "The first part is longer than 510 bytes"
%endif
        times   510 - ($ - $$) db 0
        dw      0xAA55

; ---------------------------------------------------------------------------------------------------------------
; Sector 2: the second part, at 0000:7E00.
second_part:
        movzx   eax, word [bpb_reserved_sectors]
        mov     [fat_start], eax
        mov     eax, [bpb_fat_size]
        movzx   ecx, byte [bpb_fat_count]
        mul     ecx
        add     eax, [fat_start]
        mov     [data_start], eax

        ; Find BOOTMGR in the root folder.
        mov     eax, [bpb_root_cluster]
.folder_cluster:
        mov     [cluster], eax
        call    cluster_sector
        movzx   ecx, byte [bpb_sectors_per_cluster]
.folder_sector:
        mov     bx, kFolderBuffer
        call    read_sector
        mov     di, kFolderBuffer
        mov     dx, [bpb_bytes_per_sector]
        shr     dx, 5                   ; 32 bytes for each entry.
.entry:
        cmp     byte [di], 0            ; The end of the folder.
        je      not_found
        test    byte [di + 11], 0x18    ; Not a folder, a volume label or a long name entry.
        jnz     .next_entry
        pusha
        mov     si, loader_name
        mov     cx, 11
        repe    cmpsb
        popa
        je      found
.next_entry:
        add     di, 32
        dec     dx
        jnz     .entry
        inc     eax
        loop    .folder_sector
        mov     eax, [cluster]
        call    next_cluster
        cmp     eax, 0x0FFFFFF8
        jb      .folder_cluster

not_found:
        mov     si, msg_not_found
        jmp     fail

found:
        mov     ax, [di + 20]           ; The first cluster: high word at 20, low word at 26.
        shl     eax, 16
        mov     ax, [di + 26]
        mov     [cluster], eax
        mov     eax, [di + 28]          ; The size of the file.
        test    eax, eax
        jz      not_found

        ; The file must fit between 2000:0000 and the end of low memory (INT 12h, in KiB).
        push    eax
        int     0x12
        movzx   ebx, ax
        shl     ebx, 10
        sub     ebx, kLoadSegment * 16
        pop     eax
        cmp     eax, ebx
        ja      too_large

        movzx   ecx, word [bpb_bytes_per_sector]
        lea     eax, [eax + ecx - 1]    ; The sectors to read.
        xor     edx, edx
        div     ecx
        mov     [left], eax
        mov     word [load_segment], kLoadSegment

.file_cluster:
        mov     eax, [cluster]
        cmp     eax, 2
        jb      broken
        cmp     eax, 0x0FFFFFF8
        jae     broken
        call    cluster_sector
        movzx   ecx, byte [bpb_sectors_per_cluster]
.file_sector:
        push    es
        mov     es, [load_segment]
        xor     bx, bx
        call    read_sector
        pop     es
        mov     bx, [bpb_bytes_per_sector]
        shr     bx, 4
        add     [load_segment], bx
        dec     dword [left]
        jz      start_loader
        inc     eax
        loop    .file_sector
        mov     eax, [cluster]
        call    next_cluster
        mov     [cluster], eax
        jmp     .file_cluster

start_loader:
        mov     dl, [bpb_drive_number]
        xor     ax, ax
        mov     ds, ax
        mov     es, ax
        jmp     kLoadSegment:0x0000

too_large:
        mov     si, msg_too_large
        jmp     fail
broken:
        mov     si, msg_broken
        jmp     fail

; Gives in EAX the first sector (from the start of the volume) of the cluster in EAX. Keeps ECX and EDX.
cluster_sector:
        push    ecx
        push    edx
        sub     eax, 2
        movzx   ecx, byte [bpb_sectors_per_cluster]
        mul     ecx
        add     eax, [data_start]
        pop     edx
        pop     ecx
        ret

; Gives in EAX the FAT entry of the cluster in EAX (the next cluster). Keeps the other registers.
next_cluster:
        push    ebx
        push    ecx
        push    edx
        shl     eax, 2                  ; 4 bytes for each entry.
        movzx   ecx, word [bpb_bytes_per_sector]
        xor     edx, edx
        div     ecx                     ; EAX = sector of the FAT, EDX = offset in it.
        add     eax, [fat_start]
        cmp     eax, [fat_sector]
        je      .loaded
        mov     [fat_sector], eax
        mov     bx, kFatBuffer
        call    read_sector
.loaded:
        mov     bx, dx
        mov     eax, [kFatBuffer + bx]
        and     eax, 0x0FFFFFFF
        pop     edx
        pop     ecx
        pop     ebx
        ret

loader_name     db      "BOOTMGR    "
msg_not_found   db      "BOOTMGR is missing", 0
msg_too_large   db      "BOOTMGR is too large", 0
msg_broken      db      "BOOTMGR is damaged", 0

fat_start       dd      0
data_start      dd      0
cluster         dd      0
left            dd      0
fat_sector      dd      0xFFFFFFFF
load_segment    dw      0

%if ($ - $$) > 1022
%error "The second part is longer than 510 bytes"
%endif
        times   1022 - ($ - $$) db 0
        dw      0xAA55
