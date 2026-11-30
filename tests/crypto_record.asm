; Linux i386 harness for the exact kernel crypto and record routines.
; NASM -f elf32, ld -m elf_i386. No network or guest OS required.
BITS 32
global _start
section .text
_start:
    cld
    call aeaddecrypttest
    cmp byte [test_pass], 1
    jne .fail
    mov esi, test_tls_record
    mov ecx, test_tls_record_len
    mov edi, test_out
    mov eax, 01020304h
    mov edx, 05060708h
    call tls_open_server_handshake_record
    jc .fail
    cmp eax, 6
    jne .fail
    cmp edx, 16h
    jne .fail
    cmp dword [test_out], 02000008h
    jne .fail
    cmp word [test_out + 4], 0
    jne .fail
    ; One byte short must fail before touching output.
    mov byte [test_out], 0A5h
    mov esi, test_tls_record
    mov ecx, test_tls_record_len - 1
    mov edi, test_out
    mov eax, 01020304h
    mov edx, 05060708h
    call tls_open_server_handshake_record
    jnc .fail
    cmp byte [test_out], 0A5h
    jne .fail
    ; Wrong sequence number must fail authentication.
    mov esi, test_tls_record
    mov ecx, test_tls_record_len
    mov edi, test_out
    mov eax, 01020304h
    mov edx, 05060709h
    call tls_open_server_handshake_record
    jnc .fail
    cmp byte [test_out], 0A5h
    jne .fail
    ; Correct sequence but a modified tag also fails.
    xor byte [test_tls_record + test_tls_record_len - 1], 1
    mov esi, test_tls_record
    mov ecx, test_tls_record_len
    mov edi, test_out
    mov eax, 01020304h
    mov edx, 05060708h
    call tls_open_server_handshake_record
    jnc .fail
    cmp byte [test_out], 0A5h
    jne .fail
    xor ebx, ebx
    jmp .exit
.fail:
    mov ebx, 1
.exit:
    mov eax, 1
    int 80h

pm_print_string:
    cmp esi, aead_decrypt_pass_msg
    jne .done
    mov byte [test_pass], 1
.done:
    ret

; The kernel includes mix instructions with writable static scratch data.
section .ghostcrypto progbits alloc exec write align=16
%include "kernel/protected/crypto/chacha20.inc"
%include "kernel/protected/crypto/poly1305.inc"
%include "kernel/protected/crypto/chacha20_poly1305.inc"
%include "kernel/protected/tls/tls_record.inc"
tls_handshake_key_iv_ready db 1
tls_server_hs_key db 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
tls_server_hs_iv db 0,1,2,3,4,5,6,7,8,9,10,11
test_pass db 0
test_out times 1536 db 0
; Independently generated with Python cryptography ChaCha20Poly1305.
; seq=0102030405060708, inner plaintext=080000020000160000.
test_tls_record db 0x17,0x03,0x03,0x00,0x19,0x7d,0x97,0x23,0x89,0x71,0x19,0x17,0x7e,0xe6,0x6b,0x28,0x7b,0x68,0xb5,0xb7,0x4a,0x88,0xa8,0xc5,0xbd,0xd3,0x68,0xdb,0x5e,0x7b
test_tls_record_len equ $ - test_tls_record

section .note.GNU-stack noalloc noexec nowrite progbits
