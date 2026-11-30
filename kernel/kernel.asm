; Ghost OS v1.5-alpha kernel
; Real-mode recovery shell plus protected-mode ghost32 runtime.

[BITS 16]
[ORG 0x1000]

%include "kernel/config.inc"

kernel_start:
    cli
    cld

    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ax, STACK_SEG
    mov ss, ax
    mov sp, STACK_TOP
    mov [boot_drive], dl

    call collect_e820_memory_map

    call set_text_mode
    call clear_screen
    call set_cursor_home

    mov si, banner
    call print_string

    call shell_loop

    jmp halt_cpu

halt_cpu:
    cli
.hang:
    hlt
    jmp .hang

%include "kernel/video_vga.inc"
%include "kernel/tui.inc"
%include "kernel/string.inc"
%include "kernel/math.inc"
%include "kernel/fat12.inc"
%include "kernel/browser.inc"
%include "kernel/data.inc"
%include "kernel/commands.inc"
%include "kernel/shell.inc"
%include "kernel/protected/gdt.inc"
%include "kernel/protected/idt.inc"
%include "kernel/protected/irq.inc"
%include "kernel/protected/paging.inc"
%include "kernel/protected/memory.inc"
%include "kernel/protected/page_alloc.inc"
%include "kernel/protected/heap.inc"
%include "kernel/protected/tasks.inc"
%include "kernel/protected/keyboard.inc"
%include "kernel/protected/vga32.inc"
%include "kernel/protected/fat12.inc"
%include "kernel/protected/browser32.inc"
%include "kernel/protected/pci.inc"
%include "kernel/protected/crypto/sha256.inc"
%include "kernel/protected/crypto/sha512.inc"
%include "kernel/protected/crypto/sha1.inc"
%include "kernel/protected/crypto/aes128.inc"
%include "kernel/protected/crypto/rsa_pss.inc"
%include "kernel/protected/crypto/hmac_sha256.inc"
%include "kernel/protected/crypto/hkdf_sha256.inc"
%include "kernel/protected/crypto/chacha20.inc"
%include "kernel/protected/crypto/poly1305.inc"
%include "kernel/protected/crypto/chacha20_poly1305.inc"
%include "kernel/protected/crypto/rng.inc"
%include "kernel/protected/crypto/curve25519.inc"
%include "kernel/protected/crypto/ed25519.inc"
%include "kernel/protected/rtc.inc"
%include "kernel/protected/tls/tls_key_schedule.inc"
%include "kernel/protected/tls/tls_clienthello.inc"
%include "kernel/protected/tls/tls_record.inc"
%include "kernel/protected/tls/tls_certificate.inc"
%include "kernel/protected/tls/tls_handshake.inc"
%include "kernel/protected/tls/tls_session.inc"
%include "kernel/protected/tor/ntor.inc"
%include "kernel/protected/tor/cells.inc"
%include "kernel/protected/tor/certificates.inc"
%include "kernel/protected/tor/channel.inc"
%include "kernel/protected/tor/circuit.inc"
%include "kernel/protected/tor/stream.inc"
%include "kernel/protected/net/rtl8139.inc"
%include "kernel/protected/syscalls.inc"
%include "kernel/protected/gex.inc"
%include "kernel/protected/shell32.inc"

times KERNEL_SIZE-($-$$) db 0
