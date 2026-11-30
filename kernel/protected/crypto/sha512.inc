; SHA-512 with a 32-bit byte count. Public input, single caller.
; Uses integer register pairs so no SSE state or CPU extensions are needed.

%macro SHA512_ROT 2
    mov eax, [%1]
    mov edx, [%1 + 4]
    %if %2 >= 32
        xchg eax, edx
    %endif
    mov esi, eax
    shrd eax, edx, %2 & 31
    shrd edx, esi, %2 & 31
%endmacro

; EAX:EDX (low:high) = two rotations XOR a third rotation or a shift.
%macro SHA512_SIGMA 5
    SHA512_ROT %1, %2
    mov ebx, eax
    mov ecx, edx
    SHA512_ROT %1, %3
    xor ebx, eax
    xor ecx, edx
    %if %5
        mov eax, [%1]
        mov edx, [%1 + 4]
        shrd eax, edx, %4
        shr edx, %4
    %else
        SHA512_ROT %1, %4
    %endif
    xor eax, ebx
    xor edx, ecx
%endmacro

%macro SHA512_COPY 2
    mov ecx, [sha512_work + 8 * %2]
    mov ebx, [sha512_work + 8 * %2 + 4]
    mov [sha512_work + 8 * %1], ecx
    mov [sha512_work + 8 * %1 + 4], ebx
%endmacro

sha512_init:
    pushad
    mov esi, sha512_initial
    mov edi, sha512_state
    mov ecx, 16
    cld
    rep movsd
    mov dword [sha512_used], 0
    mov dword [sha512_total], 0
    popad
    ret

; ESI = input, ECX = byte count.
sha512_update:
    pushad
    add [sha512_total], ecx
    mov ebp, ecx
    cld
.next:
    test ebp, ebp
    jz .done
    mov ebx, [sha512_used]
    mov ecx, 128
    sub ecx, ebx
    cmp ebp, ecx
    jae .copy
    mov ecx, ebp
.copy:
    sub ebp, ecx
    add [sha512_used], ecx
    lea edi, [sha512_block + ebx]
    rep movsb
    cmp dword [sha512_used], 128
    jne .done
    call sha512_compress
    mov dword [sha512_used], 0
    jmp .next
.done:
    popad
    ret

; EDI = 64-byte digest.
sha512_final:
    pushad
    cld
    mov ebx, [sha512_used]
    lea edi, [sha512_block + ebx]
    mov al, 80h
    stosb
    xor eax, eax
    mov ecx, 127
    sub ecx, ebx
    rep stosb
    cmp ebx, 112
    jb .length
    call sha512_compress
    mov edi, sha512_block
    mov ecx, 32
    rep stosd
.length:
    mov eax, [sha512_total]
    mov edx, eax
    shr edx, 29
    shl eax, 3
    bswap edx
    bswap eax
    mov [sha512_block + 120], edx
    mov [sha512_block + 124], eax
    call sha512_compress
    mov esi, sha512_state
    mov edi, [esp]
    mov ecx, 8
.digest:
    mov eax, [esi + 4]
    bswap eax
    stosd
    lodsd
    bswap eax
    stosd
    add esi, 4
    loop .digest
    popad
    ret

sha512_compress:
    pushad
    cld
    mov esi, sha512_block
    mov edi, sha512_schedule
    mov ecx, 16
.load:
    mov eax, [esi + 4]
    bswap eax
    stosd
    lodsd
    bswap eax
    stosd
    add esi, 4
    loop .load

    mov ebp, 16
.expand:
    SHA512_SIGMA sha512_schedule + ebp * 8 - 16, 19, 61, 6, 1
    mov edi, eax
    mov [sha512_tmp], edx
    SHA512_SIGMA sha512_schedule + ebp * 8 - 120, 1, 8, 7, 1
    add eax, edi
    adc edx, [sha512_tmp]
    add eax, [sha512_schedule + ebp * 8 - 56]
    adc edx, [sha512_schedule + ebp * 8 - 52]
    add eax, [sha512_schedule + ebp * 8 - 128]
    adc edx, [sha512_schedule + ebp * 8 - 124]
    mov [sha512_schedule + ebp * 8], eax
    mov [sha512_schedule + ebp * 8 + 4], edx
    inc ebp
    cmp ebp, 80
    jb .expand

    mov esi, sha512_state
    mov edi, sha512_work
    mov ecx, 16
    rep movsd
    xor ebp, ebp
.round:
    ; T1 = h + Sum1(e) + Ch(e,f,g) + K[i] + W[i].
    SHA512_SIGMA sha512_work + 32, 14, 18, 41, 0
    mov ebx, [sha512_work + 40]
    xor ebx, [sha512_work + 48]
    and ebx, [sha512_work + 32]
    xor ebx, [sha512_work + 48]
    mov ecx, [sha512_work + 44]
    xor ecx, [sha512_work + 52]
    and ecx, [sha512_work + 36]
    xor ecx, [sha512_work + 52]
    add eax, ebx
    adc edx, ecx
    add eax, [sha512_work + 56]
    adc edx, [sha512_work + 60]
    add eax, [sha512_constants + ebp * 8]
    adc edx, [sha512_constants + ebp * 8 + 4]
    add eax, [sha512_schedule + ebp * 8]
    adc edx, [sha512_schedule + ebp * 8 + 4]
    push edx
    push eax

    ; T2 = Sum0(a) + Maj(a,b,c).
    SHA512_SIGMA sha512_work, 28, 34, 39, 0
    mov ebx, [sha512_work]
    mov ecx, [sha512_work + 8]
    mov esi, ebx
    xor ebx, ecx
    and ebx, [sha512_work + 16]
    and esi, ecx
    or ebx, esi
    mov ecx, [sha512_work + 4]
    mov edi, ecx
    mov esi, [sha512_work + 12]
    xor ecx, esi
    and ecx, [sha512_work + 20]
    and edi, esi
    or ecx, edi
    add eax, ebx
    adc edx, ecx
    add eax, [esp]
    adc edx, [esp + 4]

    SHA512_COPY 7, 6
    SHA512_COPY 6, 5
    SHA512_COPY 5, 4
    pop ecx
    pop ebx
    add ecx, [sha512_work + 24]
    adc ebx, [sha512_work + 28]
    mov [sha512_work + 32], ecx
    mov [sha512_work + 36], ebx
    SHA512_COPY 3, 2
    SHA512_COPY 2, 1
    SHA512_COPY 1, 0
    mov [sha512_work], eax
    mov [sha512_work + 4], edx
    inc ebp
    cmp ebp, 80
    jb .round

    xor ebp, ebp
.store:
    mov eax, [sha512_work + ebp * 8]
    mov edx, [sha512_work + ebp * 8 + 4]
    add [sha512_state + ebp * 8], eax
    adc [sha512_state + ebp * 8 + 4], edx
    inc ebp
    cmp ebp, 8
    jb .store
    popad
    ret

; FIPS 180-4: fractional square roots (IV) and cube roots of primes (K).
sha512_initial:
    dq 0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1
    dq 0x510e527fade682d1, 0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179
sha512_constants:
    dq 0x428a2f98d728ae22, 0x7137449123ef65cd, 0xb5c0fbcfec4d3b2f, 0xe9b5dba58189dbbc
    dq 0x3956c25bf348b538, 0x59f111f1b605d019, 0x923f82a4af194f9b, 0xab1c5ed5da6d8118
    dq 0xd807aa98a3030242, 0x12835b0145706fbe, 0x243185be4ee4b28c, 0x550c7dc3d5ffb4e2
    dq 0x72be5d74f27b896f, 0x80deb1fe3b1696b1, 0x9bdc06a725c71235, 0xc19bf174cf692694
    dq 0xe49b69c19ef14ad2, 0xefbe4786384f25e3, 0x0fc19dc68b8cd5b5, 0x240ca1cc77ac9c65
    dq 0x2de92c6f592b0275, 0x4a7484aa6ea6e483, 0x5cb0a9dcbd41fbd4, 0x76f988da831153b5
    dq 0x983e5152ee66dfab, 0xa831c66d2db43210, 0xb00327c898fb213f, 0xbf597fc7beef0ee4
    dq 0xc6e00bf33da88fc2, 0xd5a79147930aa725, 0x06ca6351e003826f, 0x142929670a0e6e70
    dq 0x27b70a8546d22ffc, 0x2e1b21385c26c926, 0x4d2c6dfc5ac42aed, 0x53380d139d95b3df
    dq 0x650a73548baf63de, 0x766a0abb3c77b2a8, 0x81c2c92e47edaee6, 0x92722c851482353b
    dq 0xa2bfe8a14cf10364, 0xa81a664bbc423001, 0xc24b8b70d0f89791, 0xc76c51a30654be30
    dq 0xd192e819d6ef5218, 0xd69906245565a910, 0xf40e35855771202a, 0x106aa07032bbd1b8
    dq 0x19a4c116b8d2d0c8, 0x1e376c085141ab53, 0x2748774cdf8eeb99, 0x34b0bcb5e19b48a8
    dq 0x391c0cb3c5c95a63, 0x4ed8aa4ae3418acb, 0x5b9cca4f7763e373, 0x682e6ff3d6b2b8a3
    dq 0x748f82ee5defb2fc, 0x78a5636f43172f60, 0x84c87814a1f0ab72, 0x8cc702081a6439ec
    dq 0x90befffa23631e28, 0xa4506cebde82bde9, 0xbef9a3f7b2c67915, 0xc67178f2e372532b
    dq 0xca273eceea26619c, 0xd186b8c721c0c207, 0xeada7dd6cde0eb1e, 0xf57d4f7fee6ed178
    dq 0x06f067aa72176fba, 0x0a637dc5a2c898a6, 0x113f9804bef90dae, 0x1b710b35131c471b
    dq 0x28db77f523047d84, 0x32caab7b40c72493, 0x3c9ebe0a15c9bebc, 0x431d67c49c100d4c
    dq 0x4cc5d4becb3e42b6, 0x597f299cfc657e2a, 0x5fcb6fab3ad6faec, 0x6c44198c4a475817
sha512_state times 8 dq 0
sha512_work times 8 dq 0
sha512_schedule times 80 dq 0
sha512_block times 128 db 0
sha512_used dd 0
sha512_total dd 0
sha512_tmp dd 0

%unmacro SHA512_ROT 2
%unmacro SHA512_SIGMA 5
%unmacro SHA512_COPY 2
