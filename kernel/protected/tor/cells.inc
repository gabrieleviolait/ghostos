; Tor link cell framing for versions 4 and 5.
TOR_FIXED_BODY_LEN equ 509
TOR_FIXED_CELL_LEN equ 4 + 1 + TOR_FIXED_BODY_LEN
TOR_CMD_VERSIONS equ 7
TOR_CMD_CREATE2 equ 10
TOR_CMD_CREATED2 equ 11
TOR_CMD_CERTS equ 129

; EDI = output buffer for the initial (16-bit CircID) VERSIONS cell.
; Return EAX = bytes written.
tor_build_versions:
    push ecx
    push esi
    push edi
    cld
    mov esi, tor_versions_offer
    mov ecx, tor_versions_offer_len
    rep movsb
    mov eax, tor_versions_offer_len
    pop edi
    pop esi
    pop ecx
    ret

; ESI/ECX = buffered TLS application bytes, AL = link version (0, 4, 5).
; On success: EAX = encoded size, EDX = CircID, EBX = command,
; EDI = body pointer, EBP = body length. EAX=0 means incomplete.
; CF is set for malformed initial framing or unsupported link version.
tor_decode_cell:
    cmp al, 0
    je .initial
    cmp al, 4
    je .linked
    cmp al, 5
    jne .invalid
.linked:
    cmp ecx, 5
    jb .incomplete
    mov edx, [esi]
    bswap edx
    lea edi, [esi + 4]
    jmp .command
.initial:
    cmp ecx, 3
    jb .incomplete
    cmp word [esi], 0
    jne .invalid
    cmp byte [esi + 2], TOR_CMD_VERSIONS
    jne .invalid
    xor edx, edx
    lea edi, [esi + 2]
.command:
    movzx ebx, byte [edi]
    inc edi
    mov ebp, TOR_FIXED_BODY_LEN
    cmp bl, TOR_CMD_VERSIONS
    je .variable
    cmp bl, 128
    jb .length_ready
.variable:
    lea eax, [edi + 2]
    sub eax, esi
    cmp eax, ecx
    ja .incomplete
    movzx eax, word [edi]
    xchg al, ah
    mov ebp, eax
    add edi, 2
.length_ready:
    lea eax, [edi + ebp]
    sub eax, esi
    cmp eax, ecx
    ja .incomplete
    clc
    ret
.incomplete:
    xor eax, eax
    ret
.invalid:
    stc
    ret

; ESI/ECX = VERSIONS body. Select the highest version we offered.
tor_select_version:
    push ebx
    push esi
    push ecx
    xor eax, eax
    test cl, 1
    jnz .fail
    shr ecx, 1
    jz .fail
    cld
.version:
    mov bx, [esi]
    add esi, 2
    cmp bx, 0500h
    je .v5
    cmp bx, 0400h
    jne .next
    mov eax, 4
.next:
    loop .version
    test eax, eax
    jz .fail
    jmp .selected
.v5:
    mov eax, 5
.selected:
    pop ecx
    pop esi
    pop ebx
    clc
    ret
.fail:
    pop ecx
    pop esi
    pop ebx
    stc
    ret

; EAX = client-selected CircID, ESI = ntor request, EDI = 514-byte output.
tor_build_ntor_create2:
    test eax, 80000000h
    jz .invalid
    pushad
    cld
    bswap eax
    stosd
    mov al, TOR_CMD_CREATE2
    stosb
    mov ax, 0200h                 ; handshake type 2
    stosw
    mov ax, NTOR_REQUEST_LEN << 8
    stosw
    mov ecx, NTOR_REQUEST_LEN
    rep movsb
    xor eax, eax
    mov ecx, TOR_FIXED_BODY_LEN - 4 - NTOR_REQUEST_LEN
    rep stosb
    popad
    clc
    ret
.invalid:
    stc
    ret

; ESI/ECX = one complete cell, EDX = expected nonzero CircID.
; EDI = caller's 92-byte circuit key buffer.
tor_finish_ntor_created2:
    pushad
    cmp ecx, TOR_FIXED_CELL_LEN
    jne .invalid
    test edx, 80000000h
    jz .invalid
    mov eax, 4
    call tor_decode_cell
    jc .invalid
    cmp eax, TOR_FIXED_CELL_LEN
    jne .invalid
    cmp edx, [esp + 20]
    jne .invalid
    cmp bl, TOR_CMD_CREATED2
    jne .invalid
    cmp word [edi], NTOR_REPLY_LEN << 8
    jne .invalid
    lea esi, [edi + 2]
    mov edi, [esp]
    mov ecx, NTOR_REPLY_LEN
    call tor_ntor_finish
    popad
    ret
.invalid:
    call tor_ntor_cancel
    popad
    stc
    ret

tor_cell_test:
    pushad
    mov edi, tor_test_cell
    call tor_build_versions
    mov esi, edi
    mov ecx, eax
    xor eax, eax
    call tor_decode_cell
    jc .fail
    cmp eax, tor_versions_offer_len
    jne .fail
    mov esi, edi
    mov ecx, ebp
    call tor_select_version
    jc .fail
    cmp eax, 5
    jne .fail
    dec ecx
    call tor_select_version
    jnc .fail

    mov esi, tor_test_variable
    mov ecx, 8
    mov al, 5
    call tor_decode_cell
    jc .fail
    test eax, eax
    jnz .fail
    inc ecx
    mov al, 5
    call tor_decode_cell
    jc .fail
    cmp eax, 9
    jne .fail
    cmp ebx, TOR_CMD_CERTS
    jne .fail
    cmp ebp, 2
    jne .fail

    mov eax, 80000001h
    mov esi, tor_ntor_test_descriptor
    mov edi, tor_test_cell
    call tor_build_ntor_create2
    jc .fail
    mov esi, edi
    mov ecx, TOR_FIXED_CELL_LEN
    mov al, 4
    call tor_decode_cell
    jc .fail
    cmp eax, TOR_FIXED_CELL_LEN
    jne .fail
    cmp edx, 80000001h
    jne .fail
    cmp ebx, TOR_CMD_CREATE2
    jne .fail
    cmp dword [edi], (NTOR_REQUEST_LEN << 24) | 0200h
    jne .fail
    add edi, 4 + NTOR_REQUEST_LEN
    xor eax, eax
    mov ecx, TOR_FIXED_BODY_LEN - 4 - NTOR_REQUEST_LEN
    repe scasb
    jne .fail
    mov esi, tor_cell_pass_msg
    jmp .done
.fail:
    mov esi, tor_cell_fail_msg
.done:
    call pm_print_string
    popad
    ret

tor_versions_offer db 0, 0, TOR_CMD_VERSIONS, 0, 4, 0, 4, 0, 5
tor_versions_offer_len equ $ - tor_versions_offer
tor_test_variable db 0, 0, 0, 0, TOR_CMD_CERTS, 0, 2, 0, 0
tor_test_cell times TOR_FIXED_CELL_LEN db 0
tor_cell_pass_msg db 'Tor cells PASS',13,0
tor_cell_fail_msg db 'Tor cells FAIL',13,0
