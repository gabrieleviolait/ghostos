; GhostTLS authenticated server handshake record opener.
; ESI = record, ECX = available byte count, EDI = output (may alias ciphertext).
; EAX:EDX = sequence number high:low (host order).
; Server handshake key/IV must have been derived. CF on failure.
; On success EAX = content length, EDX = inner ContentType.
TLS_RECORD_MAX_CIPHERTEXT equ AEAD_OPEN_MAX_CT + 16
TLS_RECORD_MAX_PLAINTEXT equ 1 << 14
[BITS 32]
tls_open_server_handshake_record:
    cmp byte [tls_handshake_key_iv_ready], 1
    jne .not_ready
    push ebx
    push ebp
    mov ebp, tls_server_hs_key
    mov ebx, tls_server_hs_iv
    mov byte [tls_open_content_type], 16h
    call tls_open_record
    pop ebp
    pop ebx
    ret
.not_ready:
    stc
    ret

; As above, with EBP = read key, EBX = IV and tls_open_content_type set.
tls_open_record:
    pushad
    mov [tls_open_desc], ebp
    mov ebp, ebx
    cmp ecx, 5
    jb .fail
    cmp byte [esi], 17h
    jne .fail
    cmp word [esi + 1], 0303h
    jne .fail
    movzx ebx, byte [esi + 3]
    shl ebx, 8
    mov bl, [esi + 4]
    cmp ebx, 17
    jb .fail
    cmp ebx, TLS_RECORD_MAX_CIPHERTEXT
    ja .fail
    sub ecx, 5
    cmp ebx, ecx
    ja .fail
    ; Nonce = static IV XOR padded 64-bit network-order sequence.
    mov ecx, [ebp]
    mov [tls_open_nonce], ecx
    bswap eax
    xor eax, [ebp + 4]
    mov [tls_open_nonce + 4], eax
    bswap edx
    xor edx, [ebp + 8]
    mov [tls_open_nonce + 8], edx
    mov [tls_open_desc + 8], esi
    add esi, 5
    mov [tls_open_desc + 16], esi
    sub ebx, 16
    mov [tls_open_desc + 20], ebx
    add esi, ebx
    mov [tls_open_desc + 24], esi
    mov [tls_open_desc + 28], edi
    mov esi, tls_open_desc
    call aead_open
    jc .fail
    ; Strip TLSInnerPlaintext zero padding; find actual content type.
    mov ecx, [tls_open_desc + 20]
    mov edi, [tls_open_desc + 28]
.strip:
    test ecx, ecx
    jz .bad_inner
    dec ecx
    movzx edx, byte [edi + ecx]
    test edx, edx
    jz .strip
    cmp ecx, TLS_RECORD_MAX_PLAINTEXT
    ja .bad_inner
    cmp dl, [tls_open_content_type]
    je .ok
    cmp edx, 15h
    je .ok
    cmp byte [tls_open_content_type], 17h
    jne .bad_inner
    cmp edx, 16h                   ; post-handshake messages
    jne .bad_inner
.ok:
    mov [esp + 28], ecx
    mov [esp + 20], edx
    popad
    clc
    ret
.bad_inner:
    mov ecx, [tls_open_desc + 20]
    xor eax, eax
    cld
    rep stosb
.fail:
    popad
    stc
    ret

tls_open_nonce times 12 db 0
tls_open_content_type db 0
tls_open_desc:
    dd 0, tls_open_nonce, 0, 5, 0, 0, 0, 0
