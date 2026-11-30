; Application traffic for the pinned TLS 1.3 client.
TLS_WRITE_CAP equ 1024
TLS_WRITE_MAX equ TLS_WRITE_CAP - 22

tls_finish_client:
    pushad
    mov esi, tls_client_hs_traffic_secret
    mov ecx, [tls_transcript_used]
    mov edi, tls_client_finished + 4
    call tls_make_finished
    call tls_derive_application_keys
    mov esi, tls_client_finished
    mov ecx, 36
    mov al, 16h
    mov edx, tls_client_hs_key
    mov ebp, tls_client_hs_iv
    mov ebx, tls_client_record_seq
    mov dword [ebx], 0
    mov dword [ebx + 4], 0
    call tls_send_record
    jc .done
    mov dword [tls_client_record_seq], 0
    mov dword [tls_client_record_seq + 4], 0
    mov dword [tls_server_record_seq], 0
    mov dword [tls_server_record_seq + 4], 0
    clc
.done:
    pushfd
    mov edi, tls_client_finished + 4
    xor eax, eax
    mov ecx, 8
    cld
    rep stosd
    popfd
    popad
    ret

tls_derive_application_keys:
    pushad
    mov esi, tls_handshake_secret
    mov edi, tls_application_derived
    mov edx, tls_label_derived
    mov ebx, tls_label_derived_len
    mov eax, tls_empty_hash
    mov ecx, 32
    call tls_hkdf_expand_label_32
    mov esi, tls_application_derived
    mov edx, tls_runtime_zero_hash
    mov edi, tls_master_secret
    mov ebx, 32
    call hmac_sha256_hash

    mov esi, [tls_transcript]
    mov ecx, [tls_transcript_used]
    mov edi, tls_transcript_hash
    call sha256_hash_buffer
    mov esi, tls_master_secret
    mov edi, tls_traffic_secret_scratch
    mov edx, tls_client_app_label
    mov ebx, tls_client_app_label_len
    mov eax, tls_transcript_hash
    mov ecx, 32
    call tls_hkdf_expand_label_32
    mov esi, tls_traffic_secret_scratch
    mov edi, tls_client_app_key
    call tls_expand_application_key

    mov esi, tls_master_secret
    mov edi, tls_traffic_secret_scratch
    mov edx, tls_server_app_label
    mov ebx, tls_server_app_label_len
    mov eax, tls_transcript_hash
    mov ecx, 32
    call tls_hkdf_expand_label_32
    mov esi, tls_traffic_secret_scratch
    mov edi, tls_server_app_key
    call tls_expand_application_key
    xor eax, eax
    mov edi, tls_application_derived
    mov ecx, 24                    ; derived, master and temporary traffic secret
    rep stosd
    popad
    ret

; ESI = application traffic secret. EDI = key and IV destination.
tls_expand_application_key:
    mov edx, tls_label_key
    mov ebx, tls_label_key_len
    xor ecx, ecx
    call tls_hkdf_expand_label_32
    add edi, 32
    push edi
    mov edi, tls_runtime_tmp32
    mov edx, tls_label_iv
    mov ebx, tls_label_iv_len
    call tls_hkdf_expand_label_12
    pop edi
    mov esi, tls_runtime_tmp32
    mov ecx, 3
    cld
    rep movsd
    ret

; Send one protected record. ESI/ECX = content, AL = inner type,
; EDX = key, EBP = IV, EBX = 64-bit sequence number address.
tls_send_record:
    pushad
    cld
    cmp ecx, TLS_WRITE_MAX
    ja .fail
    cmp dword [ebx + 4], -1
    jne .sequence_ok
    cmp dword [ebx], -1
    je .fail
.sequence_ok:
    mov [tls_write_desc], edx
    mov edx, [ebp]
    mov [tls_write_nonce], edx
    mov edx, [ebx + 4]
    bswap edx
    xor edx, [ebp + 4]
    mov [tls_write_nonce + 4], edx
    mov edx, [ebx]
    bswap edx
    xor edx, [ebp + 8]
    mov [tls_write_nonce + 8], edx

    mov edi, tls_write_buffer + 5
    lea edx, [ecx + 1]
    rep movsb
    stosb                         ; TLSInnerPlaintext ContentType
    mov [tls_write_desc + 20], edx
    mov [tls_write_desc + 24], edi
    mov ecx, edx
    add ecx, 16
    mov byte [tls_write_buffer], 17h
    mov word [tls_write_buffer + 1], 0303h
    xchg cl, ch
    mov [tls_write_buffer + 3], cx
    xchg cl, ch
    add ecx, 5
    mov esi, tls_write_desc
    call aead_seal
    jc .fail
    mov esi, tls_write_buffer
    call rtl8139_tcp_send
    jc .fail
    add dword [ebx], 1
    adc dword [ebx + 4], 0
    popad
    clc
    ret
.fail:
    popad
    stc
    ret

tls_send_application_record:
    push edx
    push ebp
    push ebx
    mov edx, tls_client_app_key
    mov ebp, tls_client_app_iv
    mov ebx, tls_client_record_seq
    call tls_send_record
    pop ebx
    pop ebp
    pop edx
    ret

; EDI = authenticated plaintext, EAX = length and EDX = inner type.
; CF on timeout, read failure or authentication failure.
tls_read_application_record:
    call tls_read_record
    jc .invalid
    test eax, eax
    jz .invalid
    lea ecx, [eax + 5]
    lea edi, [esi + 5]
    mov eax, [tls_server_record_seq + 4]
    mov edx, [tls_server_record_seq]
    push ebp
    mov ebp, tls_server_app_key
    mov ebx, tls_server_app_iv
    mov byte [tls_open_content_type], 17h
    call tls_open_record
    pop ebp
    jc .invalid
    add dword [tls_server_record_seq], 1
    adc dword [tls_server_record_seq + 4], 0
    ret
.invalid:
    stc
    ret

tls_get_loopback:
    pushad
    cmp byte [tls_peer_phase], TLS_PHASE_APPLICATION
    jne .unavailable
    mov esi, tls_http_request
    mov ecx, tls_http_request_len
    mov al, 17h
    call tls_send_application_record
    jc .invalid
    mov ebp, 128
.read:
    call tls_read_application_record
    jc .invalid
    cmp dl, 15h
    je .alert
    cmp dl, 16h
    je .ticket
    mov esi, edi
    mov ecx, eax
    call tls_print_application_bytes
    jmp .continue
.ticket:
    mov esi, edi
    mov ecx, eax
    call tls_discard_session_tickets
    jc .invalid
.continue:
    dec ebp
    jnz .read
    jmp .invalid
.alert:
    cmp eax, 2
    jne .invalid
    cmp word [edi], 1              ; warning close_notify
    jne .invalid
    mov esi, tls_close_notify
    mov ecx, 2
    mov al, 15h
    call tls_send_application_record
    jc .invalid
    mov esi, tls_http_done_msg
    jmp .close
.invalid:
    mov esi, tls_http_fail_msg
.close:
    call pm_print_string
    call tls_cancel_peer_flight
    call rtl8139_tcp_abort
    popad
    ret
.unavailable:
    mov esi, tls_http_unavailable_msg
    call pm_print_string
    popad
    ret

; Ignore complete NewSessionTicket messages. KeyUpdate is unsupported.
tls_discard_session_tickets:
.next:
    cmp ecx, 4
    jb .invalid
    cmp byte [esi], 4
    jne .invalid
    mov eax, [esi]
    bswap eax
    and eax, 0FFFFFFh
    add eax, 4
    sub ecx, eax
    jc .invalid
    add esi, eax
    test ecx, ecx
    jnz .next
    clc
    ret
.invalid:
    stc
    ret

; Render the diagnostic response as safe console text.
tls_print_application_bytes:
    test ecx, ecx
    jz .done
    cld
.next:
    lodsb
    cmp al, 13
    je .skip
    cmp al, 10
    je .print
    cmp al, 32
    jb .replace
    cmp al, 126
    jbe .print
.replace:
    mov al, '.'
.print:
    call pm_print_char
.skip:
    loop .next
.done:
    ret

tls_client_record_seq dq 0
tls_client_finished db 14h, 0, 0, 32
    times 32 db 0
tls_application_material:
tls_application_derived times 32 db 0
tls_master_secret times 32 db 0
tls_traffic_secret_scratch times 32 db 0
tls_client_app_key times 32 db 0
tls_client_app_iv times 12 db 0
tls_server_app_key times 32 db 0
tls_server_app_iv times 12 db 0
tls_application_material_end:
tls_client_app_label db 'c ap traffic'
tls_client_app_label_len equ $ - tls_client_app_label
tls_server_app_label db 's ap traffic'
tls_server_app_label_len equ $ - tls_server_app_label
tls_write_nonce times 12 db 0
tls_write_buffer times TLS_WRITE_CAP db 0
tls_write_desc dd 0, tls_write_nonce, tls_write_buffer, 5, tls_write_buffer + 5, 0, 0, tls_write_buffer + 5
tls_close_notify db 1, 0
tls_http_request db 'GET / HTTP/1.0',13,10,'Host: ghostos.local',13,10,13,10
tls_http_request_len equ $ - tls_http_request
tls_http_done_msg db 13,'TLS close_notify received',13,0
tls_http_fail_msg db 13,'TLS response interrupted or invalid',13,0
tls_http_unavailable_msg db 'TLS connection with a pinned peer required',13,0
