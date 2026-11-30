; Tor CREATE2 handshake type 2 (ntor without extensions).
; The caller supplies a validated NODEID and onion key from one relay.
; One handshake may be pending.

NTOR_REQUEST_LEN equ 84
NTOR_REPLY_LEN equ 64
NTOR_KEY_MATERIAL_LEN equ 92
%define NTOR_PROTOID 'ntor-curve25519-sha256-1'

; ESI = NODEID (20 bytes) followed by B (32). EDI = 84-byte request.
; CF indicates unavailable entropy. The ephemeral key is retained for finish.
tor_ntor_begin:
    pushad
    call tor_ntor_cancel
    mov edi, tor_ntor_private
    mov ecx, 32
    call rng_secure_fill
    jc .failed
    mov edi, [esp]
    call tor_ntor_prepare
    popad
    clc
    ret
.failed:
    popad
    stc
    ret

tor_ntor_prepare:
    pushad
    push edi
    cld
    mov edi, tor_ntor_node
    mov ecx, 52
    rep movsb
    mov esi, tor_ntor_private
    mov edi, curve25519_private_key
    call curve25519_fe_copy
    call curve25519_clamp_private
    call x25519_ladder_init
    call x25519_generate_public_skeleton
    mov esi, curve25519_public_key
    mov edi, tor_ntor_client_public
    call curve25519_fe_copy
    mov esi, tor_ntor_node
    pop edi
    mov ecx, NTOR_REQUEST_LEN
    rep movsb
    mov byte [tor_ntor_pending], 1
    popad
    ret

; ESI/ECX = reply payload and exact length. EDI = 92-byte key schedule.
; Output is written only after matching AUTH. Always consume the private key.
tor_ntor_finish:
    pushad
    cmp byte [tor_ntor_pending], 1
    jne .failed
    cmp ecx, NTOR_REPLY_LEN
    jne .failed
    cld
    mov ebp, esi
    mov edi, tor_ntor_server_public
    mov ecx, 8
    rep movsd
    mov esi, tor_ntor_server_public
    mov edi, tor_ntor_secret_input
    call tor_ntor_shared
    jc .failed
    mov esi, tor_ntor_onion_key
    mov edi, tor_ntor_secret_input + 32
    call tor_ntor_shared
    jc .failed

    mov esi, tor_ntor_label_verify
    mov ecx, tor_ntor_label_verify_len
    mov edx, tor_ntor_secret_input
    mov ebx, tor_ntor_secret_len
    mov edi, tor_ntor_auth_input
    call hmac_sha256_hash
    mov esi, tor_ntor_node
    mov edi, tor_ntor_auth_input + 32
    mov ecx, 52
    rep movsb
    mov esi, tor_ntor_server_public
    mov ecx, 8
    rep movsd
    mov esi, tor_ntor_client_public
    mov ecx, 8
    rep movsd

    mov esi, tor_ntor_label_mac
    mov ecx, tor_ntor_label_mac_len
    mov edx, tor_ntor_auth_input
    mov ebx, tor_ntor_auth_len
    mov edi, tor_ntor_expected_auth
    call hmac_sha256_hash
    lea esi, [ebp + 32]
    mov ecx, 32
    xor edx, edx
.compare:
    lodsb
    xor al, [edi]
    or dl, al
    inc edi
    loop .compare
    test dl, dl
    jnz .failed

    mov esi, tor_ntor_label_extract
    mov ecx, tor_ntor_label_extract_len
    mov edx, tor_ntor_secret_input
    mov ebx, tor_ntor_secret_len
    mov edi, tor_ntor_seed
    call hmac_sha256_hash
    mov edi, [esp]
    call tor_ntor_expand
    call tor_ntor_cancel
    popad
    clc
    ret
.failed:
    call tor_ntor_cancel
    popad
    stc
    ret

; ESI = peer key, EDI = output. Restore the stored scalar for each DH.
tor_ntor_shared:
    pushad
    mov edi, x25519_peer_public_key
    call curve25519_fe_copy
    mov esi, tor_ntor_private
    mov edi, curve25519_private_key
    call curve25519_fe_copy
    call curve25519_clamp_private
    call x25519_generate_shared_secret_skeleton
    mov edi, [esp]
    mov esi, x25519_shared_secret
    xor edx, edx
    mov ecx, 32
.check:
    lodsb
    or dl, al
    stosb
    loop .check
    neg dl                        ; CF iff the result is nonzero
    cmc
    popad
    ret

; HKDF-Expand into Df (20), Db (20), Kf (16), Kb (16), and KH (20).
tor_ntor_expand:
    mov ebp, edi
    mov byte [tor_ntor_expand_counter], 1
    mov edx, tor_ntor_expand_info
    mov ebx, tor_ntor_expand_info_len
.next:
    mov esi, tor_ntor_seed
    mov ecx, 32
    mov edi, tor_ntor_expand_block
    call hmac_sha256_hash
    mov esi, tor_ntor_expand_block
    mov edi, ebp
    mov ecx, 8
    cmp byte [tor_ntor_expand_counter], 3
    jne .copy
    mov ecx, 7
.copy:
    rep movsd
    mov ebp, edi
    inc byte [tor_ntor_expand_counter]
    cmp byte [tor_ntor_expand_counter], 3
    ja .done
    mov edx, tor_ntor_expand_block
    mov ebx, tor_ntor_expand_info_len + 32
    jmp .next
.done:
    ret

tor_ntor_cancel:
    pushad
    mov byte [tor_ntor_pending], 0
    xor eax, eax
    cld
    mov edi, curve25519_private_key
    mov ecx, 8
    rep stosd
    mov edi, x25519_shared_secret
    mov ecx, 8
    rep stosd
    mov edi, tor_ntor_private
    mov ecx, (tor_ntor_node - tor_ntor_private) / 4
    rep stosd
    mov edi, tor_ntor_seed
    mov ecx, 16
    rep stosd
    popad
    ret

tor_ntor_test:
    pushad
    mov esi, tor_ntor_test_descriptor
    mov edi, tor_ntor_test_out
    call tor_ntor_begin
    jc .fail
    mov esi, tor_ntor_test_out
    mov edi, tor_ntor_test_descriptor
    mov ecx, 52
    repe cmpsb
    jne .fail
    call tor_ntor_cancel

    call .start
    mov esi, tor_ntor_test_out + 52
    mov edi, tor_ntor_test_public
    mov ecx, 8
    repe cmpsd
    jne .fail
    mov edi, tor_test_cell
    xor eax, eax
    mov ecx, TOR_FIXED_CELL_LEN / 2
    rep stosw
    mov dword [tor_test_cell], 01000080h
    mov byte [tor_test_cell + 4], TOR_CMD_CREATED2
    mov word [tor_test_cell + 5], NTOR_REPLY_LEN << 8
    mov esi, tor_ntor_test_reply
    mov edi, tor_test_cell + 7
    mov ecx, NTOR_REPLY_LEN / 4
    rep movsd
    mov esi, tor_test_cell
    mov ecx, TOR_FIXED_CELL_LEN
    mov edx, 80000001h
    mov edi, tor_ntor_test_keys
    call tor_finish_ntor_created2
    jc .fail
    mov esi, tor_ntor_test_keys
    mov edi, tor_ntor_test_expected
    mov ecx, NTOR_KEY_MATERIAL_LEN / 4
    repe cmpsd
    jne .fail

    mov esi, tor_ntor_test_reply
    mov edi, tor_ntor_test_invalid
    mov ecx, NTOR_REPLY_LEN / 4
    rep movsd
    xor byte [tor_ntor_test_invalid + NTOR_REPLY_LEN - 1], 1
    call .invalid_reply
    jnc .fail
    mov edi, tor_ntor_test_invalid
    xor eax, eax
    mov ecx, 8
    rep stosd                     ; reject a low-order server public value
    call .invalid_reply
    jnc .fail
    mov esi, tor_ntor_test_keys
    mov edi, tor_ntor_test_expected
    mov ecx, NTOR_KEY_MATERIAL_LEN / 4
    repe cmpsd
    jne .fail
    mov esi, tor_ntor_pass_msg
    jmp .print
.fail:
    mov esi, tor_ntor_fail_msg
.print:
    call tor_ntor_cancel
    call pm_print_string
    popad
    ret
.start:
    cld
    mov esi, tor_ntor_test_private
    mov edi, tor_ntor_private
    mov ecx, 8
    rep movsd
    mov esi, tor_ntor_test_descriptor
    mov edi, tor_ntor_test_out
    call tor_ntor_prepare
    ret
.invalid_reply:
    call .start
    mov esi, tor_ntor_test_invalid
    mov ecx, NTOR_REPLY_LEN
    mov edi, tor_ntor_test_keys
    jmp tor_ntor_finish

tor_ntor_pending db 0
tor_ntor_private times 32 db 0
tor_ntor_secret_input times 64 db 0
tor_ntor_node times 20 db 0
tor_ntor_onion_key times 32 db 0
tor_ntor_client_public times 32 db 0
tor_ntor_server_public times 32 db 0
    db NTOR_PROTOID
tor_ntor_secret_len equ $ - tor_ntor_secret_input
tor_ntor_auth_input times 148 db 0
    db NTOR_PROTOID, 'Server'
tor_ntor_auth_len equ $ - tor_ntor_auth_input
tor_ntor_expected_auth times 32 db 0
tor_ntor_seed times 32 db 0
tor_ntor_expand_block times 32 db 0
tor_ntor_expand_info db NTOR_PROTOID, ':key_expand'
tor_ntor_expand_counter db 0
tor_ntor_expand_info_len equ $ - tor_ntor_expand_info
tor_ntor_label_mac db NTOR_PROTOID, ':mac'
tor_ntor_label_mac_len equ $ - tor_ntor_label_mac
tor_ntor_label_verify db NTOR_PROTOID, ':verify'
tor_ntor_label_verify_len equ $ - tor_ntor_label_verify
tor_ntor_label_extract db NTOR_PROTOID, ':key_extract'
tor_ntor_label_extract_len equ $ - tor_ntor_label_extract

; Independently generated with OpenSSL X25519 and HKDF (via Node.js).
; x = 00..1f, b = 20..3f, y = 40..5f, NODEID = 60..73.
tor_ntor_test_private:
    db 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f
    db 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f
tor_ntor_test_descriptor:
    db 0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f
    db 0x70, 0x71, 0x72, 0x73, 0x35, 0x80, 0x72, 0xd6, 0x36, 0x58, 0x80, 0xd1, 0xae, 0xea, 0x32, 0x9a
    db 0xdf, 0x91, 0x21, 0x38, 0x38, 0x51, 0xed, 0x21, 0xa2, 0x8e, 0x3b, 0x75, 0xe9, 0x65, 0xd0, 0xd2
    db 0xcd, 0x16, 0x62, 0x54
tor_ntor_test_public:
    db 0x8f, 0x40, 0xc5, 0xad, 0xb6, 0x8f, 0x25, 0x62, 0x4a, 0xe5, 0xb2, 0x14, 0xea, 0x76, 0x7a, 0x6e
    db 0xc9, 0x4d, 0x82, 0x9d, 0x3d, 0x7b, 0x5e, 0x1a, 0xd1, 0xba, 0x6f, 0x3e, 0x21, 0x38, 0x28, 0x5f
tor_ntor_test_reply:
    db 0x79, 0xa6, 0x31, 0xee, 0xde, 0x1b, 0xf9, 0xc9, 0x8f, 0x12, 0x03, 0x2c, 0xde, 0xad, 0xd0, 0xe7
    db 0xa0, 0x79, 0x39, 0x8f, 0xc7, 0x86, 0xb8, 0x8c, 0xc8, 0x46, 0xec, 0x89, 0xaf, 0x85, 0xa5, 0x1a
    db 0x4b, 0x6c, 0xc2, 0x34, 0x11, 0xa6, 0x06, 0x3c, 0xf2, 0x33, 0x75, 0x82, 0x73, 0x73, 0xaa, 0xfe
    db 0x75, 0xb0, 0x14, 0x3b, 0x48, 0xbe, 0x77, 0x69, 0xa5, 0xb0, 0x2c, 0x2f, 0x4b, 0x7e, 0x10, 0xe6
tor_ntor_test_expected:
    db 0xf1, 0x4a, 0xd3, 0xfb, 0xf1, 0x40, 0xb0, 0x61, 0x3a, 0x98, 0x7e, 0x37, 0x12, 0xdb, 0x6f, 0x1b
    db 0x12, 0xcf, 0x9f, 0x8f, 0x82, 0x7e, 0x94, 0x6c, 0xcd, 0x4c, 0xb6, 0x4f, 0xf3, 0x9f, 0xb4, 0x13
    db 0xba, 0x74, 0x06, 0xd2, 0x07, 0xfb, 0x79, 0x43, 0xd3, 0xef, 0x0f, 0x39, 0x44, 0xb4, 0x8a, 0xd8
    db 0x8d, 0xce, 0x69, 0x78, 0xaf, 0xe8, 0xc7, 0x20, 0x27, 0xfe, 0x6b, 0x27, 0x65, 0x0b, 0xe7, 0xab
    db 0x0b, 0x10, 0xff, 0x0b, 0x73, 0xa3, 0x5e, 0x4b, 0x14, 0xe5, 0xac, 0x15, 0x1b, 0xd1, 0x5f, 0x39
    db 0x2a, 0x09, 0x29, 0x29, 0x6d, 0x08, 0x27, 0x15, 0x13, 0x1b, 0xb1, 0x61
tor_ntor_test_out times NTOR_REQUEST_LEN db 0
tor_ntor_test_keys times NTOR_KEY_MATERIAL_LEN db 0
tor_ntor_test_invalid times NTOR_REPLY_LEN db 0
tor_ntor_pass_msg db 'Tor ntor PASS',13,0
tor_ntor_fail_msg db 'Tor ntor FAIL',13,0
