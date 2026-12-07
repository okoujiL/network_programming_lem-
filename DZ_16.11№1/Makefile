# ============================================================================
#  Makefile — ДЗ 9 (слайд 20): модули, макросы, сборка
#  Windows: mingw32-make        Linux: make
# ============================================================================

NASM := nasm

ifeq ($(OS),Windows_NT)
ASFLAGS := -f win64
LINK    := gcc
TARGET  := prog.exe
EXE     := .exe
else
ASFLAGS := -f elf64
LINK    := ld
TARGET  := prog
EXE     :=
endif

all: $(TARGET)

main.o: main.asm iolib.inc
	$(NASM) $(ASFLAGS) main.asm -o main.o

iolib.o: iolib.asm iolib.inc
	$(NASM) $(ASFLAGS) iolib.asm -o iolib.o

$(TARGET): main.o iolib.o
	$(LINK) -o $(TARGET) main.o iolib.o

debug: main_dbg.o iolib_dbg.o
	$(LINK) -o prog_dbg$(EXE) main_dbg.o iolib_dbg.o

main_dbg.o: main.asm iolib.inc
	$(NASM) $(ASFLAGS) -DDEBUG main.asm -o main_dbg.o

iolib_dbg.o: iolib.asm iolib.inc
	$(NASM) $(ASFLAGS) -DDEBUG iolib.asm -o iolib_dbg.o

clean:
	rm -f *.o *.exe prog

.PHONY: all debug clean
