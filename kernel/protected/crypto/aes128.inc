; AES-128 CTR with AES-NI. The counter is big endian, initially zero.
; A context retains the unused keystream bytes across Tor relay cells.
AES128_CTR_SIZE equ 176 + 16 + 16 + 4
AES128_COUNTER equ 176
AES128_STREAM equ 192
AES128_USED equ 208

aes128_enable:
    pushad
    mov eax, 1
    cpuid
    bt ecx, 25                      ; AES-NI
    jnc .fail
    mov eax, edx
    and eax, 07000000h              ; FXSR, SSE and SSE2
    cmp eax, 07000000h
    jne .fail
    mov eax, cr0
    and eax, ~0Ch                   ; clear EM and TS
    or eax, 2
    mov cr0, eax
    mov eax, cr4
    or eax, 200h                    ; OSFXSR
    mov cr4, eax
    popad
    clc
    ret
.fail:
    popad
    stc
    ret

%macro AES128_ROUND_KEY 2
    aeskeygenassist xmm1, xmm0, %2
    pshufd xmm1, xmm1, 0FFh
    movdqa xmm2, xmm0
    pslldq xmm2, 4
    pxor xmm0, xmm2
    pslldq xmm2, 4
    pxor xmm0, xmm2
    pslldq xmm2, 4
    pxor xmm0, xmm2
    pxor xmm0, xmm1
    movdqu [edi + %1 * 16], xmm0
%endmacro

; ESI = key, EDI = context. Call aes128_enable first on the bare metal path.
aes128_ctr_init:
    pushad
    sub esp, 48
    movdqu [esp], xmm0
    movdqu [esp + 16], xmm1
    movdqu [esp + 32], xmm2
    movdqu xmm0, [esi]
    movdqu [edi], xmm0
    AES128_ROUND_KEY 1, 01h
    AES128_ROUND_KEY 2, 02h
    AES128_ROUND_KEY 3, 04h
    AES128_ROUND_KEY 4, 08h
    AES128_ROUND_KEY 5, 10h
    AES128_ROUND_KEY 6, 20h
    AES128_ROUND_KEY 7, 40h
    AES128_ROUND_KEY 8, 80h
    AES128_ROUND_KEY 9, 1Bh
    AES128_ROUND_KEY 10, 36h
    pxor xmm0, xmm0
    movdqu [edi + AES128_COUNTER], xmm0
    movdqu [edi + AES128_STREAM], xmm0
    mov dword [edi + AES128_USED], 16
    movdqu xmm2, [esp + 32]
    movdqu xmm1, [esp + 16]
    movdqu xmm0, [esp]
    add esp, 48
    popad
    ret

; EDI = context, ESI/ECX = bytes to transform in place.
aes128_ctr_xor:
    pushad
    sub esp, 32
    movdqu [esp], xmm0
    movdqu [esp + 16], xmm1
    mov ebp, [edi + AES128_USED]
.next:
    test ecx, ecx
    jz .done
    cmp ebp, 16
    jne .stream
    movdqu xmm0, [edi + AES128_COUNTER]
    movdqu xmm1, [edi]
    pxor xmm0, xmm1
    %assign aes_round 1
    %rep 9
        movdqu xmm1, [edi + 16 * aes_round]
        aesenc xmm0, xmm1
        %assign aes_round aes_round + 1
    %endrep
    movdqu xmm1, [edi + 160]
    aesenclast xmm0, xmm1
    movdqu [edi + AES128_STREAM], xmm0
    mov ebx, 15
.increment:
    inc byte [edi + AES128_COUNTER + ebx]
    jnz .reset_used
    dec ebx
    jns .increment
.reset_used:
    xor ebp, ebp
.stream:
    mov al, [edi + AES128_STREAM + ebp]
    xor [esi], al
    inc esi
    inc ebp
    dec ecx
    jmp .next
.done:
    mov [edi + AES128_USED], ebp
    movdqu xmm1, [esp + 16]
    movdqu xmm0, [esp]
    add esp, 32
    popad
    ret

%unmacro AES128_ROUND_KEY 2
