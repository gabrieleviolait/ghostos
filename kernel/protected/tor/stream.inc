; One exit stream on the currently configured three-hop circuit.
TOR_RELAY_BEGIN equ 1
TOR_RELAY_DATA equ 2
TOR_RELAY_END equ 3
TOR_RELAY_CONNECTED equ 4
TOR_END_DONE equ 6
; Stay below the legacy per-stream and circuit SENDME thresholds.
TOR_DATA_BUDGET equ 48

tor_forget_stream:
    mov dword [tor_stream_id], 0
    mov dword [tor_stream_pending], 0
    mov dword [tor_stream_remaining], 0
    ret

; ESI/ECX = hostname:port and terminal NUL. Routing and DNS are handled
; by the exit. Use a fresh nonzero stream ID for each opened stream.
tor_stream_open:
    pushad
    cmp dword [tor_hop_count], TOR_PATH_HOPS
    jne .failed
    cmp dword [tor_stream_id], 0
    jne .failed
    cmp dword [tor_stream_number], 65535
    jae .failed
    inc dword [tor_stream_number]
    mov ebx, [tor_stream_number]
    mov [tor_stream_id], ebx
    mov al, TOR_RELAY_BEGIN
    mov edx, TOR_PATH_HOPS - 1
    call tor_send_relay
    jc .abort
    call tor_receive_stream_relay
    jc .abort
    cmp eax, TOR_RELAY_CONNECTED
    je .done
    cmp eax, TOR_RELAY_END
    jne .abort
    call tor_forget_stream
    jmp .failed
.done:
    popad
    clc
    ret
.abort:
    call tor_close_channel
.failed:
    popad
    stc
    ret

; ESI/ECX = stream data. Send using relay cells with no direct fallback.
tor_stream_send:
    pushad
    mov ebp, ecx
.next:
    test ebp, ebp
    jz .sent
    mov ebx, [tor_stream_id]
    test ebx, ebx
    jz .failed
    cmp dword [tor_path_data_sent], TOR_DATA_BUDGET
    jae .abort
    mov ecx, TOR_RELAY_DATA_MAX
    cmp ebp, ecx
    jae .count
    mov ecx, ebp
.count:
    mov al, TOR_RELAY_DATA
    mov edx, TOR_PATH_HOPS - 1
    call tor_send_relay
    jc .abort
    inc dword [tor_path_data_sent]
    add esi, ecx
    sub ebp, ecx
    jmp .next
.sent:
    popad
    clc
    ret
.abort:
    call tor_close_channel
.failed:
    popad
    stc
    ret

; EDI = destination, ECX = capacity. EAX = bytes copied, zero on EOF.
; CF indicates an error and closes the channel.
tor_stream_read:
    pushad
    cmp dword [tor_stream_remaining], 0
    jne .buffered
    cmp dword [tor_stream_id], 0
    je .eof
    call tor_receive_stream_relay
    jc .abort
    cmp eax, TOR_RELAY_END
    je .end
    cmp eax, TOR_RELAY_DATA
    jne .abort
    test ecx, ecx
    jz .abort
    cmp dword [tor_path_data_received], TOR_DATA_BUDGET
    jae .abort
    inc dword [tor_path_data_received]
    mov [tor_stream_pending], edi
    mov [tor_stream_remaining], ecx
.buffered:
    mov edi, [esp]
    mov ecx, [esp + 24]
    mov eax, [tor_stream_remaining]
    cmp ecx, eax
    jbe .copy
    mov ecx, eax
.copy:
    mov [esp + 28], ecx
    sub [tor_stream_remaining], ecx
    mov esi, [tor_stream_pending]
    cld
    rep movsb
    mov [tor_stream_pending], esi
    popad
    clc
    ret
.end:
    cmp ecx, 1
    jb .abort
    cmp byte [edi], TOR_END_DONE
    jne .abort
    call tor_forget_stream
.eof:
    mov dword [esp + 28], 0
    popad
    clc
    ret
.abort:
    call tor_close_channel
    mov dword [esp + 28], 0
    popad
    stc
    ret

tor_receive_stream_relay:
    call tor_receive_relay
    jc .failed
    cmp edx, TOR_PATH_HOPS - 1
    jne .failed
    cmp ebx, [tor_stream_id]
    jne .failed
    clc
    ret
.failed:
    stc
    ret

tor_stream_number dd 0
tor_stream_id dd 0
tor_stream_pending dd 0
tor_stream_remaining dd 0
tor_path_data_received dd 0
tor_path_data_sent dd 0
