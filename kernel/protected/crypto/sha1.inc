; SHA-1 for Tor rolling relay digests. Each context is 92 bytes.
SHA1_CONTEXT_SIZE equ 20 + 8 + 64

; EDX = context. SHA-1 is used only where the Tor wire format requires it.
sha1_init:
    mov dword [edx], 67452301h
    mov dword [edx + 4], 0EFCDAB89h
    mov dword [edx + 8], 98BADCFEh
    mov dword [edx + 12], 10325476h
    mov dword [edx + 16], 0C3D2E1F0h
    mov dword [edx + 20], 0         ; block bytes used
    mov dword [edx + 24], 0         ; total byte count
    ret

; EDX = context, ESI/ECX = input.
sha1_update:
    pushad
    cld
    add [edx + 24], ecx
    mov ebp, ecx
.next:
    test ebp, ebp
    jz .done
    mov ebx, [edx + 20]
    mov ecx, 64
    sub ecx, ebx
    cmp ebp, ecx
    jae .copy
    mov ecx, ebp
.copy:
    sub ebp, ecx
    add [edx + 20], ecx
    lea edi, [edx + ebx + 28]
    rep movsb
    cmp dword [edx + 20], 64
    jne .done
    call sha1_compress
    mov dword [edx + 20], 0
    jmp .next
.done:
    popad
    ret

; EDX = context, EDI = 20-byte digest. Finalization consumes the context.
sha1_final:
    pushad
    cld
    mov ebx, [edx + 20]
    lea edi, [edx + ebx + 28]
    mov al, 80h
    stosb
    xor eax, eax
    mov ecx, 63
    sub ecx, ebx
    rep stosb
    cmp ebx, 56
    jb .length
    call sha1_compress
    lea edi, [edx + 28]
    mov ecx, 16
    rep stosd
.length:
    mov eax, [edx + 24]
    mov ebx, eax
    shr ebx, 29
    shl eax, 3
    bswap ebx
    bswap eax
    mov [edx + 28 + 56], ebx
    mov [edx + 28 + 60], eax
    call sha1_compress
    mov esi, edx
    mov edi, [esp]
    mov ecx, 5
.digest:
    lodsd
    bswap eax
    stosd
    loop .digest
    popad
    ret

sha1_compress:
    pushad
    cld
    push edx
    lea esi, [edx + 28]
    mov edi, sha1_schedule
    mov ecx, 16
.load:
    lodsd
    bswap eax
    stosd
    loop .load
    mov ecx, 16
.expand:
    mov eax, [sha1_schedule + ecx * 4 - 12]
    xor eax, [sha1_schedule + ecx * 4 - 32]
    xor eax, [sha1_schedule + ecx * 4 - 56]
    xor eax, [sha1_schedule + ecx * 4 - 64]
    rol eax, 1
    mov [sha1_schedule + ecx * 4], eax
    inc ecx
    cmp ecx, 80
    jb .expand

    mov eax, [edx]
    mov ebx, [edx + 4]
    mov ecx, [edx + 8]
    mov esi, [edx + 12]
    mov edi, [edx + 16]
    xor ebp, ebp
.round:
    cmp ebp, 20
    jb .choice
    cmp ebp, 40
    jb .parity1
    cmp ebp, 60
    jb .majority
    mov edx, ebx
    xor edx, ecx
    xor edx, esi
    add edx, 0CA62C1D6h
    jmp .step
.choice:
    mov edx, ecx
    xor edx, esi
    and edx, ebx
    xor edx, esi
    add edx, 5A827999h
    jmp .step
.parity1:
    mov edx, ebx
    xor edx, ecx
    xor edx, esi
    add edx, 6ED9EBA1h
    jmp .step
.majority:
    mov edx, ebx
    xor edx, ecx
    and edx, esi
    push eax
    mov eax, ebx
    and eax, ecx
    or edx, eax
    pop eax
    add edx, 8F1BBCDCh
.step:
    rol eax, 5
    add edx, eax
    add edx, edi
    add edx, [sha1_schedule + ebp * 4]
    mov edi, esi
    mov esi, ecx
    mov ecx, ebx
    ror ecx, 2
    mov ebx, eax
    ror ebx, 5
    mov eax, edx
    inc ebp
    cmp ebp, 80
    jb .round
    pop edx
    add [edx], eax
    add [edx + 4], ebx
    add [edx + 8], ecx
    add [edx + 12], esi
    add [edx + 16], edi
    popad
    ret

sha1_schedule times 80 dd 0
