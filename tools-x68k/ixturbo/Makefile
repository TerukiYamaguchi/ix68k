# tools-x68k/ixturbo/Makefile — ixturbo.x と ixturbodrv.x（Issue #20）のビルド
# ixturbo.x は標準スタートアップをリンクする（tools-x68k/hostfile と同じ構成）。
# ixturbodrv.x は標準ライブラリなし。常駐部を先頭に置くので、リンク順を変えないこと。

CROSS  = m68k-xelf-
CC     = $(CROSS)gcc
CFLAGS = -m68000 -O2 -Wall -Wextra

ELF2X68K = /opt/homebrew/opt/elf2x68k/bin/elf2x68k.py

DRV_CFLAGS = -m68000 -Os -Wall -Wextra -ffreestanding -fno-builtin \
             -fno-tree-loop-distribute-patterns
RESIDENT = head.o resident.o match.o resident_end.o
TRANSIENT = start.o drvmain.o conf.o find.o
HEADERS = conf.h fold.h drv.h find.h

all: ixturbo.x ixturbodrv.x

ixturbo.x: ixturbo.elf
	python3 $(ELF2X68K) -o $@ $<

# ixturbo.x は常駐部を持たないので、常駐の長さをビルドした常駐版から取る
resident_len.h: ixturbodrv.elf
	$(CROSS)nm $< | awk '$$3 == "ix_resident_end" { print "#define IX_RESIDENT_LENGTH 0x" $$1 "u" }' > $@
	grep -q IX_RESIDENT_LENGTH $@

ixturbo.elf: ixturbo.c find.c resident_len.h $(HEADERS)
	$(CC) $(CFLAGS) -o $@ ixturbo.c find.c

ixturbodrv.x: ixturbodrv.elf
	python3 $(ELF2X68K) -o $@ $<

ixturbodrv.elf: $(RESIDENT) $(TRANSIENT)
	$(CC) -m68000 -nostartfiles -nostdlib -Wl,-e,ix_start -Wl,-Map,ixturbodrv.map -o $@ $^ -lx68kdos -lc -lgcc

%.o: %.c $(HEADERS)
	$(CC) $(DRV_CFLAGS) -c $<

%.o: %.S
	$(CC) -m68000 -c $<

clean:
	-rm -f *.o *.elf ixturbodrv.map resident_len.h ixturbo.x ixturbodrv.x

.PHONY: all clean
