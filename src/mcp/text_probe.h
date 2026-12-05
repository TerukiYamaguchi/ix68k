#pragma once

#include <stddef.h>
#include <stdint.h>

#include "mc68000/cpu_types.h"
#include "mcp/text_event.h"

typedef enum {
    MCP_TEXT_PROBE_DREG,
    MCP_TEXT_PROBE_AREG,
    MCP_TEXT_PROBE_STACK,
} mcp_text_probe_value_source_t;

typedef enum {
    MCP_TEXT_PROBE_EMIT_STRING,
    MCP_TEXT_PROBE_EMIT_CHAR,
    MCP_TEXT_PROBE_SET_CURSOR,
} mcp_text_probe_action_t;

/* 値の取り出し元（Dn / An / スタック A7+offset の32bit値）。 */
typedef struct {
    mcp_text_probe_value_source_t source;
    uint8_t index; /* Dn/An番号。STACKでは未使用 */
    int32_t stack_offset;
} mcp_text_probe_operand_t;

/* Pythonプロファイル側で検証・解決した後にだけ渡す低レベル定義。 */
typedef struct {
    uint32_t pc;
    const char *source;
    const char *probe;
    const char *encoding;
    mcp_text_probe_action_t action;
    mcp_text_probe_value_source_t value_source;
    uint8_t value_index; /* Dn/An番号。STACKでは未使用 */
    int32_t stack_offset;
    uint8_t value_width; /* CHARは1/2/4、STRINGのポインタは4 */
    uint32_t max_length; /* STRINGの必須上限 */
    int32_t x, y, attr;  /* 未指定はMCP_TEXT_EVENT_UNSPECIFIED */
    int supervisor_only; /* 非0ならSR.S=1のヒットだけ採取（同じ論理アドレスを実行するユーザープロセスの誤発火を除く）
                          */
    /* STRING の長さ指定。has_len なら NUL 終端ではなく len_a [- len_b] バイトを読む
     * （符号付き32bitで計算し、0以下なら何も出さない。max_length で切り詰める）。 */
    int has_len;
    mcp_text_probe_operand_t len_a;
    int has_len_b;
    mcp_text_probe_operand_t len_b;
    /* 採取条件 [cond_ptr + cond_offset] (32bit) == cond_value。偽・読出し失敗なら何も出さない。
     * has_cond には supervisor_only が必須。 */
    int has_cond;
    mcp_text_probe_operand_t cond_ptr;
    int32_t cond_offset;
    uint32_t cond_value;
} mcp_text_probe_def_t;

int mcp_text_probe_enable(mc68k_state_t *cpu, const mcp_text_probe_def_t *defs, size_t count);
void mcp_text_probe_disable(mc68k_state_t *cpu);
int mcp_text_probe_is_enabled(void);
/* 条件が偽だった回数と、条件を読めなかった回数（enable 時に 0 へ戻る）。 */
void mcp_text_probe_cond_stats(uint32_t *miss, uint32_t *err);
