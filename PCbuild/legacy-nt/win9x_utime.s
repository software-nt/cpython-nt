/* PYUTIME.COM runs in a DOS session on Windows 95 and 98, where Win32
 * cannot open directory handles. IN.TIM contains three little-endian
 * DOS words (access date, write date, write time), then an OEM path.
 * OUT.TIM contains one byte: zero or the DOS error code. The caller passes
 * the absolute job directory as the DOS command tail, with %HH escapes.
 * This keeps DOS startup from having to change the Win32 parent's cwd. */
.intel_syntax noprefix
.code16
.text
.global _start
_start:
    cld
    xor cx, cx
    mov cl, byte ptr [0x80]        /* Command tail length in the DOS PSP. */
    cmp cx, 2
    jb invalid_tail
    cmp cx, 126
    ja invalid_tail
    cmp byte ptr [0x81], ' '
    jne invalid_tail
    dec cx
    mov si, 0x82
    mov di, OFFSET file_address
copy_path:
    lodsb
    cmp al, '%'
    jne store_path_byte
    cmp cx, 3
    jb invalid_tail
    call read_digit
    shl al, 4
    mov ah, al
    call read_digit
    or al, ah
    sub cx, 2
store_path_byte:
    mov byte ptr [di], al
    inc di
    loop copy_path
    mov byte ptr [di], '\\'
    inc di
    mov word ptr [suffix_address], di
    push ds
    pop es
    mov si, OFFSET input_address
    mov cx, 7                     /* sizeof("IN.TIM") */
    rep movsb

    /* Return DOS critical errors to the caller without an interactive prompt.
       DOS restores the previous handler when the process exits. */
    mov ax, 0x2524
    mov dx, OFFSET critical_address
    int 0x21

    mov ax, 0x3d00                /* Open request for reading. */
    mov dx, OFFSET file_address
    int 0x21
    jc dos_error
    mov bx, ax
    mov ah, 0x3f                  /* Read request. */
    mov cx, OFFSET request_size
    mov dx, OFFSET request_address
    int 0x21
    jc dos_error
    cmp ax, 6
    jbe invalid_data
    cmp ax, OFFSET request_size
    jae invalid_data
    mov si, ax
    mov byte ptr [si + request_address], 0
    mov ah, 0x3e                  /* Close request. */
    int 0x21
    jc dos_error

    /* INT 21h / 7143h reads and writes timestamps by path. Some VFAT
       versions deny access-date updates even when the write time is writable. */
    mov ax, 0x7143
    mov bx, 5
    xor cx, cx
    mov di, word ptr [request_address]
    mov dx, OFFSET path_address
    stc
    int 0x21
    jnc set_write_time
    cmp ax, 5
    jne dos_error
set_write_time:
    mov ax, 0x7143
    mov bx, 3
    mov di, word ptr [request_address + 2]
    mov cx, word ptr [request_address + 4]
    mov dx, OFFSET path_address
    stc
    int 0x21
    jc dos_error
    xor al, al
    jmp report

critical_error:
    mov al, 3                     /* Fail. */
    iret
read_digit:
    lodsb
    sub al, '0'
    cmp al, 9
    jbe digit_valid
    sub al, 'A' - '0'
    cmp al, 5
    ja invalid_tail
    add al, 10
digit_valid:
    ret
invalid_tail:
    mov ax, 0x4c0d                /* ERROR_INVALID_DATA, no reply path. */
    int 0x21
invalid_data:
    mov al, 13                    /* ERROR_INVALID_DATA */
    jmp report
dos_error:
    test ah, ah
    jz report
    mov al, 120                   /* e.g. 7100h, function unavailable */
report:
    mov byte ptr [status_address], al
    push ds
    pop es
    mov di, word ptr [suffix_address]
    mov si, OFFSET output_address
    mov cx, 8                     /* sizeof("OUT.TIM") */
    rep movsb
    mov ah, 0x3c                  /* Create reply. */
    xor cx, cx
    mov dx, OFFSET file_address
    int 0x21
    jc exit
    mov bx, ax
    mov ah, 0x40                  /* Write status. */
    mov cx, 1
    mov dx, OFFSET status_address
    int 0x21
    mov ah, 0x3e                  /* Close reply. */
    int 0x21
exit:
    mov al, byte ptr [status_address]
    mov ah, 0x4c
    int 0x21

input_name:
    .asciz "IN.TIM"
output_name:
    .asciz "OUT.TIM"
status:
    .byte 0
suffix:
    .word 0
io_path:
    .zero 136
request:
    .zero 6
path:
    .zero 260
request_end:

.equ request_size, request_end - request
.equ input_address, input_name - _start + 0x100
.equ output_address, output_name - _start + 0x100
.equ status_address, status - _start + 0x100
.equ suffix_address, suffix - _start + 0x100
.equ file_address, io_path - _start + 0x100
.equ request_address, request - _start + 0x100
.equ path_address, path - _start + 0x100
.equ critical_address, critical_error - _start + 0x100
