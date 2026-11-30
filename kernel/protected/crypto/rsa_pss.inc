; RSASSA-PSS with SHA-256, MGF1-SHA256, 32-byte salt, a 2048-bit
; RSA modulus and e=65537. Operates exclusively on public inputs.
; ESI = big-endian modulus, EDI = big-endian signature, EDX = message hash.
; CF means signature verification failed. All registers preserved.
RSA_BYTES equ 256
RSA_WORDS equ RSA_BYTES / 4

rsa2048_pss_sha256_verify:
    pushad
    cld
    test byte [esi], 80h
    jz .fail
    test byte [esi + RSA_BYTES - 1], 1
    jz .fail
    mov [rsa_message_hash], edx
    push edi
    mov edi, rsa_modulus
    call rsa_reverse_words
    pop esi
    mov edi, rsa_signature
    call rsa_reverse_words
    mov edi, rsa_signature
    call rsa_at_least_modulus
    jae .fail
    mov esi, rsa_signature
    mov edi, rsa_value
    mov ecx, RSA_WORDS
    rep movsd
    mov ecx, 16
.square:
    mov esi, rsa_value
    mov edx, esi
    mov edi, esi
    call rsa_mul_mod
    loop .square
    mov esi, rsa_value
    mov edx, rsa_signature
    mov edi, esi
    call rsa_mul_mod
    mov edi, rsa_encoded
    call rsa_reverse_words
    call rsa_pss_check_encoding
    jc .fail
    popad
    clc
    ret
.fail:
    popad
    stc
    ret

; Convert between a big-endian octet string and little-endian limbs.
rsa_reverse_words:
    push ecx
    push edi
    mov ecx, RSA_WORDS
.word:
    mov eax, [esi + ecx * 4 - 4]
    bswap eax
    stosd
    loop .word
    pop edi
    pop ecx
    ret

; Sets unsigned comparison flags for [EDI] versus the modulus.
rsa_at_least_modulus:
    push ecx
    push eax
    mov ecx, RSA_WORDS
.word:
    mov eax, [edi + ecx * 4 - 4]
    cmp eax, [rsa_modulus + ecx * 4 - 4]
    jne .done
    loop .word
.done:
    pop eax
    pop ecx
    ret

; Add two reduced residues (EDI += ESI mod N). Operands may alias.
rsa_add_mod:
    pushad
    xor ebx, ebx
    mov ecx, RSA_WORDS
.add:
    mov eax, [esi + ebx * 4]
    adc [edi + ebx * 4], eax
    inc ebx
    loop .add
    jc .subtract
    call rsa_at_least_modulus
    jb .done
.subtract:
    xor ebx, ebx
    mov ecx, RSA_WORDS
.sub:
    mov eax, [rsa_modulus + ebx * 4]
    sbb [edi + ebx * 4], eax
    inc ebx
    loop .sub
.done:
    popad
    ret

; Compute EDI = ESI * EDX mod N by doubling the accumulator for
; each bit of EDX, then adding ESI when that public bit is set.
rsa_mul_mod:
    pushad
    push edi
    mov edi, rsa_accumulator
    xor eax, eax
    mov ecx, RSA_WORDS
    rep stosd
    mov edi, rsa_accumulator
    mov ebp, RSA_BYTES * 8 - 1
.bit:
    push esi
    mov esi, edi
    call rsa_add_mod
    pop esi
    bt [edx], ebp
    jnc .next
    call rsa_add_mod
.next:
    dec ebp
    jns .bit
    mov esi, rsa_accumulator
    pop edi
    mov ecx, RSA_WORDS
    rep movsd
    popad
    ret

RSA_PSS_HASH equ 32
RSA_PSS_DB equ RSA_BYTES - RSA_PSS_HASH - 1
RSA_PSS_PAD equ RSA_PSS_DB - RSA_PSS_HASH - 1

rsa_pss_check_encoding:
    cmp byte [rsa_encoded + RSA_BYTES - 1], 0BCh
    jne .invalid
    test byte [rsa_encoded], 80h
    jnz .invalid
    mov esi, rsa_encoded + RSA_PSS_DB
    mov edi, rsa_mgf_seed
    mov ecx, RSA_PSS_HASH / 4
    rep movsd
    xor ebp, ebp
    mov ebx, rsa_encoded
.mgf:
    mov eax, ebp
    bswap eax
    mov [rsa_mgf_count], eax
    mov esi, rsa_mgf_seed
    mov ecx, RSA_PSS_HASH + 4
    mov edi, rsa_mgf_digest
    call sha256_hash_buffer
    mov esi, rsa_mgf_digest
    mov ecx, rsa_encoded + RSA_PSS_DB
    sub ecx, ebx
    cmp ecx, RSA_PSS_HASH
    jbe .xor_mask
    mov ecx, RSA_PSS_HASH
.xor_mask:
    lodsb
    xor [ebx], al
    inc ebx
    loop .xor_mask
    inc ebp
    cmp ebx, rsa_encoded + RSA_PSS_DB
    jb .mgf
    and byte [rsa_encoded], 7Fh

    mov edi, rsa_encoded
    xor eax, eax
    mov ecx, RSA_PSS_PAD
    repe scasb
    jne .invalid
    cmp byte [edi], 1
    jne .invalid
    mov esi, [rsa_message_hash]
    mov edi, rsa_hash_input + 8
    mov ecx, RSA_PSS_HASH / 4
    rep movsd
    mov esi, rsa_encoded + RSA_PSS_PAD + 1
    mov ecx, RSA_PSS_HASH / 4
    rep movsd
    mov esi, rsa_hash_input
    mov ecx, 8 + RSA_PSS_HASH * 2
    mov edi, rsa_mgf_digest
    call sha256_hash_buffer
    mov esi, rsa_mgf_digest
    mov edi, rsa_mgf_seed
    mov ecx, RSA_PSS_HASH / 4
    repe cmpsd
    jne .invalid
    clc
    ret
.invalid:
    stc
    ret

rsa_modulus times RSA_WORDS dd 0
rsa_signature times RSA_WORDS dd 0
rsa_value times RSA_WORDS dd 0
rsa_accumulator times RSA_WORDS dd 0
rsa_encoded times RSA_BYTES db 0
rsa_message_hash dd 0
rsa_mgf_seed times RSA_PSS_HASH db 0
rsa_mgf_count dd 0
rsa_mgf_digest times RSA_PSS_HASH db 0
rsa_hash_input times 8 + RSA_PSS_HASH * 2 db 0
