; ============================================================================
;  iolib.inc — макросы ввода-вывода (ДЗ 9, слайд 20)
;  PRINT_DEC reg  — напечатать число из регистра/константы
;  READ_DEC  reg  — прочитать число и положить его в регистр
; ============================================================================
%ifndef IOLIB_INC
%define IOLIB_INC

%macro PRINT_DEC 1
        mov     rax, %1
        call    print_dec
%endmacro

%macro READ_DEC 1
        call    read_dec
        mov     %1, rax
%endmacro

%endif
