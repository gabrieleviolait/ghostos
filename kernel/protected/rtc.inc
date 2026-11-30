; Read the PC CMOS clock (UTC). Return Unix seconds in EAX, or CF for
; an unstable or invalid clock. The supported years are 1970 through 2099.

rtc_utc_seconds:
    pushad
    pushfd
    cli                             ; serialize accesses to the CMOS index
    cld
    mov ebp, 16
.snapshot:
    mov al, 0Dh
    call rtc_read_cmos
    test al, 80h
    jz .invalid
    mov ecx, 20000
.wait_update:
    mov al, 0Ah
    call rtc_read_cmos
    test al, 80h
    jz .sample
    loop .wait_update
    jmp .invalid
.sample:
    mov esi, rtc_registers
    mov edi, rtc_sample
    mov ecx, rtc_register_count
.read:
    lodsb
    call rtc_read_cmos
    stosb
    loop .read
    mov al, 0Ah
    call rtc_read_cmos
    test al, 80h
    jnz .retry
    xor al, al
    call rtc_read_cmos               ; detect a rollover during sampling
    cmp al, [rtc_sample]
    je .convert
.retry:
    dec ebp
    jnz .snapshot
    jmp .invalid
.convert:
    popfd
    mov al, [rtc_sample + 2]
    and al, 80h
    mov bl, al                       ; RTC PM marker in 12-hour mode
    and byte [rtc_sample + 2], 7Fh
    test byte [rtc_sample + 7], 04h
    jnz .hour
    mov esi, rtc_sample
    mov ecx, 7
.bcd:
    movzx eax, byte [esi]
    mov edx, eax
    and eax, 15
    cmp eax, 9
    ja .error
    shr edx, 4
    cmp edx, 9
    ja .error
    imul edx, 10
    add eax, edx
    mov [esi], al
    inc esi
    loop .bcd
.hour:
    movzx edx, byte [rtc_sample + 2]
    test byte [rtc_sample + 7], 02h
    jnz .time
    cmp edx, 1
    jb .error
    cmp edx, 12
    ja .error
    jne .ampm
    xor edx, edx
.ampm:
    test bl, bl
    jz .time
    add edx, 12
.time:
    cmp edx, 23
    ja .error
    cmp byte [rtc_sample], 59
    ja .error
    cmp byte [rtc_sample + 1], 59
    ja .error
    imul edx, 3600
    movzx eax, byte [rtc_sample + 1]
    imul eax, 60
    add edx, eax
    movzx eax, byte [rtc_sample]
    lea ebp, [edx + eax]

    movzx eax, byte [rtc_sample + 5]
    cmp eax, 99
    ja .error
    movzx edx, byte [rtc_sample + 6]
    imul edx, 100
    add eax, edx
    cmp eax, 1970
    jb .error
    cmp eax, 2099
    ja .error
    mov ebx, eax
    sub eax, 1970
    imul eax, 365
    lea edx, [ebx - 1969]
    shr edx, 2
    add eax, edx                     ; preceding leap years in 1970..2099
    movzx ecx, byte [rtc_sample + 4]
    dec ecx
    cmp ecx, 11
    ja .error
    movzx edx, word [rtc_month_offsets + ecx * 2]
    add eax, edx
    movzx edx, byte [rtc_month_lengths + ecx]
    test bl, 3
    jnz .day
    cmp ecx, 1
    jb .day
    je .leap_february
    inc eax
    jmp .day
.leap_february:
    inc edx
.day:
    movzx ecx, byte [rtc_sample + 3]
    cmp ecx, 1
    jb .error
    cmp ecx, edx
    ja .error
    lea eax, [eax + ecx - 1]
    imul eax, 86400
    add eax, ebp
    mov [esp + 28], eax
    popad
    clc
    ret
.invalid:
    popfd
.error:
    popad
    stc
    ret

rtc_read_cmos:
    out 70h, al
    in al, 71h
    ret

rtc_registers db 0, 2, 4, 7, 8, 9, 32h, 0Bh
rtc_register_count equ $ - rtc_registers
rtc_sample times rtc_register_count db 0
rtc_month_offsets dw 0,31,59,90,120,151,181,212,243,273,304,334
rtc_month_lengths db 31,28,31,30,31,30,31,31,30,31,30,31
