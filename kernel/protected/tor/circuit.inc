; Single client-originated, three-hop circuit with a locally configured route.
TOR_PATH_HOPS equ 3
TOR_ROUTE_SIZE equ 6 + 20 + 32 + 32
TOR_ROUTE_ED equ 6 + 20 + 32
TOR_PATH_SIZE equ 8 + TOR_PATH_HOPS * TOR_ROUTE_SIZE
TOR_RELAY_HEADER equ 11
TOR_RELAY_DATA_MAX equ TOR_FIXED_BODY_LEN - TOR_RELAY_HEADER
TOR_CMD_RELAY equ 3
TOR_CMD_RELAY_EARLY equ 9
TOR_CMD_DESTROY equ 4
TOR_RELAY_EXTEND2 equ 14
TOR_RELAY_EXTENDED2 equ 15
TOR_HOP_DF equ 0
TOR_HOP_DB equ SHA1_CONTEXT_SIZE
TOR_HOP_KF equ SHA1_CONTEXT_SIZE * 2
TOR_HOP_KB equ TOR_HOP_KF + AES128_CTR_SIZE
TOR_HOP_SIZE equ TOR_HOP_KB + AES128_CTR_SIZE

tor_forget_circuit:
    pushad
    mov dword [tor_circuit_id], 0
    mov dword [tor_hop_count], 0
    call tor_forget_stream
    mov dword [tor_stream_number], 0
    mov dword [tor_path_data_received], 0
    mov dword [tor_path_data_sent], 0
    xor eax, eax
    cld
    mov edi, tor_hop_states
    mov ecx, (tor_hop_states_end - tor_hop_states) / 4
    rep stosd
    call tor_ntor_cancel
    popad
    ret

tor_start_configured_cmd:
    cmp byte [tls_relay_mode], 1
    je tor_print_busy
    call aes128_enable
    jc .hardware
    mov esi, tor_path_file
    mov edi, tor_path
    mov ecx, TOR_PATH_SIZE
    call pm_fat12_read_file
    jc .configuration
    cmp word [fat12_file_size_low], TOR_PATH_SIZE
    jne .configuration
    cmp eax, TOR_PATH_SIZE
    jne .configuration
    cmp dword [tor_path], 'GTP1'
    jne .configuration
    cmp dword [tor_path + 4], TOR_PATH_HOPS
    jne .configuration
    call tor_validate_route
    jc .configuration
    mov esi, tor_path + 8 + TOR_ROUTE_ED
    mov edi, tor_expected_identity
    mov ecx, 8
    cld
    rep movsd
    mov byte [tor_identity_ready], 1
    mov eax, [tor_path + 8]
    mov [rtl8139_tcp_dst_ip], eax
    mov ax, [tor_path + 12]
    xchg al, ah
    mov [rtl8139_tcp_dst_port], ax
    call rtl8139_tcpconnect_start
    cmp byte [rtl8139_tcp_state], TCP_STATE_ESTABLISHED
    jne .done
    call tor_open_channel
    jc .done

    call tor_create_first_hop
    jc .circuit_failed
    mov ebp, tor_path + 8 + TOR_ROUTE_SIZE
.extend:
    mov esi, ebp
    call tor_extend_hop
    jc .circuit_failed
    add ebp, TOR_ROUTE_SIZE
    cmp dword [tor_hop_count], TOR_PATH_HOPS
    jb .extend
    mov esi, tor_circuit_ready_msg
    call pm_print_string
.done:
    ret
.circuit_failed:
    call tor_close_channel
    mov esi, tor_circuit_failure_msg
    jmp pm_print_string
.configuration:
    mov esi, tor_path_failure_msg
    jmp pm_print_string
.hardware:
    mov esi, tor_hardware_failure_msg
    jmp pm_print_string

tor_validate_route:
    cld
    mov esi, tor_path + 8
    mov ecx, TOR_PATH_HOPS
.row:
    cmp dword [esi], 0
    je .invalid
    mov al, [esi]
    test al, al
    jz .invalid
    cmp al, 224
    jae .invalid
    cmp word [esi + 4], 0
    je .invalid
    lea edi, [esi + TOR_ROUTE_SIZE]
.duplicates:
    cmp edi, tor_path + TOR_PATH_SIZE
    jae .next
    mov eax, [esi]
    cmp eax, [edi]
    je .invalid
    push esi
    push edi
    push ecx
    add esi, 6
    add edi, 6
    mov ecx, 5
    repe cmpsd
    pop ecx
    pop edi
    pop esi
    je .invalid
    push esi
    push edi
    push ecx
    add esi, TOR_ROUTE_ED
    add edi, TOR_ROUTE_ED
    mov ecx, 8
    repe cmpsd
    pop ecx
    pop edi
    pop esi
    je .invalid
    add edi, TOR_ROUTE_SIZE
    jmp .duplicates
.next:
    add esi, TOR_ROUTE_SIZE
    loop .row
    clc
    ret
.invalid:
    stc
    ret

tor_create_first_hop:
    mov edi, tor_circuit_id
    mov ecx, 4
    call rng_secure_fill
    jc .fail
    or dword [tor_circuit_id], 80000000h
    mov esi, tor_path + 8 + 6
    mov edi, tor_ntor_request
    call tor_ntor_begin
    jc .fail
    mov eax, [tor_circuit_id]
    mov esi, tor_ntor_request
    mov edi, tor_tx_cell
    call tor_build_ntor_create2
    jc .fail
    mov esi, tor_tx_cell
    mov ecx, TOR_FIXED_CELL_LEN
    call tor_send_cell
    jc .fail
    call tor_receive_circuit_cell
    jc .fail
    lea esi, [edi - 5]
    mov ecx, TOR_FIXED_CELL_LEN
    mov edi, tor_hop_keys
    call tor_finish_ntor_created2
    jc .fail
    call tor_add_hop_keys
    clc
    ret
.fail:
    stc
    ret

; ESI = route entry being added. Encrypt EXTEND2 to the last active hop.
tor_extend_hop:
    pushad
    mov ebp, esi
    lea esi, [ebp + 6]
    mov edi, tor_ntor_request
    call tor_ntor_begin
    jc .fail
    mov edi, tor_extend_payload
    cld
    mov al, 3                       ; IPv4 address, legacy ID, Ed25519 ID
    stosb
    mov ax, 0600h
    stosw
    mov esi, ebp
    mov ecx, 6
    rep movsb
    mov ax, 1402h
    stosw
    mov ecx, 20
    rep movsb
    mov ax, 2003h
    stosw
    lea esi, [ebp + TOR_ROUTE_ED]
    mov ecx, 32
    rep movsb
    mov ax, 0200h
    stosw
    mov ax, NTOR_REQUEST_LEN << 8
    stosw
    mov esi, tor_ntor_request
    mov ecx, NTOR_REQUEST_LEN
    rep movsb
    mov ecx, edi
    sub ecx, tor_extend_payload
    mov esi, tor_extend_payload
    mov al, TOR_RELAY_EXTEND2
    xor ebx, ebx
    mov edx, [tor_hop_count]
    dec edx
    call tor_send_relay
    jc .fail
    call tor_receive_relay
    jc .fail
    cmp eax, TOR_RELAY_EXTENDED2
    jne .fail
    test ebx, ebx
    jnz .fail
    inc edx
    cmp edx, [tor_hop_count]
    jne .fail
    cmp ecx, NTOR_REPLY_LEN + 2
    jne .fail
    cmp word [edi], NTOR_REPLY_LEN << 8
    jne .fail
    lea esi, [edi + 2]
    mov ecx, NTOR_REPLY_LEN
    mov edi, tor_hop_keys
    call tor_ntor_finish
    jc .fail
    call tor_add_hop_keys
    popad
    clc
    ret
.fail:
    popad
    stc
    ret

tor_add_hop_keys:
    pushad
    imul ebp, [tor_hop_count], TOR_HOP_SIZE
    add ebp, tor_hop_states
    lea edx, [ebp + TOR_HOP_DF]
    call sha1_init
    mov esi, tor_hop_keys
    mov ecx, 20
    call sha1_update
    lea edx, [ebp + TOR_HOP_DB]
    call sha1_init
    mov esi, tor_hop_keys + 20
    call sha1_update
    mov esi, tor_hop_keys + 40
    lea edi, [ebp + TOR_HOP_KF]
    call aes128_ctr_init
    mov esi, tor_hop_keys + 56
    lea edi, [ebp + TOR_HOP_KB]
    call aes128_ctr_init
    xor eax, eax
    mov edi, tor_hop_keys
    mov ecx, NTOR_KEY_MATERIAL_LEN / 4
    cld
    rep stosd
    inc dword [tor_hop_count]
    popad
    ret

; Like tor_receive_cell, but only the current circuit and link padding
; are accepted. A peer DESTROY fails the circuit operation.
tor_receive_circuit_cell:
    push dword 32
.next:
    call tor_receive_cell
    jc .fail
    cmp eax, TOR_FIXED_CELL_LEN
    jne .other
    cmp edx, [tor_circuit_id]
    jne .other
    cmp bl, TOR_CMD_DESTROY
    je .fail
    add esp, 4
    clc
    ret
.other:
    test edx, edx
    jnz .fail
    cmp bl, 0
    je .skip
    cmp bl, TOR_CMD_VPADDING
    jne .fail
.skip:
    dec dword [esp]
    jnz .next
.fail:
    add esp, 4
    stc
    ret

; AL = relay command, BX = stream ID, ESI/ECX = data, EDX = target hop.
tor_send_relay:
    pushad
    cmp ecx, TOR_RELAY_DATA_MAX
    ja .fail
    cmp edx, [tor_hop_count]
    jae .fail
    mov edi, tor_tx_cell + 5
    push eax
    push ecx
    mov ecx, 512
    call rng_secure_fill
    pop ecx
    pop eax
    jc .fail
    mov byte [tor_tx_cell + 4], TOR_CMD_RELAY
    cmp al, TOR_RELAY_EXTEND2
    jne .header
    mov byte [tor_tx_cell + 4], TOR_CMD_RELAY_EARLY
.header:
    cld
    stosb
    xor eax, eax
    stosw                           ; Recognized
    mov eax, ebx
    xchg al, ah
    stosw                           ; StreamID
    xor eax, eax
    stosd                           ; Digest
    mov eax, ecx
    xchg al, ah
    stosw
    rep movsb
    mov ecx, tor_tx_cell + TOR_FIXED_CELL_LEN
    sub ecx, edi
    cmp ecx, 4
    jbe .padding
    mov ecx, 4
.padding:
    xor eax, eax
    rep stosb
    mov eax, [tor_circuit_id]
    bswap eax
    mov [tor_tx_cell], eax

    imul ebp, edx, TOR_HOP_SIZE
    add ebp, tor_hop_states
    mov edx, ebp                    ; TOR_HOP_DF = 0
    mov esi, tor_tx_cell + 5
    mov ecx, TOR_FIXED_BODY_LEN
    call sha1_update
    call tor_digest_snapshot
    mov eax, [tor_relay_digest]
    mov [tor_tx_cell + 10], eax
.layer:
    lea edi, [ebp + TOR_HOP_KF]
    call aes128_ctr_xor
    sub ebp, TOR_HOP_SIZE
    cmp ebp, tor_hop_states
    jae .layer
    mov esi, tor_tx_cell
    mov ecx, TOR_FIXED_CELL_LEN
    call tor_send_cell
    popad
    ret
.fail:
    popad
    stc
    ret

; Return EAX=command, EBX=stream ID, ECX/EDI=length and data, EDX=sender hop.
tor_receive_relay:
    call tor_receive_circuit_cell
    jc .fail
    cmp bl, TOR_CMD_RELAY
    jne .fail
    mov esi, edi
    mov ebp, tor_hop_states
    xor ebx, ebx
.layer:
    cmp ebx, [tor_hop_count]
    jae .fail
    lea edi, [ebp + TOR_HOP_KB]
    mov ecx, TOR_FIXED_BODY_LEN
    call aes128_ctr_xor
    cmp word [esi + 1], 0
    jne .next
    lea edx, [ebp + TOR_HOP_DB]
    call tor_match_relay_digest
    je .recognized
.next:
    add ebp, TOR_HOP_SIZE
    inc ebx
    jmp .layer
.recognized:
    movzx ecx, word [esi + 9]
    xchg cl, ch
    cmp ecx, TOR_RELAY_DATA_MAX
    ja .fail
    mov edx, ebx
    movzx eax, byte [esi]
    movzx ebx, word [esi + 3]
    xchg bl, bh
    lea edi, [esi + 11]
    clc
    ret
.fail:
    stc
    ret

; Clone a live SHA-1 context. EDX points to the original.
tor_digest_snapshot:
    pushad
    cld
    mov esi, edx
    mov edi, tor_relay_digest_snapshot
    mov ecx, SHA1_CONTEXT_SIZE / 4
    rep movsd
    mov edi, tor_relay_digest
    mov edx, tor_relay_digest_snapshot
    call sha1_final
    popad
    ret

; Verify the digest on a trial state, committing only recognized cells.
; ESI = body, EDX = live digest. ZF on success.
tor_match_relay_digest:
    pushad
    mov ebp, edx
    mov ebx, [esi + 5]
    mov dword [esi + 5], 0
    push esi
    mov esi, edx
    mov edi, tor_relay_candidate
    mov ecx, SHA1_CONTEXT_SIZE / 4
    cld
    rep movsd
    pop esi
    mov edx, tor_relay_candidate
    mov ecx, TOR_FIXED_BODY_LEN
    call sha1_update
    call tor_digest_snapshot
    mov [esi + 5], ebx
    cmp ebx, [tor_relay_digest]
    jne .done
    mov esi, tor_relay_candidate
    mov edi, ebp
    mov ecx, SHA1_CONTEXT_SIZE / 4
    rep movsd
.done:
    popad
    ret

tor_circuit_id dd 0
tor_hop_count dd 0
tor_hop_states times TOR_PATH_HOPS * TOR_HOP_SIZE db 0
tor_hop_states_end:
tor_path times TOR_PATH_SIZE + 1 db 0
tor_hop_keys times NTOR_KEY_MATERIAL_LEN db 0
tor_ntor_request times NTOR_REQUEST_LEN db 0
tor_extend_payload times 69 + NTOR_REQUEST_LEN db 0
tor_relay_digest times 20 db 0
tor_relay_candidate times SHA1_CONTEXT_SIZE db 0
tor_relay_digest_snapshot times SHA1_CONTEXT_SIZE db 0
tor_path_file db 'TORPATH.BIN',0
tor_path_failure_msg db 'Tor route missing or invalid (TORPATH.BIN)',13,0
tor_hardware_failure_msg db 'Tor circuits require AES-NI',13,0
tor_circuit_failure_msg db 'Tor circuit setup failed',13,0
tor_circuit_ready_msg db 'Tor circuit established, hops=3',13,0
