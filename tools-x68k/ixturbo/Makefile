# tools-x68k/ixturbo/Makefile — ixturbo.x（Issue #20）のビルド
# 標準スタートアップをリンクする（tools-x68k/hostfile と同じ構成）。

CROSS  = m68k-xelf-
CC     = $(CROSS)gcc
CFLAGS = -m68000 -O2 -Wall -Wextra

ELF2X68K = /opt/homebrew/opt/elf2x68k/bin/elf2x68k.py

all: ixturbo.x

ixturbo.x: ixturbo.elf
	python3 $(ELF2X68K) -o $@ $<

ixturbo.elf: ixturbo.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	-rm -f ixturbo.elf ixturbo.x

.PHONY: all clean
