/*
 * fline_trace.c — DIAG FLINE の除外リストの解析・1 行の整形・フック本体
 * （仕様は fline_trace.h）
 */
#include "mcp/fline_trace.h"
#include "app_internal.h"
#include "mc68000/cpu.h"
#include "mc68000/debug.h"
#include "platform/platform.h"
#include <stdio.h>

/* 除外リストの 1 要素の桁数（16 ビットの命令語）。 */
#define FLINE_EXCLUDE_DIGITS 4

/* ARG を 4 バイトごとに空白で区切る。 */
#define FLINE_ARG_GROUP 4

static int hex_digit_value(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

int fline_trace_parse_exclude(const char *list, uint16_t out[FLINE_EXCLUDE_MAX]) {
    int count = 0;
    const char *p = list;
    for (;;) {
        if (count >= FLINE_EXCLUDE_MAX)
            return -1;
        uint16_t v = 0;
        for (int i = 0; i < FLINE_EXCLUDE_DIGITS; i++) {
            const int d = hex_digit_value(p[i]);
            if (d < 0)
                return -1; /* 空要素・短すぎる要素・16 進以外 */
            v = (uint16_t)(v << 4 | (uint16_t)d);
        }
        p += FLINE_EXCLUDE_DIGITS;
        out[count++] = v;
        if (*p == '\0')
            return count;
        if (*p != ',')
            return -1; /* 5 桁以上・区切り以外の文字 */
        p++;
    }
}

int fline_trace_format(char *buf, size_t size, mc68k_state_t *cpu, uint32_t pc,
                       uint16_t opword) {
    mc68k_regs_t r;
    mc68k_get_regs(cpu, &r);

    char arg[FLINE_ARG_BYTES * 3];
    size_t pos = 0;
    for (uint32_t i = 0; i < FLINE_ARG_BYTES; i++) {
        uint8_t b;
        const int ok = mc68k_debug_read_bytes(cpu, r.a[7] + i, &b, 1) == 0;
        if (i > 0 && i % FLINE_ARG_GROUP == 0)
            arg[pos++] = ' ';
        if (ok)
            pos += (size_t)snprintf(arg + pos, sizeof(arg) - pos, "%02X", b);
        else
            pos += (size_t)snprintf(arg + pos, sizeof(arg) - pos, "??");
    }

    const int n =
        snprintf(buf, size,
                 "TRACE FLINE op=%04X PC=%08X SR=%04X D0=%08X D1=%08X A0=%08X A1=%08X "
                 "SP=%08X ARG=%s",
                 opword, pc, r.sr, r.d[0], r.d[1], r.a[0], r.a[1], r.a[7], arg);
    if (n < 0)
        return 0;
    return (size_t)n < size ? n : (int)(size - 1);
}

static int fline_excluded(uint16_t opword) {
    for (int i = 0; i < s_app.fline_exclude_count; i++) {
        if (s_app.fline_exclude[i] == opword)
            return 1;
    }
    return 0;
}

void fline_trace_hook(mc68k_state_t *cpu, uint32_t pc, uint16_t opword, void *ctx) {
    (void)ctx;
    if (!s_app.trace_fline || fline_excluded(opword))
        return;
    char line[FLINE_TRACE_LINE_SIZE];
    fline_trace_format(line, sizeof(line), cpu, pc, opword);
    pal_log("%s\n", line);
}
