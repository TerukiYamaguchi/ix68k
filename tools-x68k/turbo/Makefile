# tools-x68k/turbo/Makefile — turbo.x と turbodrv.x（Issue #20）のビルド
# ソースは src/、中間ファイルは obj/ に置く。
# turbo.x は標準スタートアップをリンクする（tools-x68k/hostfile と同じ構成）。
# turbodrv.x は標準ライブラリなし。常駐部を先頭に置くので、リンク順を変えないこと。

CROSS  = m68k-xelf-
CC     = $(CROSS)gcc
CFLAGS = -m68000 -O2 -Wall -Wextra

ELF2X68K = /opt/homebrew/opt/elf2x68k/bin/elf2x68k.py

SRC = src
OBJ = obj

DRV_CFLAGS = -m68000 -Os -Wall -Wextra -ffreestanding -fno-builtin \
             -fno-tree-loop-distribute-patterns
RESIDENT = $(addprefix $(OBJ)/,head.o resident.o match.o resident_end.o)
TRANSIENT = $(addprefix $(OBJ)/,start.o drvmain.o conf.o find.o)
HEADERS = $(addprefix $(SRC)/,conf.h fold.h drv.h find.h)

all: turbo.x turbodrv.x

turbo.x: $(OBJ)/turbo.elf
	python3 $(ELF2X68K) -o $@ $<

# turbo.x は常駐部を持たないので、常駐の長さをビルドした常駐版から取る
$(OBJ)/resident_len.h: $(OBJ)/turbodrv.elf
	$(CROSS)nm $< | awk '$$3 == "ix_resident_end" { print "#define IX_RESIDENT_LENGTH 0x" $$1 "u" }' > $@
	grep -q IX_RESIDENT_LENGTH $@

$(OBJ)/turbo.elf: $(SRC)/turbo.c $(SRC)/find.c $(OBJ)/resident_len.h $(HEADERS)
	$(CC) $(CFLAGS) -I$(OBJ) -o $@ $(SRC)/turbo.c $(SRC)/find.c

turbodrv.x: $(OBJ)/turbodrv.elf
	python3 $(ELF2X68K) -o $@ $<

$(OBJ)/turbodrv.elf: $(RESIDENT) $(TRANSIENT)
	$(CC) -m68000 -nostartfiles -nostdlib -Wl,-e,ix_start -Wl,-Map,$(OBJ)/turbodrv.map -o $@ $^ -lx68kdos -lc -lgcc

$(OBJ)/%.o: $(SRC)/%.c $(HEADERS) | $(OBJ)
	$(CC) $(DRV_CFLAGS) -c -o $@ $<

$(OBJ)/%.o: $(SRC)/%.S | $(OBJ)
	$(CC) -m68000 -c -o $@ $<

$(OBJ):
	mkdir -p $@

clean:
	-rm -rf $(OBJ) turbo.x turbodrv.x

.PHONY: all clean
