#pragma once
/*
 * fline_trace.h — DIAG FLINE（F-line 呼び出しを CPU を止めずにログへ記録する診断）
 *
 * main.c が fline_trace_hook を mc68k_set_linef_hook() で常時登録し、
 * mcp/commands.c（DIAG FLINE）が s_app.trace_fline と除外リストを設定する。
 * 有効な間、Line-F 例外（ベクタ 11）のたびに次の 1 行を pal_log() へ出す:
 *   TRACE FLINE op=FF09 PC=0002F804 SR=2000 D0=... D1=... A0=... A1=... SP=... ARG=...
 */
#include "mc68000/cpu_types.h"
#include <stddef.h>
#include <stdint.h>

/* DIAG FLINE ON EXCLUDE= で指定できる命令語の最大個数。 */
#define FLINE_EXCLUDE_MAX 8

/* ARG に出すスタック先頭のバイト数。 */
#define FLINE_ARG_BYTES 16

/* 1 行（改行・終端を除く）の最大長に余裕を持たせた受け皿の大きさ。 */
#define FLINE_TRACE_LINE_SIZE 192

/*
 * "EXCLUDE=XXXX[,XXXX...]" の値の部分（"XXXX[,XXXX...]"）を検証して out へ取り出す。
 * 各要素は ASCII の 16 進 4 桁。空要素・桁数違い・16 進以外・FLINE_EXCLUDE_MAX 超は失敗。
 * 成功で個数（1 以上）、失敗で -1。失敗時の out の内容は未定義。
 */
int fline_trace_parse_exclude(const char *list, uint16_t out[FLINE_EXCLUDE_MAX]);

/*
 * 現在の CPU 状態から 1 行を buf へ書く（改行なし）。pc・opword はフックの引数。
 * SR・レジスタ・SP は呼び出し時の値（フックは SR を切り替える前に呼ばれる）。
 * ARG は SP から FLINE_ARG_BYTES バイトを非侵襲 peek で読み、読めないバイトは "??"。
 * 戻り値は書いた長さ（buf が足りなければ切り詰める）。
 */
int fline_trace_format(char *buf, size_t size, mc68k_state_t *cpu, uint32_t pc,
                       uint16_t opword);

/* mc68k_set_linef_hook() に登録するフック。s_app.trace_fline が 0 なら何もしない。 */
void fline_trace_hook(mc68k_state_t *cpu, uint32_t pc, uint16_t opword, void *ctx);
