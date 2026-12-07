; ============================================================================
;  iolib.asm — библиотека ввода-вывода десятичных чисел (ДЗ 9, слайд 20)
;  print_dec: rax -> строка в stdout
;  read_dec:  stdin -> rax
;  print_str: rsi = указатель, rdx = длина
;
;  Собирается под Windows x64 и под Linux x86-64:
;    nasm -f win64 iolib.asm -o iolib.o   (вывод через libc)
;    nasm -f elf64 iolib.asm -o iolib.o   (вывод через syscall)
; ============================================================================
BITS 64
default rel

global print_dec
global read_dec
global print_str

%ifidn __OUTPUT_FORMAT__, win64
extern printf
extern scanf
%endif

section .bss
buf:    resb 64

%ifidn __OUTPUT_FORMAT__, win64
section .rdata
fmt_s:  db "%s", 0
fmt_ps: db "%.*s", 0
fmt_in: db "%63s", 0
%endif

section .text

; ----------------------------------------------------------------------------
; print_str: rsi = адрес строки, rdx = длина
; ----------------------------------------------------------------------------
print_str:
%ifidn __OUTPUT_FORMAT__, win64
        sub     rsp, 40             ; 32 байта теневого пространства + выравнивание
        mov     r8, rsi
        lea     rcx, [rel fmt_ps]
        xor     eax, eax
        call    printf
        add     rsp, 40
%else
        mov     eax, 1              ; write
        mov     edi, 1              ; stdout
        syscall
%endif
        ret

; ----------------------------------------------------------------------------
; print_dec: rax = знаковое число
; ----------------------------------------------------------------------------
print_dec:
        push    rbx
        push    r12
        push    r13
%ifidn __OUTPUT_FORMAT__, win64
        push    rsi
        sub     rsp, 8
%endif

        mov     r12, rax
        xor     r13d, r13d
        test    rax, rax
        jns     .abs_ok
        mov     r13d, 1
        neg     r12
.abs_ok:
        lea     rbx, [rel buf + 63]
        mov     byte [rbx], 0
        mov     rax, r12
        mov     r10, 10
.digit:
        xor     edx, edx
        div     r10
        add     dl, '0'
        dec     rbx
        mov     [rbx], dl
        test    rax, rax
        jnz     .digit

        test    r13d, r13d
        jz      .out
        dec     rbx
        mov     byte [rbx], '-'
.out:
        lea     rdx, [rel buf + 63]
        sub     rdx, rbx
        mov     rsi, rbx
        call    print_str

%ifidn __OUTPUT_FORMAT__, win64
        add     rsp, 8
        pop     rsi
%endif
        pop     r13
        pop     r12
        pop     rbx
        ret

; ----------------------------------------------------------------------------
; read_dec: прочитать число, вернуть в rax
; ----------------------------------------------------------------------------
read_dec:
%ifidn __OUTPUT_FORMAT__, win64
        push    rsi
        sub     rsp, 32
        mov     byte [rel buf], 0
        lea     rcx, [rel fmt_in]
        lea     rdx, [rel buf]
        xor     eax, eax
        call    scanf
        add     rsp, 32
%else
        xor     eax, eax            ; read
        xor     edi, edi            ; stdin
        lea     rsi, [rel buf]
        mov     edx, 63
        syscall
        lea     rsi, [rel buf]
        mov     byte [rsi + rax], 0
%endif

        lea     rsi, [rel buf]
        xor     eax, eax
        xor     r8d, r8d
        cmp     byte [rsi], '-'
        jne     .loop
        mov     r8d, 1
        inc     rsi
.loop:
        movzx   ecx, byte [rsi]
        sub     ecx, '0'
        cmp     ecx, 9
        ja      .done
        imul    rax, rax, 10
        add     rax, rcx
        inc     rsi
        jmp     .loop
.done:
        test    r8d, r8d
        jz      .ret
        neg     rax
.ret:
%ifidn __OUTPUT_FORMAT__, win64
        pop     rsi
%endif
        ret
