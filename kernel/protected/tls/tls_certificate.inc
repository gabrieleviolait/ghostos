; Explicit SHA-256 pin of a DER leaf certificate. This trust policy is
; used by the loopback TLS client. It intentionally requires an exact pin.

tls_set_certificate_pin:
    pushad
    cmp byte [tls_peer_phase], TLS_PHASE_STOPPED
    jne .unavailable
    cmp byte [rtl8139_tcp_state], TCP_STATE_ESTABLISHED
    jne .unavailable
    mov byte [tls_pin_ready], 0
    mov esi, pm_cmd_buffer
    call pm_skip_first_word
    call pm_skip_spaces
    mov edi, tls_certificate_pin
    call pm_parse_hex32
    jc .usage
    mov byte [tls_pin_ready], 1
    mov esi, tls_pin_set_msg
    jmp .print
.usage:
    mov esi, tls_pin_usage_msg
    jmp .print
.unavailable:
    mov esi, tls_pin_unavailable_msg
.print:
    call pm_print_string
    popad
    ret

; ESI = 64 hexadecimal digits followed by end of command, EDI = output.
pm_parse_hex32:
    mov ecx, 32
    cld
.byte:
    lodsb
    call tls_pin_hex_digit
    jc .invalid
    mov ah, al
    shl ah, 4
    lodsb
    call tls_pin_hex_digit
    jc .invalid
    or al, ah
    stosb
    loop .byte
    call pm_skip_spaces
    cmp byte [esi], 0
    jne .invalid
    clc
    ret
.invalid:
    stc
    ret

tls_pin_hex_digit:
    sub al, '0'
    cmp al, 9
    jbe .ok
    add al, '0'
    or al, 20h
    sub al, 'a'
    cmp al, 5
    ja .fail
    add al, 10
.ok:
    clc
    ret
.fail:
    stc
    ret

; ESI = complete Certificate handshake message, EAX = length.
; TLS accepts a single DER leaf with an RSA key. Relay identity is bound
; to its hash by the Tor CERTS handshake.
tls_check_server_leaf:
    pushad
    cmp eax, 14
    jb .fail
    cmp byte [esi + 4], 0           ; empty server certificate_request_context
    jne .fail
    lea ebp, [esi + eax]
    mov ecx, [esi + 4]
    bswap ecx
    sub eax, 8
    cmp ecx, eax
    jne .fail
    mov ecx, [esi + 8]
    bswap ecx
    shr ecx, 8
    test ecx, ecx
    jz .fail
    add esi, 11
    lea ebx, [esi + ecx]
    lea eax, [ebx + 2]
    cmp eax, ebp                   ; no unsolicited certificate extensions
    jne .fail
    cmp word [ebx], 0
    jne .fail
    mov edi, tls_peer_leaf_hash
    call sha256_hash_buffer
    cmp byte [tls_pin_ready], 1
    jne .public_key
    push esi
    mov esi, tls_peer_leaf_hash
    mov edi, tls_certificate_pin
    mov ecx, 8
    cld
    repe cmpsd
    pop esi
    jne .fail
.public_key:
    mov edi, ebx
    call tls_der_rsa_public_key
    jc .fail
    mov [tls_certificate_modulus], esi
    popad
    clc
    ret
.fail:
    popad
    stc
    ret

; ESI = complete CertificateVerify, EAX = length, EBX = transcript prefix length.
tls_check_certificate_verify:
    pushad
    cmp eax, 8 + RSA_BYTES
    jne .fail
    cmp dword [esi + 4], 00010408h  ; rsa_pss_rsae_sha256 and 256-byte signature
    jne .fail
    lea ebp, [esi + 8]
    mov esi, [tls_transcript]
    mov ecx, ebx
    mov edi, tls_verify_context_hash
    call sha256_hash_buffer
    mov esi, tls_verify_context
    mov ecx, tls_verify_context_len
    mov edi, tls_transcript_hash
    call sha256_hash_buffer
    mov esi, [tls_certificate_modulus]
    test esi, esi
    jz .fail
    mov edi, ebp
    mov edx, tls_transcript_hash
    call rsa2048_pss_sha256_verify
    jc .fail
    popad
    clc
    ret
.fail:
    popad
    stc
    ret

; ESI = DER start, EDI = parent end. Return EAX = tag, ESI = value,
; EDX = exclusive end. Reject indefinite and non-minimal lengths.
tls_der_read:
    push ecx
    push ebx
    lea edx, [esi + 2]
    cmp edx, edi
    ja .fail
    movzx eax, byte [esi]
    movzx ecx, byte [esi + 1]
    add esi, 2
    test cl, 80h
    jz .length
    and cl, 7Fh
    cmp ecx, 1
    jb .fail
    cmp ecx, 3
    ja .fail
    lea edx, [esi + ecx]
    cmp edx, edi
    ja .fail
    cmp byte [esi], 0
    je .fail
    xor edx, edx
.long:
    movzx ebx, byte [esi]
    inc esi
    shl edx, 8
    or edx, ebx
    loop .long
    mov ecx, edx
    cmp ecx, 128
    jb .fail
.length:
    lea edx, [esi + ecx]
    cmp edx, edi
    ja .fail
    pop ebx
    pop ecx
    clc
    ret
.fail:
    pop ebx
    pop ecx
    stc
    ret

; Extract a 2048-bit rsaEncryption subjectPublicKeyInfo with e=65537.
%macro TLS_DER_EXPECT 1
    call tls_der_read
    jc .fail
    cmp al, %1
    jne .fail
%endmacro

tls_der_rsa_public_key:
    TLS_DER_EXPECT 30h              ; Certificate
    cmp edx, edi
    jne .fail
    TLS_DER_EXPECT 30h              ; TBSCertificate
    mov edi, edx
    cmp esi, edi
    jae .fail
    cmp byte [esi], 0A0h            ; optional explicit version
    jne .serial
    TLS_DER_EXPECT 0A0h
    mov esi, edx
.serial:
    TLS_DER_EXPECT 2
    mov esi, edx
    mov ecx, 4                     ; signature, issuer, validity, subject
.skip:
    TLS_DER_EXPECT 30h
    mov esi, edx
    loop .skip
    TLS_DER_EXPECT 30h              ; SubjectPublicKeyInfo
    mov edi, edx
    TLS_DER_EXPECT 30h              ; AlgorithmIdentifier
    mov ecx, edx
    sub ecx, esi
    cmp ecx, tls_rsa_algorithm_len
    jne .fail
    push edi
    mov edi, tls_rsa_algorithm
    repe cmpsb
    pop edi
    jne .fail
    TLS_DER_EXPECT 3                ; BIT STRING
    cmp edx, edi
    jne .fail
    cmp esi, edi
    jae .fail
    cmp byte [esi], 0               ; no unused bits
    jne .fail
    inc esi
    TLS_DER_EXPECT 30h              ; RSAPublicKey
    cmp edx, edi
    jne .fail
    TLS_DER_EXPECT 2                ; modulus
    mov eax, edx
    sub eax, esi
    cmp eax, RSA_BYTES + 1
    jne .fail
    cmp byte [esi], 0
    jne .fail
    test byte [esi + 1], 80h
    jz .fail
    lea eax, [edx + 5]
    cmp eax, edi
    jne .fail
    cmp dword [edx], 00010302h
    jne .fail
    cmp byte [edx + 4], 1
    jne .fail
    inc esi
    clc
    ret
.fail:
    stc
    ret

tls_verify_context:
    times 64 db ' '
    db 'TLS 1.3, server CertificateVerify',0
tls_verify_context_hash times 32 db 0
tls_verify_context_len equ $ - tls_verify_context
tls_rsa_algorithm db 6,9,2Ah,86h,48h,86h,0F7h,0Dh,1,1,1,5,0
tls_rsa_algorithm_len equ $ - tls_rsa_algorithm
tls_certificate_pin times 32 db 0
tls_peer_leaf_hash times 32 db 0
tls_certificate_modulus dd 0
tls_pin_ready db 0
tls_pin_set_msg db 'TLS certificate pin set',13,0
tls_pin_usage_msg db 'Usage: tlspin SHA256_HEX',13,0
tls_pin_unavailable_msg db 'Connect TCP before setting a TLS certificate pin',13,0
