; Verify a relay's Ed25519 chain and bind it to the exact TLS leaf.
; ESI/ECX = CERTS body, EDI = expected Ed25519 relay identity (32 bytes),
; EDX = SHA-256 of the TLS leaf (32 bytes), EAX = current Unix hours.
; CF on malformed, expired, untrusted, or incorrectly signed input.
tor_verify_relay_certs:
    pushad
    cld
    mov [tor_certs_now], eax
    mov [tor_certs_identity], edi
    mov [tor_certs_leaf_hash], edx
    test ecx, ecx
    jz .fail
    lea ebp, [esi + ecx]
    xor eax, eax
    mov edi, tor_cert_slots
    mov ecx, (tor_cert_slots_end - tor_cert_slots) / 4
    rep stosd
    movzx ebx, byte [esi]
    inc esi
.next:
    test ebx, ebx
    jz .verify
    lea edi, [esi + 3]
    cmp edi, ebp
    ja .fail
    movzx eax, byte [esi]
    bts dword [tor_cert_seen], eax
    jc .fail
    movzx ecx, word [esi + 1]
    xchg cl, ch
    lea esi, [edi + ecx]
    cmp esi, ebp
    ja .fail
    cmp al, 4
    je .store
    cmp al, 5
    jne .advance
.store:
    mov [tor_cert_slots + (eax - 4) * 8], edi
    mov [tor_cert_slots + (eax - 4) * 8 + 4], ecx
.advance:
    dec ebx
    jmp .next
.verify:
    mov esi, [tor_cert_slots]
    mov ecx, [tor_cert_slots + 4]
    mov edi, [tor_certs_identity]
    mov bl, 4
    xor edx, edx
    call tor_verify_ed_certificate
    jc .fail
    lea edi, [esi + 7]               ; the now-certified signing key
    mov esi, [tor_cert_slots + 8]
    mov ecx, [tor_cert_slots + 12]
    mov edx, [tor_certs_leaf_hash]
    mov bl, 5
    call tor_verify_ed_certificate
    jc .fail
    popad
    clc
    ret
.fail:
    popad
    stc
    ret

; ESI/ECX = certificate, BL = type, EDI = signer. If EDX is nonzero it
; points to the required 32-byte subject value. Registers preserved.
tor_verify_ed_certificate:
    pushad
    cmp ecx, 40 + 64
    jb .fail
    mov ebp, esi                     ; start of signed message
    lea esi, [esi + ecx - 64]         ; end of signed message
    cmp byte [ebp], 1
    jne .fail
    cmp byte [ebp + 1], bl
    jne .fail
    mov eax, [ebp + 2]
    bswap eax
    cmp eax, [tor_certs_now]
    jbe .fail
    cmp byte [ebp + 6], 1            ; legacy key-type encoding in type 5
    je .subject
    cmp bl, 5
    jne .fail
    cmp byte [ebp + 6], 3
    jne .fail
.subject:
    test edx, edx
    jz .extensions
    push esi
    push edi
    mov esi, edx
    lea edi, [ebp + 7]
    mov ecx, 8
    repe cmpsd
    pop edi
    pop esi
    jne .fail
.extensions:
    movzx ecx, byte [ebp + 39]
    lea edx, [ebp + 40]
    xor ebx, ebx                     ; signer extension seen
.next_ext:
    test ecx, ecx
    jz .check_ext_end
    lea eax, [edx + 4]
    cmp eax, esi
    ja .fail
    push ecx
    movzx ecx, word [edx]
    xchg cl, ch
    add eax, ecx
    cmp eax, esi
    ja .fail_count
    cmp byte [edx + 2], 4
    je .signer_ext
    test byte [edx + 3], 1
    jnz .fail_count
    jmp .next_field
.signer_ext:
    test ebx, ebx
    jnz .fail_count
    cmp ecx, 32
    jne .fail_count
    push esi
    push edi
    lea esi, [edx + 4]
    mov ecx, 8
    repe cmpsd
    pop edi
    pop esi
    jne .fail_count
    inc ebx
.next_field:
    mov edx, eax
    pop ecx
    dec ecx
    jmp .next_ext
.check_ext_end:
    cmp edx, esi
    jne .fail
    cmp byte [ebp + 1], 4
    jne .signature
    test ebx, ebx
    jz .fail
.signature:
    mov ecx, esi
    sub ecx, ebp
    mov edx, ebp
    xchg esi, edi
    call ed25519_verify
    popad
    ret
.fail_count:
    pop ecx
.fail:
    popad
    stc
    ret

tor_certs_now dd 0
tor_certs_identity dd 0
tor_certs_leaf_hash dd 0
tor_cert_slots times 4 dd 0
tor_cert_seen times 8 dd 0
tor_cert_slots_end:
