; Ed25519 verification (RFC 8032) using the kernel's field arithmetic.
; Public inputs only. Scalar multiplication is variable-time.
; Points are extended Edwards coordinates (X,Y,Z,T), 32 bytes each.

%macro ED_FIELD 4
    lea esi, [%2]
    lea edi, [%3]
    lea edx, [%4]
    call %1
%endmacro

; ESI = signer (32 bytes), EDI = signature (64 bytes),
; EDX = message, ECX = length. CF indicates invalid input or signature.
ed25519_verify:
    pushad
    cld
    push ecx
    push edx
    push esi
    push edi
    lea esi, [edi + 32]
    mov edi, ed25519_order
    call ed25519_compare_256
    jae .fail

    mov esi, [esp + 4]
    mov edi, ed25519_signer
    call ed25519_unpack
    jc .fail
    mov esi, [esp]
    mov edi, ed25519_r
    call ed25519_unpack
    jc .fail

    ; Hash R || A || M and reduce the resulting little-endian scalar.
    call sha512_init
    mov esi, [esp]
    mov ecx, 32
    call sha512_update
    mov esi, [esp + 4]
    call sha512_update
    mov esi, [esp + 8]
    mov ecx, [esp + 12]
    call sha512_update
    mov edi, ed25519_hash
    call sha512_final
    call ed25519_reduce_hash

    mov esi, ed25519_base
    mov edx, [esp]
    add edx, 32
    mov edi, ed25519_left
    call ed25519_mul_point
    mov esi, ed25519_signer
    mov edx, ed25519_scalar
    mov edi, ed25519_right
    call ed25519_mul_point
    mov esi, ed25519_r
    mov edi, ed25519_right
    mov edx, edi
    call ed25519_add_point

    ; Compare the cofactored verification equation.
    mov edi, ed25519_left
    call ed25519_mul_cofactor
    mov edi, ed25519_right
    call ed25519_mul_cofactor
    mov esi, ed25519_left
    mov edi, ed25519_right
    call ed25519_equal
    jne .fail
    add esp, 16
    popad
    clc
    ret
.fail:
    add esp, 16
    popad
    stc
    ret

; ESI/EDI point to little-endian 256-bit integers. Set unsigned flags.
ed25519_compare_256:
    push ecx
    push eax
    mov ecx, 8
.next:
    mov eax, [esi + ecx * 4 - 4]
    cmp eax, [edi + ecx * 4 - 4]
    jne .done
    loop .next
.done:
    pop eax
    pop ecx
    ret

; EDI -= ESI. Caller ensures a non-negative result.
ed25519_sub_256:
    pushad
    xor ebx, ebx
    mov ecx, 8
.next:
    mov eax, [esi + ebx * 4]
    sbb [edi + ebx * 4], eax
    inc ebx
    loop .next
    popad
    ret

; Start with two canonical operands. After addition we need at most one
; subtraction to restore the canonical form used by field subtraction.
ed25519_fe_add:
    pushad
    push edx
    call curve25519_fe_add
    pop esi
    mov edi, ed25519_prime
    call ed25519_compare_256
    jb .done
    xchg esi, edi
    call ed25519_sub_256
.done:
    popad
    ret

ed25519_reduce_hash:
    mov edi, ed25519_scalar
    xor eax, eax
    mov ecx, 8
    rep stosd
    mov ecx, 511
.next:
    bt dword [ed25519_hash], ecx
    rcl dword [ed25519_scalar], 1
    rcl dword [ed25519_scalar + 4], 1
    rcl dword [ed25519_scalar + 8], 1
    rcl dword [ed25519_scalar + 12], 1
    rcl dword [ed25519_scalar + 16], 1
    rcl dword [ed25519_scalar + 20], 1
    rcl dword [ed25519_scalar + 24], 1
    rcl dword [ed25519_scalar + 28], 1
    mov esi, ed25519_scalar
    mov edi, ed25519_order
    call ed25519_compare_256
    jb .reduced
    xchg esi, edi
    call ed25519_sub_256
.reduced:
    dec ecx
    jns .next
    ret

; ESI = 32-byte encoding, EDI = extended point. Enforce canonical y
; and reject low-order points and the negative encoding of x=0.
ed25519_unpack:
    pushad
    mov ebp, edi
    movzx eax, byte [esi + 31]
    shr eax, 7
    mov [ed25519_sign], al
    add edi, 32
    mov ecx, 8
    rep movsd
    and byte [ebp + 63], 7Fh
    lea esi, [ebp + 32]
    mov edi, ed25519_prime
    call ed25519_compare_256
    jae .fail

    ; x^2 = (y^2 - 1) / (d y^2 + 1).
    mov edx, ed25519_denominator
    call curve25519_fe_square
    ED_FIELD curve25519_fe_sub, ed25519_denominator, ed25519_one, ed25519_x_squared
    ED_FIELD curve25519_fe_mul, ed25519_denominator, ed25519_d, ed25519_denominator
    ED_FIELD ed25519_fe_add, ed25519_denominator, ed25519_one, ed25519_denominator
    mov esi, ed25519_denominator
    mov edi, esi
    call curve25519_fe_invert
    ED_FIELD curve25519_fe_mul, ed25519_x_squared, ed25519_denominator, ed25519_x_squared

    ; Check the two candidates from x = (x^2)^((p+3)/8).
    mov esi, ed25519_x_squared
    mov edi, ebp
    call curve25519_fe_copy
    mov edi, ebp
    mov ecx, 250
.sqrt:
    mov esi, ebp
    mov edx, ebp
    call curve25519_fe_square
    ED_FIELD curve25519_fe_mul, ebp, ed25519_x_squared, ebp
    loop .sqrt
    mov esi, ebp
    mov edx, ebp
    call curve25519_fe_square
    call .is_square_root
    je .root
    ED_FIELD curve25519_fe_mul, ebp, ed25519_sqrt_minus_one, ebp
    call .is_square_root
    jne .fail
.root:
    mov al, [ebp]
    and al, 1
    cmp al, [ed25519_sign]
    je .coordinate
    mov esi, ebp
    mov edi, ed25519_zero
    call ed25519_compare_256
    je .fail
    ED_FIELD curve25519_fe_sub, ed25519_zero, ebp, ebp
.coordinate:
    lea edi, [ebp + 64]
    call curve25519_fe_one
    ED_FIELD curve25519_fe_mul, ebp, ebp + 32, ebp + 96

    mov esi, ebp
    mov edi, ed25519_order_check
    mov ecx, 32
    rep movsd
    mov edi, ed25519_order_check
    call ed25519_mul_cofactor
    mov esi, edi
    mov edi, ed25519_identity
    call ed25519_equal
    je .fail
    popad
    clc
    ret
.fail:
    popad
    stc
    ret
.is_square_root:
    mov esi, ebp
    mov edx, ed25519_denominator
    call curve25519_fe_square
    mov esi, ed25519_denominator
    mov edi, ed25519_x_squared
    jmp ed25519_compare_256

; ESI = P, EDI = Q, EDX = output (may alias either).
ed25519_add_point:
    pushad
    mov ebp, esi
    mov ebx, edi
    push edx
    ED_FIELD curve25519_fe_sub, ebp + 32, ebp, ed25519_a
    ED_FIELD curve25519_fe_sub, ebx + 32, ebx, ed25519_scratch
    ED_FIELD curve25519_fe_mul, ed25519_a, ed25519_scratch, ed25519_a
    ED_FIELD ed25519_fe_add, ebp + 32, ebp, ed25519_b
    ED_FIELD ed25519_fe_add, ebx + 32, ebx, ed25519_scratch
    ED_FIELD curve25519_fe_mul, ed25519_b, ed25519_scratch, ed25519_b
    ED_FIELD curve25519_fe_mul, ebp + 96, ebx + 96, ed25519_c
    ED_FIELD curve25519_fe_mul, ed25519_c, ed25519_d_twice, ed25519_c
    ED_FIELD curve25519_fe_mul, ebp + 64, ebx + 64, ed25519_z
    ED_FIELD ed25519_fe_add, ed25519_z, ed25519_z, ed25519_z
    ED_FIELD curve25519_fe_sub, ed25519_b, ed25519_a, ed25519_e
    ED_FIELD curve25519_fe_sub, ed25519_z, ed25519_c, ed25519_f
    ED_FIELD ed25519_fe_add, ed25519_z, ed25519_c, ed25519_g
    ED_FIELD ed25519_fe_add, ed25519_b, ed25519_a, ed25519_h
    pop ebp
    ED_FIELD curve25519_fe_mul, ed25519_e, ed25519_f, ebp
    ED_FIELD curve25519_fe_mul, ed25519_g, ed25519_h, ebp + 32
    ED_FIELD curve25519_fe_mul, ed25519_f, ed25519_g, ebp + 64
    ED_FIELD curve25519_fe_mul, ed25519_e, ed25519_h, ebp + 96
    popad
    ret

; ESI = point, EDX = scalar, EDI = output distinct from the input point.
ed25519_mul_point:
    pushad
    mov ebp, esi
    mov ebx, edx
    push edi
    mov esi, ed25519_identity
    mov ecx, 32
    rep movsd
    pop edi
    mov ecx, 255
.bit:
    mov esi, edi
    mov edx, edi
    call ed25519_add_point
    bt [ebx], ecx
    jnc .next
    mov esi, ebp
    call ed25519_add_point
.next:
    dec ecx
    jns .bit
    popad
    ret

ed25519_mul_cofactor:
    pushad
    mov esi, edi
    mov edx, edi
    mov ecx, 3
.double:
    call ed25519_add_point
    loop .double
    popad
    ret

; ZF on equivalent projective coordinates.
ed25519_equal:
    pushad
    mov ebp, esi
    mov ebx, edi
    ED_FIELD curve25519_fe_mul, ebp, ebx + 64, ed25519_a
    ED_FIELD curve25519_fe_mul, ebx, ebp + 64, ed25519_b
    mov esi, ed25519_a
    mov edi, ed25519_b
    call ed25519_compare_256
    jne .done
    ED_FIELD curve25519_fe_mul, ebp + 32, ebx + 64, ed25519_a
    ED_FIELD curve25519_fe_mul, ebx + 32, ebp + 64, ed25519_b
    mov esi, ed25519_a
    mov edi, ed25519_b
    call ed25519_compare_256
.done:
    popad
    ret

ed25519_d:
    db 0xa3, 0x78, 0x59, 0x13, 0xca, 0x4d, 0xeb, 0x75, 0xab, 0xd8, 0x41, 0x41, 0x4d, 0x0a, 0x70, 0x00
    db 0x98, 0xe8, 0x79, 0x77, 0x79, 0x40, 0xc7, 0x8c, 0x73, 0xfe, 0x6f, 0x2b, 0xee, 0x6c, 0x03, 0x52
ed25519_d_twice:
    db 0x59, 0xf1, 0xb2, 0x26, 0x94, 0x9b, 0xd6, 0xeb, 0x56, 0xb1, 0x83, 0x82, 0x9a, 0x14, 0xe0, 0x00
    db 0x30, 0xd1, 0xf3, 0xee, 0xf2, 0x80, 0x8e, 0x19, 0xe7, 0xfc, 0xdf, 0x56, 0xdc, 0xd9, 0x06, 0x24
ed25519_sqrt_minus_one:
    db 0xb0, 0xa0, 0x0e, 0x4a, 0x27, 0x1b, 0xee, 0xc4, 0x78, 0xe4, 0x2f, 0xad, 0x06, 0x18, 0x43, 0x2f
    db 0xa7, 0xd7, 0xfb, 0x3d, 0x99, 0x00, 0x4d, 0x2b, 0x0b, 0xdf, 0xc1, 0x4f, 0x80, 0x24, 0x83, 0x2b
ed25519_prime:
    db 0xed, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff
    db 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f
ed25519_order:
    db 0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14
    db 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10
ed25519_base:
    db 0x1a, 0xd5, 0x25, 0x8f, 0x60, 0x2d, 0x56, 0xc9, 0xb2, 0xa7, 0x25, 0x95, 0x60, 0xc7, 0x2c, 0x69
    db 0x5c, 0xdc, 0xd6, 0xfd, 0x31, 0xe2, 0xa4, 0xc0, 0xfe, 0x53, 0x6e, 0xcd, 0xd3, 0x36, 0x69, 0x21
    db 0x58, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66
    db 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66
    db 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    db 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    db 0xa3, 0xdd, 0xb7, 0xa5, 0xb3, 0x8a, 0xde, 0x6d, 0xf5, 0x52, 0x51, 0x77, 0x80, 0x9f, 0xf0, 0x20
    db 0x7d, 0xe3, 0xab, 0x64, 0x8e, 0x4e, 0xea, 0x66, 0x65, 0x76, 0x8b, 0xd7, 0x0f, 0x5f, 0x87, 0x67
ed25519_identity:
ed25519_zero times 32 db 0
ed25519_one dq 1,0,0,0
    dq 1,0,0,0
    times 32 db 0
ed25519_signer times 128 db 0
ed25519_r times 128 db 0
ed25519_left times 128 db 0
ed25519_right times 128 db 0
ed25519_order_check times 128 db 0
ed25519_hash times 64 db 0
ed25519_scalar times 32 db 0
ed25519_sign db 0
ed25519_denominator times 32 db 0
ed25519_x_squared times 32 db 0
ed25519_a times 32 db 0
ed25519_b times 32 db 0
ed25519_c times 32 db 0
ed25519_z times 32 db 0
ed25519_e times 32 db 0
ed25519_f times 32 db 0
ed25519_g times 32 db 0
ed25519_h times 32 db 0
ed25519_scratch times 32 db 0

%unmacro ED_FIELD 4
