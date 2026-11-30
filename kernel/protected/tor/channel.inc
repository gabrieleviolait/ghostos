; Native OR channel. The caller names an IPv4 ORPort and supplies the
; expected Ed25519 identity from an independent trust source.
TOR_CMD_NETINFO equ 8
TOR_CMD_VPADDING equ 128
TOR_CMD_AUTH_CHALLENGE equ 130
TOR_CHANNEL_BUFFER_CAP equ 7 + 65535 + TLS_RECORD_MAX_PLAINTEXT

tor_pin_cmd:
    cmp byte [tls_relay_mode], 1
    je tor_print_busy
    mov byte [tor_identity_ready], 0
    mov esi, pm_cmd_buffer
    call pm_skip_first_word
    call pm_skip_spaces
    mov edi, tor_expected_identity
    call pm_parse_hex32
    jc .usage
    mov byte [tor_identity_ready], 1
    mov esi, tor_pin_set_msg
    jmp pm_print_string
.usage:
    mov esi, tor_pin_usage_msg
    jmp pm_print_string

tor_link_cmd:
    cmp byte [tor_identity_ready], 1
    jne .identity
    cmp byte [tls_relay_mode], 1
    je tor_print_busy
    mov esi, pm_cmd_buffer
    call pm_skip_first_word
    call pm_skip_spaces
    mov edi, tor_input_ip
    call net_parse_ipv4_token
    jc .usage
    cmp byte [esi], ' '
    jne .usage
    call pm_skip_spaces
    call ghosttor_parse_uint16
    jc .usage
    test ax, ax
    jz .usage
    mov [rtl8139_tcp_dst_port], ax
    mov eax, [tor_input_ip]
    mov [rtl8139_tcp_dst_ip], eax
    call rtl8139_tcpconnect_start
    cmp byte [rtl8139_tcp_state], TCP_STATE_ESTABLISHED
    jne .done
    call tor_open_channel
.done:
    ret
.identity:
    mov esi, tor_need_pin_msg
    jmp pm_print_string
.usage:
    mov esi, tor_link_usage_msg
    jmp pm_print_string

tor_print_busy:
    mov esi, tor_busy_msg
    jmp pm_print_string

tor_forget_channel:
    mov byte [tor_link_version], 0
    mov byte [tor_link_active], 0
    mov dword [tor_rx_used], 0
    mov dword [tor_rx_head], 0
    jmp tor_forget_circuit

tor_status_cmd:
    mov esi, tor_channel_closed_msg
    cmp byte [tor_link_active], 1
    jne .show
    call rtl8139_rx_process_packet_quiet
    cmp byte [rtl8139_tcp_state], TCP_STATE_ESTABLISHED
    jne .forget
    mov esi, tor_channel_open_msg
    call pm_print_string
    movzx eax, byte [tor_link_version]
    call pm_print_uint32
    call pm_newline
    mov esi, tor_channel_hops_msg
    call pm_print_string
    mov eax, [tor_hop_count]
    call pm_print_uint32
    jmp pm_newline
.forget:
    call tls_cancel_peer_flight
.show:
    jmp pm_print_string

tor_stop_cmd:
    cmp byte [tls_relay_mode], 1
    jne .closed
    call tor_close_channel
.closed:
    mov esi, tor_channel_closed_msg
    jmp pm_print_string

tor_close_channel:
    cmp byte [tls_peer_phase], TLS_PHASE_TOR
    jne .cancel
    mov esi, tls_close_notify
    mov ecx, 2
    mov al, 15h
    call tls_send_application_record
.cancel:
    call tls_cancel_peer_flight
    jmp rtl8139_tcp_abort

tor_open_channel:
    pushad
    cmp dword [tor_rx_buffer], 0
    jne .tls
    mov ecx, TOR_CHANNEL_BUFFER_CAP
    call kmalloc
    jc .fail
    mov [tor_rx_buffer], eax
.tls:
    mov byte [tls_relay_mode], 1
    call rtl8139_tlshello_cmd
    mov ecx, 4
.flight:
    call tls_receive_server_flight
    cmp byte [tls_peer_phase], TLS_PHASE_TOR
    je .versions
    cmp byte [tls_peer_phase], TLS_PHASE_STOPPED
    je .fail
    loop .flight
    jmp .fail
.versions:
    mov edi, tor_tx_cell
    call tor_build_versions
    mov ecx, eax
    mov esi, edi
    call tor_send_cell
    jc .fail
    call tor_receive_cell
    jc .fail
    mov ecx, ebp
    mov esi, edi
    call tor_select_version
    jc .fail
    mov [tor_link_version], al

    call tor_receive_handshake_cell
    jc .fail
    cmp bl, TOR_CMD_CERTS
    jne .fail
    call rtc_utc_seconds
    jc .fail
    xor edx, edx
    mov ecx, 3600
    div ecx
    mov esi, edi
    mov edi, tor_expected_identity
    mov ecx, ebp
    mov edx, tls_peer_leaf_hash
    call tor_verify_relay_certs
    jc .certificate_failure

    call tor_receive_handshake_cell
    jc .fail
    cmp bl, TOR_CMD_AUTH_CHALLENGE
    jne .fail
    cmp ebp, 34
    jb .fail
    movzx eax, word [edi + 32]
    xchg al, ah
    lea eax, [34 + eax * 2]
    cmp eax, ebp
    ja .fail

    call tor_receive_handshake_cell
    jc .fail
    cmp bl, TOR_CMD_NETINFO
    jne .fail
    call tor_check_netinfo
    jc .fail
    call tor_send_netinfo
    jc .fail
    mov byte [tor_link_active], 1
    call tor_status_cmd
    popad
    clc
    ret
.certificate_failure:
    mov esi, tor_certs_failure_msg
    call pm_print_string
.fail:
    call tor_close_channel
    mov esi, tor_channel_failure_msg
    call pm_print_string
    popad
    stc
    ret

; Return the next negotiation cell, skipping link padding and duplicate
; VERSIONS. All cells in this part of the handshake have CircID zero.
tor_receive_handshake_cell:
    push dword 32
.next:
    call tor_receive_cell
    jc .fail
    test edx, edx
    jnz .fail
    cmp bl, TOR_CMD_VPADDING
    je .skip
    cmp bl, TOR_CMD_VERSIONS
    jne .done
.skip:
    dec dword [esp]
    jnz .next
.fail:
    add esp, 4
    stc
    ret
.done:
    add esp, 4
    clc
    ret

; Same outputs as tor_decode_cell. The payload pointer is valid until
; the next read. Buffering spans any number of TLS record boundaries.
tor_receive_cell:
    mov dword [tor_rx_reads], 128
.decode:
    mov esi, [tor_rx_buffer]
    add esi, [tor_rx_head]
    mov ecx, [tor_rx_used]
    sub ecx, [tor_rx_head]
    mov al, [tor_link_version]
    call tor_decode_cell
    jc .fail
    test eax, eax
    jnz .ready

    ; Compact an incomplete final cell before appending the next record.
    mov edi, [tor_rx_buffer]
    cld
    mov [tor_rx_used], ecx
    rep movsb
    mov dword [tor_rx_head], 0
.read:
    dec dword [tor_rx_reads]
    jz .fail
    call tls_read_application_record
    jc .fail
    cmp dl, 16h
    je .ticket
    cmp dl, 17h
    jne .fail
    test eax, eax
    jz .read
    mov esi, edi
    mov edi, [tor_rx_buffer]
    add edi, [tor_rx_used]
    add [tor_rx_used], eax
    cmp dword [tor_rx_used], TOR_CHANNEL_BUFFER_CAP
    ja .fail
    mov ecx, eax
    rep movsb
    jmp .decode
.ticket:
    mov esi, edi
    mov ecx, eax
    call tls_discard_session_tickets
    jnc .read
.fail:
    stc
    ret
.ready:
    add [tor_rx_head], eax
    clc
    ret

; ESI/ECX = cell bytes to send as TLS application data.
tor_send_cell:
    mov al, 17h
    jmp tls_send_application_record

tor_send_netinfo:
    cld
    mov edi, tor_tx_cell
    xor eax, eax
    mov ecx, TOR_FIXED_CELL_LEN / 2
    rep stosw
    mov byte [tor_tx_cell + 4], TOR_CMD_NETINFO
    mov word [tor_tx_cell + 9], 0404h
    mov eax, [rtl8139_tcp_dst_ip]
    mov [tor_tx_cell + 11], eax
    mov esi, tor_tx_cell
    mov ecx, TOR_FIXED_CELL_LEN
    jmp tor_send_cell

; EDI/EBP = complete NETINFO payload. Check all address lengths.
tor_check_netinfo:
    lea edx, [edi + ebp]
    lea esi, [edi + 4]
    call .address
    jc .fail
    cmp esi, edx
    jae .fail
    movzx ecx, byte [esi]
    inc esi
.next:
    test ecx, ecx
    jz .valid
    call .address
    jc .fail
    dec ecx
    jmp .next
.valid:
    clc
    ret
.address:
    lea eax, [esi + 2]
    cmp eax, edx
    ja .fail
    movzx eax, byte [esi + 1]
    lea esi, [esi + eax + 2]
    cmp edx, esi
    ret
.fail:
    stc
    ret

tor_expected_identity times 32 db 0
tor_input_ip dd 0
tor_identity_ready db 0
tor_link_active db 0
tor_link_version db 0
tor_rx_buffer dd 0
tor_rx_used dd 0
tor_rx_head dd 0
tor_rx_reads dd 0
tor_tx_cell times TOR_FIXED_CELL_LEN + 3 db 0 ; rounded entropy write
tor_need_pin_msg db 'Configure the relay Ed25519 identity with torpin first',13,0
tor_pin_usage_msg db 'Usage: torpin ED25519_HEX',13,0
tor_pin_set_msg db 'Tor relay identity set',13,0
tor_link_usage_msg db 'Usage: torlink IP PORT',13,0
tor_busy_msg db 'Close the current Tor channel with torstop first',13,0
tor_certs_failure_msg db 'Tor relay CERTS verification failed',13,0
tor_channel_failure_msg db 'Tor channel setup failed',13,0
tor_channel_open_msg db 'Tor channel authenticated, link=',0
tor_channel_closed_msg db 'Tor channel closed',13,0
tor_channel_hops_msg db 'Tor circuit hops=',0
