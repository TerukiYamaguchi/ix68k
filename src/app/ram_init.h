#pragma once

/*
 * メインRAMの初期化（Issue #12）。試験用に、リセット・起動のときにメインRAMを
 * ゼロまたは乱数で埋める。実機の電源投入時のRAM内容を再現するものではない。
 *
 * ここはバッファと値だけを扱う純粋な処理で、バス・ログ・時刻には触れない。
 * 実際に埋める・ログを出すのは app/runtime.c と main.c。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    X68K_RAM_INIT_OFF,    /* 埋めない（既定。実機のソフトリセットと同じくRAMが残る） */
    X68K_RAM_INIT_ZERO,   /* ゼロで埋める */
    X68K_RAM_INIT_RANDOM, /* SplitMix64 の乱数で埋める */
} x68k_ram_init_mode_t;

/* 乱数の生成方式と書き込み順の識別子。方式や書き込み順を変えたら版を上げる。 */
#define X68K_RAM_INIT_ALGO "splitmix64/1"

/* 初期化の指定。seed_specified が偽なら、random のときに埋めるたび新しいシードを作る。 */
typedef struct {
    x68k_ram_init_mode_t mode;
    bool seed_specified;
    uint64_t seed;
} x68k_ram_init_t;

/* "off" | "zero" | "random" を解釈する。大文字小文字は区別しない（MCP は大文字で送る）。
 * 不正なら 0。 */
int x68k_ram_init_parse_mode(const char *text, x68k_ram_init_mode_t *out);

/* シードを解釈する。10進数か 0x 付きの16進数（64bit 符号なし）。符号・空白・範囲外・
 * 余分な文字は不正で 0。 */
int x68k_ram_init_parse_seed(const char *text, uint64_t *out);

/* モードの表示名（"off" / "zero" / "random"）。 */
const char *x68k_ram_init_mode_name(x68k_ram_init_mode_t mode);

/* SplitMix64 の1ステップ。*state を進め、出力を返す。 */
uint64_t x68k_ram_init_splitmix64_next(uint64_t *state);

/* ホスト由来の値（時刻・プロセスIDなど）を混ぜてシードを作る。 */
uint64_t x68k_ram_init_make_seed(uint64_t entropy);

/* buf を mode に従って埋める。random は seed から SplitMix64 の出力を上位バイトから順に
 * 8バイトずつ書く（68000 と同じビッグエンディアン）。off なら何もしない。 */
void x68k_ram_init_fill(uint8_t *buf, size_t size, x68k_ram_init_mode_t mode, uint64_t seed);
