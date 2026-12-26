# tools-x68k/ixturbo/Makefile — ixturbo.x と ixturbodrv.x（Issue #20）のビルド
# ソースは src/、中間ファイルは obj/ に置く。
# ixturbo.x は標準スタートアップをリンクする（tools-x68k/hostfile と同じ構成）。
# ixturbodrv.x は標準ライブラリなし。常駐部を先頭に置くので、リンク順を変えないこと。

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

all: ixturbo.x ixturbodrv.x

ixturbo.x: $(OBJ)/ixturbo.elf
	python3 $(ELF2X68K) -o $@ $<

# ixturbo.x は常駐部を持たないので、常駐の長さをビルドした常駐版から取る
$(OBJ)/resident_len.h: $(OBJ)/ixturbodrv.elf
	$(CROSS)nm $< | awk '$$3 == "ix_resident_end" { print "#define IX_RESIDENT_LENGTH 0x" $$1 "u" }' > $@
	grep -q IX_RESIDENT_LENGTH $@

$(OBJ)/ixturbo.elf: $(SRC)/ixturbo.c $(SRC)/find.c $(OBJ)/resident_len.h $(HEADERS)
	$(CC) $(CFLAGS) -I$(OBJ) -o $@ $(SRC)/ixturbo.c $(SRC)/find.c

ixturbodrv.x: $(OBJ)/ixturbodrv.elf
	python3 $(ELF2X68K) -o $@ $<

$(OBJ)/ixturbodrv.elf: $(RESIDENT) $(TRANSIENT)
	$(CC) -m68000 -nostartfiles -nostdlib -Wl,-e,ix_start -Wl,-Map,$(OBJ)/ixturbodrv.map -o $@ $^ -lx68kdos -lc -lgcc

$(OBJ)/%.o: $(SRC)/%.c $(HEADERS) | $(OBJ)
	$(CC) $(DRV_CFLAGS) -c -o $@ $<

$(OBJ)/%.o: $(SRC)/%.S | $(OBJ)
	$(CC) -m68000 -c -o $@ $<

$(OBJ):
	mkdir -p $@

clean:
	-rm -rf $(OBJ) ixturbo.x ixturbodrv.x

.PHONY: all clean
