; TLS 1.3 server flight over the GhostNet byte stream.
; CertificateVerify and a trusted certificate pin are required before
; sending a client Finished and enabling application records.

TLS_PHASE_SERVER_HELLO equ 0
TLS_PHASE_ENCRYPTED_EXTENSIONS equ 1
TLS_PHASE_FINISHED equ 4
TLS_PHASE_STOPPED equ 5
TLS_PHASE_APPLICATION equ 6
TLS_PHASE_TOR equ 7
TLS_WIRE_CAP equ TLS_RECORD_MAX_CIPHERTEXT + 5
TLS_TRANSCRIPT_CAP equ 65536

tls_reset_peer_flight:
    mov byte [tls_peer_phase], TLS_PHASE_SERVER_HELLO
    mov dword [tls_wire_used], 0
    mov dword [tls_hello_used], 0
    mov dword [tls_transcript_used], 0
    mov dword [tls_handshake_offset], 0
    mov dword [tls_server_record_seq], 0
    mov dword [tls_server_record_seq + 4], 0
    ret

tls_cancel_peer_flight:
    pushad
    mov byte [tls_peer_phase], TLS_PHASE_STOPPED
    mov byte [tls_client_ephemeral_ready], 0
    mov byte [tls_shared_secret_ready], 0
    mov byte [tls_handshake_secrets_ready], 0
    mov byte [tls_handshake_key_iv_ready], 0
    mov byte [tls_pin_ready], 0
    mov byte [tls_relay_mode], 0
    call tor_forget_channel
    mov dword [tls_certificate_modulus], 0
    mov dword [tls_serverhello_saved_len], 0
    xor eax, eax
    cld
    mov edi, tls_client_private_key
    mov ecx, 8
    rep stosd
    mov edi, tls_shared_secret
    mov ecx, 8
    rep stosd
    mov edi, tls_handshake_secret
    mov ecx, 24                    ; handshake secret and both traffic secrets
    rep stosd
    mov edi, tls_client_hs_key
    mov ecx, 30                    ; both record keys, IVs and IV scratch
    rep stosd
    mov edi, tls_application_material
    mov ecx, (tls_application_material_end - tls_application_material) / 4
    rep stosd
    popad
    ret

tls_receive_server_flight:
    pushad
    cmp byte [tls_peer_phase], TLS_PHASE_STOPPED
    jae .done
    cmp byte [tls_client_ephemeral_ready], 1
    je .reserve
    cmp byte [tls_handshake_key_iv_ready], 1
    jne .done
.reserve:
    cmp dword [tls_wire], 0
    jne .ready
    ; One workspace for the lifetime of the single native TLS client.
    mov ecx, TLS_WIRE_CAP + TLS_TRANSCRIPT_CAP
    call kmalloc
    jc .memory
    mov [tls_wire], eax
    add eax, TLS_WIRE_CAP
    mov [tls_transcript], eax
.ready:
    mov ebp, 64
.next:
    call tls_read_record
    jc .invalid
    test eax, eax
    jz .idle
    cmp byte [esi], 14h
    je .compat_ccs
    cmp byte [tls_peer_phase], TLS_PHASE_SERVER_HELLO
    je .server_hello

    lea ecx, [eax + 5]
    lea edi, [esi + 5]
    mov eax, [tls_server_record_seq + 4]
    mov edx, [tls_server_record_seq]
    call tls_open_server_handshake_record
    jc .bad_record
    add dword [tls_server_record_seq], 1
    adc dword [tls_server_record_seq + 4], 0
    jc .invalid
    cmp edx, 16h
    jne .invalid
    test eax, eax
    jz .invalid
    mov esi, edi
    mov ecx, eax
    call tls_transcript_append
    jc .invalid
    call tls_process_server_messages
    jc .invalid
    cmp byte [tls_peer_phase], TLS_PHASE_STOPPED
    je .stop
    ja .done
    jmp .continue
.compat_ccs:
    cmp byte [tls_peer_phase], TLS_PHASE_SERVER_HELLO
    je .invalid
    cmp eax, 1
    jne .invalid
    cmp byte [esi + 5], 1
    jne .invalid
    jmp .continue
.server_hello:
    cmp byte [esi], 16h
    jne .invalid
    call tls_receive_server_hello
    jc .invalid
.continue:
    dec ebp
    jnz .next
    jmp .done
.idle:
    cmp byte [rtl8139_tcp_state], TCP_STATE_ESTABLISHED
    je .done
.invalid:
    mov esi, tls_server_flight_invalid_msg
    jmp .fail
.bad_record:
    mov esi, tls_server_record_bad_msg
    jmp .fail
.memory:
    mov esi, tls_server_flight_memory_msg
.fail:
    call pm_print_string
.stop:
    call tls_cancel_peer_flight
    call rtl8139_tcp_abort
.done:
    popad
    ret

; ESI = accumulated wire record, EAX = payload length. A zero return
; preserves any partial record. CF indicates an invalid record header.
tls_read_record:
    mov esi, [tls_wire]
.fill:
    mov ebx, [tls_wire_used]
    mov ecx, 5
    cmp ebx, ecx
    jb .read
    cmp word [esi + 1], 0303h
    jne .invalid
    movzx eax, word [esi + 3]
    xchg al, ah
    cmp eax, 1
    jb .invalid
    mov ecx, TLS_RECORD_MAX_CIPHERTEXT
    cmp byte [esi], 17h
    je .check_length
    mov ecx, TLS_RECORD_MAX_PLAINTEXT
.check_length:
    cmp eax, ecx
    ja .invalid
    lea ecx, [eax + 5]
    cmp ebx, ecx
    jne .read
    mov dword [tls_wire_used], 0
    clc
    ret
.read:
    sub ecx, ebx
    lea edi, [esi + ebx]
    call rtl8139_tcp_read
    test eax, eax
    jz .idle
    add [tls_wire_used], eax
    jmp .fill
.idle:
    clc
    ret
.invalid:
    stc
    ret

; Accept a ServerHello spread across multiple cleartext records.
; The client offers an empty session ID, X25519 and ChaCha20-Poly1305 only.
tls_receive_server_hello:
    lea esi, [esi + 5]
    mov edx, [tls_hello_used]
    lea ebx, [edx + eax]
    cmp ebx, TLS_SERVER_HELLO_CAP
    ja .invalid
    mov [tls_hello_used], ebx
    lea edi, [tls_serverhello_saved + edx]
    mov ecx, eax
    cld
    rep movsb
    cmp ebx, 4
    jb .waiting
    cmp byte [tls_serverhello_saved], 2
    jne .invalid
    mov eax, [tls_serverhello_saved]
    bswap eax
    and eax, 0FFFFFFh
    add eax, 4
    ; A 40-byte fixed body and the two extensions the client negotiated.
    cmp eax, 4 + 40 + 6 + 40
    jne .invalid
    cmp ebx, eax
    jb .waiting
    jne .invalid
    cmp word [tls_serverhello_saved + 4], 0303h
    jne .invalid
    cmp dword [tls_serverhello_saved + 38], 00031300h
    jne .invalid
    cmp word [tls_serverhello_saved + 42], 2E00h
    jne .invalid

    mov esi, tls_serverhello_saved + 44
    mov edi, tls_serverhello_saved + 90
    xor edx, edx                   ; bit for each seen extension
.extension:
    lea eax, [esi + 4]
    cmp eax, edi
    ja .invalid
    cmp dword [esi], 02002B00h
    je .version
    cmp dword [esi], 24003300h
    jne .invalid
    lea eax, [esi + 40]
    cmp eax, edi
    ja .invalid
    cmp dword [esi + 4], 20001D00h
    jne .invalid
    bts edx, 1
    jc .invalid
    push edi
    add esi, 8
    mov edi, rtl8139_tls_server_pubkey
    mov ecx, 32
    rep movsb
    pop edi
    jmp .next_ext
.version:
    lea eax, [esi + 6]
    cmp eax, edi
    ja .invalid
    cmp word [esi + 4], 0403h
    jne .invalid
    bts edx, 0
    jc .invalid
    mov esi, eax
.next_ext:
    cmp esi, edi
    jb .extension
    cmp edx, 3
    jne .invalid

    mov [tls_serverhello_saved_len], ebx
    mov word [rtl8139_tls_selected_version], 0304h
    mov word [rtl8139_tls_selected_cipher], 1303h
    mov word [rtl8139_tls_selected_group], 001Dh
    mov dword [rtl8139_tls_server_key_share_len], 32
    call tls_derive_shared_secret
    call tls_derive_handshake_secrets
    call tls_derive_handshake_key_iv
    cmp byte [tls_handshake_key_iv_ready], 1
    jne .invalid
    mov esi, tls_clienthello_payload + 5
    mov ecx, tls_clienthello_len - 5
    call tls_transcript_append
    jc .invalid
    mov esi, tls_serverhello_saved
    mov ecx, [tls_serverhello_saved_len]
    call tls_transcript_append
    jc .invalid
    mov eax, [tls_transcript_used]
    mov [tls_handshake_offset], eax
    mov byte [tls_peer_phase], TLS_PHASE_ENCRYPTED_EXTENSIONS
    call rtl8139_print_tls_selected_cipher_summary
.waiting:
    clc
    ret
.invalid:
    stc
    ret

; Append only authenticated handshake bytes, without record framing.
tls_transcript_append:
    mov edx, [tls_transcript_used]
    lea eax, [edx + ecx]
    cmp eax, TLS_TRANSCRIPT_CAP
    ja .invalid
    mov [tls_transcript_used], eax
    mov edi, [tls_transcript]
    add edi, edx
    cld
    rep movsb
    clc
    ret
.invalid:
    stc
    ret

tls_process_server_messages:
.next:
    mov ebx, [tls_handshake_offset]
    mov ecx, [tls_transcript_used]
    sub ecx, ebx
    cmp ecx, 4
    jb .waiting
    mov esi, [tls_transcript]
    add esi, ebx
    mov eax, [esi]
    bswap eax
    and eax, 0FFFFFFh
    add eax, 4
    lea edx, [ebx + eax]
    cmp edx, TLS_TRANSCRIPT_CAP
    ja .invalid
    cmp eax, ecx
    ja .waiting
    movzx edi, byte [tls_peer_phase]
    mov dl, [tls_server_message_types + edi - 1]
    cmp [esi], dl
    jne .invalid
    cmp edi, TLS_PHASE_FINISHED
    je .finished
    cmp edi, TLS_PHASE_ENCRYPTED_EXTENSIONS
    jne .maybe_authenticate
    call tls_check_encrypted_extensions
    jc .invalid
.maybe_authenticate:
    cmp byte [tls_relay_mode], 1
    je .check_certificate
    cmp byte [tls_pin_ready], 1
    jne .record_message
.check_certificate:
    cmp edi, 2
    jne .maybe_cv
    call tls_check_server_leaf
    jnc .record_message
    mov esi, tls_pin_mismatch_msg
    jmp .verification_failed
.maybe_cv:
    cmp edi, 3
    jne .record_message
    call tls_check_certificate_verify
    jnc .record_message
    mov esi, tls_bad_signature_msg
    jmp .verification_failed
.record_message:
    add [tls_handshake_offset], eax
    inc byte [tls_peer_phase]
    mov esi, [tls_server_message_names + edi * 4 - 4]
    call pm_print_string
    jmp .next
.finished:
    cmp eax, 36
    jne .invalid
    cmp eax, ecx
    jne .invalid                  ; Finished ends the server handshake record
    add esi, 4
    mov ecx, ebx
    call tls_verify_server_finished
    jc .invalid
    mov esi, tls_server_finished_msg
    call pm_print_string
    cmp byte [tls_relay_mode], 1
    je .send_finished
    cmp byte [tls_pin_ready], 1
    je .send_finished
    mov esi, tls_unverified_msg
    call pm_print_string
    mov byte [tls_peer_phase], TLS_PHASE_STOPPED
.waiting:
    clc
    ret
.send_finished:
    call tls_finish_client
    jc .invalid
    cmp byte [tls_relay_mode], 1
    je .relay_tls
    mov byte [tls_peer_phase], TLS_PHASE_APPLICATION
    mov esi, tls_connected_msg
    call pm_print_string
    jmp .waiting
.relay_tls:
    mov byte [tls_peer_phase], TLS_PHASE_TOR
    jmp .waiting
.verification_failed:
    call pm_print_string
.invalid:
    stc
    ret

; The only EncryptedExtensions entry applicable to this ClientHello is
; supported_groups. An empty extension list is valid as well.
tls_check_encrypted_extensions:
    pushad
    cmp eax, 6
    jb .fail
    sub eax, 6
    movzx ecx, word [esi + 4]
    xchg cl, ch
    cmp eax, ecx
    jne .fail
    test ecx, ecx
    jz .valid
    cmp ecx, 8
    jb .fail
    test cl, 1
    jnz .fail
    cmp word [esi + 6], 0A00h
    jne .fail
    movzx eax, word [esi + 8]
    xchg al, ah
    sub ecx, 4
    cmp ecx, eax
    jne .fail
    movzx eax, word [esi + 10]
    xchg al, ah
    sub ecx, 2
    cmp ecx, eax
    jne .fail
.valid:
    popad
    clc
    ret
.fail:
    popad
    stc
    ret

; ESI = presented verify_data, ECX = transcript length before Finished.
tls_verify_server_finished:
    pushad
    push esi
    mov esi, tls_server_hs_traffic_secret
    mov edi, tls_verify_data
    call tls_make_finished
    pop esi
    mov edi, tls_verify_data
    xor edx, edx
    mov ecx, 32
.compare:
    lodsb
    xor al, [edi]
    or dl, al
    inc edi
    loop .compare
    xor eax, eax
    mov edi, tls_verify_data
    mov ecx, 8
    rep stosd
    neg dl                        ; CF iff any byte differed
    popad
    ret

; ESI = handshake traffic secret, ECX = transcript prefix length.
; EDI = destination for the 32-byte Finished verify_data.
tls_make_finished:
    pushad
    push esi
    push edi
    mov esi, [tls_transcript]
    mov edi, tls_transcript_hash
    call sha256_hash_buffer
    mov esi, [esp + 4]
    mov edx, tls_label_finished
    mov ebx, 8
    xor ecx, ecx
    mov edi, tls_finished_key
    call tls_hkdf_expand_label_32
    mov esi, tls_finished_key
    mov ecx, 32
    mov edx, tls_transcript_hash
    mov ebx, 32
    pop edi
    call hmac_sha256_hash
    pop esi
    xor eax, eax
    mov edi, tls_finished_key
    mov ecx, 8
    rep stosd
    popad
    ret

TLS_SERVER_HELLO_CAP equ 384
tls_serverhello_saved_len dd 0
tls_serverhello_saved times TLS_SERVER_HELLO_CAP db 0
tls_wire dd 0
tls_wire_used dd 0
tls_transcript dd 0
tls_transcript_used dd 0
tls_handshake_offset dd 0
tls_hello_used dd 0
tls_server_record_seq dq 0
tls_peer_phase db TLS_PHASE_STOPPED
tls_relay_mode db 0
tls_finished_key times 32 db 0
tls_verify_data times 32 db 0
tls_label_finished db 'finished'
tls_server_message_types db 08h, 0Bh, 0Fh, 14h
tls_server_message_names dd tls_ee_msg, tls_certificate_msg, tls_certificate_verify_msg
tls_ee_msg db 'TLS EncryptedExtensions opened',13,0
tls_certificate_msg db 'TLS Certificate opened',13,0
tls_certificate_verify_msg db 'TLS CertificateVerify opened',13,0
tls_server_finished_msg db 'TLS server Finished verified',13,0
tls_unverified_msg db 'TLS peer identity unverified',13,0
tls_pin_mismatch_msg db 'TLS certificate pin mismatch or unsupported certificate',13,0
tls_bad_signature_msg db 'TLS CertificateVerify signature rejected',13,0
tls_connected_msg db 'TLS established with pinned peer',13,0
tls_server_record_bad_msg db 'TLS rejected encrypted server record',13,0
tls_server_flight_invalid_msg db 'TLS rejected incomplete or invalid server flight',13,0
tls_server_flight_memory_msg db 'TLS workspace allocation failed',13,0
