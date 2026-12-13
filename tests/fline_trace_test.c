/*
 * DIAG FLINE（mcp/fline_trace.c）の単体テスト。
 *
 *   - 除外リストの解析（fline_trace_parse_exclude）
 *   - 実 CPU（MC68000、RAM だけのバス）で F-line 命令を実行し、Line-F フックの中で整形した
 *     1 行が、呼び出し時の op・PC・SR・レジスタ・SP（SSP/USP）・ARG を示すこと
 *   - peek が無いときに ARG が "??" になること
 *   - fline_trace_hook が s_app.trace_fline と除外リストに従って pal_log へ出すこと
 *     （stderr を一時ファイルへ付け替えて捕まえる）
 */
#include "app_internal.h"
#include "mc68000/cpu.h"
#include "mc68000/debug.h"
#include "mcp/fline_trace.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

x68k_app_t s_app;

/* ---- RAM だけのバス ---------------------------------------------------- */

#define RAM_SIZE  0x10000u
#define SSP_INIT  0x8000u
#define USP_INIT  0x7000u
#define RESET_PC  0x400u
#define HANDLER   0x3000u
#define VEC_FLINE 11
#define BRA_SELF  0x60FE

static uint8_t s_ram[RAM_SIZE];

static bool rb(void *c, uint32_t a, uint8_t *v) {
    (void)c;
    if (a >= RAM_SIZE)
        return false;
    *v = s_ram[a];
    return true;
}
static bool rw(void *c, uint32_t a, uint16_t *v) {
    (void)c;
    if (a + 2 > RAM_SIZE)
        return false;
    *v = (uint16_t)(s_ram[a] << 8 | s_ram[a + 1]);
    return true;
}
static bool rl(void *c, uint32_t a, uint32_t *v) {
    (void)c;
    if (a + 4 > RAM_SIZE)
        return false;
    *v = (uint32_t)s_ram[a] << 24 | (uint32_t)s_ram[a + 1] << 16 | (uint32_t)s_ram[a + 2] << 8 |
         s_ram[a + 3];
    return true;
}
static bool wb(void *c, uint32_t a, uint8_t v) {
    (void)c;
    if (a >= RAM_SIZE)
        return false;
    s_ram[a] = v;
    return true;
}
static bool ww(void *c, uint32_t a, uint16_t v) {
    (void)c;
    if (a + 2 > RAM_SIZE)
        return false;
    s_ram[a] = (uint8_t)(v >> 8);
    s_ram[a + 1] = (uint8_t)v;
    return true;
}
static bool wl(void *c, uint32_t a, uint32_t v) {
    return ww(c, a, (uint16_t)(v >> 16)) && ww(c, a + 2, (uint16_t)v);
}

static uint8_t peek8(void *c, uint32_t a) {
    (void)c;
    return a < RAM_SIZE ? s_ram[a] : 0xFF;
}
static uint16_t peek16(void *c, uint32_t a) {
    return (uint16_t)(peek8(c, a) << 8 | peek8(c, a + 1));
}
static uint32_t peek32(void *c, uint32_t a) {
    return (uint32_t)peek16(c, a) << 16 | peek16(c, a + 2);
}

/* 命令語列を RESET_PC から置く。ベクタ 11 のハンドラは BRA.S *。 */
static mc68k_state_t *make_cpu(const uint16_t *words, size_t n, int with_peek) {
    memset(s_ram, 0, sizeof(s_ram));
    wl(NULL, 0, SSP_INIT);
    wl(NULL, 4, RESET_PC);
    wl(NULL, VEC_FLINE * 4, HANDLER);
    ww(NULL, HANDLER, BRA_SELF);
    for (size_t i = 0; i < n; i++)
        ww(NULL, RESET_PC + (uint32_t)i * 2, words[i]);
    mc68k_bus_t bus = {.read_byte = rb,
                       .read_word = rw,
                       .read_long = rl,
                       .write_byte = wb,
                       .write_word = ww,
                       .write_long = wl};
    mc68k_state_t *cpu = mc68k_create(&bus);
    assert(cpu != NULL);
    if (with_peek)
        mc68k_set_peek_hooks(cpu, peek8, peek16, peek32, NULL);
    mc68k_reset(cpu);
    return cpu;
}

/* 命令を 1 つずつ実行し、ハンドラへ入ったら止める。 */
static void run_until_handler(mc68k_state_t *cpu, int max_steps) {
    for (int i = 0; i < max_steps; i++) {
        mc68k_regs_t r;
        mc68k_get_regs(cpu, &r);
        if (r.pc == HANDLER)
            return;
        mc68k_execute(cpu, 1);
    }
    assert(!"ハンドラに到達しなかった");
}

/* ---- フックの中で整形した行を捕まえる ---------------------------------- */

static char s_line[FLINE_TRACE_LINE_SIZE];
static int s_calls;

static void capture_hook(mc68k_state_t *cpu, uint32_t pc, uint16_t opword, void *ctx) {
    (void)ctx;
    s_calls++;
    fline_trace_format(s_line, sizeof(s_line), cpu, pc, opword);
}

/* ---- テスト ------------------------------------------------------------ */

static void test_parse_exclude(void) {
    uint16_t v[FLINE_EXCLUDE_MAX];
    assert(fline_trace_parse_exclude("FFFF", v) == 1 && v[0] == 0xFFFF);
    assert(fline_trace_parse_exclude("ff09,FE00", v) == 2 && v[0] == 0xFF09 && v[1] == 0xFE00);
    assert(fline_trace_parse_exclude("0001,0002,0003,0004,0005,0006,0007,0008", v) == 8);
    assert(v[7] == 0x0008);

    assert(fline_trace_parse_exclude("", v) < 0);           /* 空 */
    assert(fline_trace_parse_exclude("FFFF,", v) < 0);      /* 空要素 */
    assert(fline_trace_parse_exclude(",FFFF", v) < 0);      /* 空要素 */
    assert(fline_trace_parse_exclude("FFFF,,FF09", v) < 0); /* 空要素 */
    assert(fline_trace_parse_exclude("FFF", v) < 0);        /* 3 桁 */
    assert(fline_trace_parse_exclude("FFFFF", v) < 0);      /* 5 桁 */
    assert(fline_trace_parse_exclude("FFFG", v) < 0);       /* 16 進以外 */
    assert(fline_trace_parse_exclude("0001,0002,0003,0004,0005,0006,0007,0008,0009", v) <
           0); /* 9 個 */
    printf("test_parse_exclude: OK\n");
}

/* スーパーバイザ: SP = SSP、ARG = SSP 先頭 16 バイト。SR の N は MOVE.L #$CAFEBABE で立つ。 */
static void test_format_supervisor(void) {
    static const uint16_t prog[] = {
        0x203C, 0x1234, 0x5678, /* MOVE.L #$12345678,D0 */
        0x223C, 0xCAFE, 0xBABE, /* MOVE.L #$CAFEBABE,D1 */
        0x207C, 0x0000, 0x0A00, /* MOVEA.L #$A00,A0 */
        0x227C, 0x0000, 0x0B00, /* MOVEA.L #$B00,A1 */
        0xFF09,                 /* DOS _PRINT 相当 */
    };
    mc68k_state_t *cpu = make_cpu(prog, sizeof(prog) / sizeof(prog[0]), 1);
    for (uint32_t i = 0; i < FLINE_ARG_BYTES; i++)
        s_ram[SSP_INIT + i] = (uint8_t)(0x10 + i);
    s_calls = 0;
    mc68k_set_linef_hook(cpu, capture_hook, NULL);
    run_until_handler(cpu, 8);

    assert(s_calls == 1);
    assert(strcmp(s_line, "TRACE FLINE op=FF09 PC=00000418 SR=2708 D0=12345678 D1=CAFEBABE "
                          "A0=00000A00 A1=00000B00 SP=00008000 "
                          "ARG=10111213 14151617 18191A1B 1C1D1E1F") == 0);
    mc68k_destroy(cpu);
    printf("test_format_supervisor: OK\n");
}

/* ユーザー: SP = USP。 */
static void test_format_user(void) {
    static const uint16_t prog[] = {
        0x207C, 0x0000, 0x7000, /* MOVEA.L #USP_INIT,A0 */
        0x4E60,                 /* MOVE A0,USP */
        0x46FC, 0x0000,         /* MOVE #$0000,SR（ユーザーへ） */
        0xFFFF,                 /* _CHANGE_PR 相当 */
    };
    mc68k_state_t *cpu = make_cpu(prog, sizeof(prog) / sizeof(prog[0]), 1);
    for (uint32_t i = 0; i < FLINE_ARG_BYTES; i++)
        s_ram[USP_INIT + i] = (uint8_t)(0xA0 + i);
    s_calls = 0;
    mc68k_set_linef_hook(cpu, capture_hook, NULL);
    run_until_handler(cpu, 8);

    assert(s_calls == 1);
    assert(strstr(s_line, "op=FFFF PC=0000040C SR=0000 ") != NULL);
    assert(strstr(s_line, " SP=00007000 ARG=A0A1A2A3 A4A5A6A7 A8A9AAAB ACADAEAF") != NULL);
    mc68k_destroy(cpu);
    printf("test_format_user: OK\n");
}

/* peek が無いと ARG は読めない。 */
static void test_format_no_peek(void) {
    static const uint16_t prog[] = {0xFF09};
    mc68k_state_t *cpu = make_cpu(prog, 1, 0);
    s_calls = 0;
    mc68k_set_linef_hook(cpu, capture_hook, NULL);
    run_until_handler(cpu, 4);

    assert(s_calls == 1);
    assert(strstr(s_line, " ARG=???????? ???????? ???????? ????????") != NULL);
    mc68k_destroy(cpu);
    printf("test_format_no_peek: OK\n");
}

/* fline_trace_hook の出力を、stderr を一時ファイルへ付け替えて数える。 */
static int count_hook_lines(mc68k_state_t *cpu, uint32_t pc, uint16_t opword) {
    FILE *tmp = tmpfile();
    assert(tmp != NULL);
    fflush(stderr);
    const int saved = dup(fileno(stderr));
    assert(saved >= 0);
    assert(dup2(fileno(tmp), fileno(stderr)) >= 0);
    fline_trace_hook(cpu, pc, opword, NULL);
    fflush(stderr);
    assert(dup2(saved, fileno(stderr)) >= 0);
    close(saved);

    rewind(tmp);
    char buf[FLINE_TRACE_LINE_SIZE * 2];
    int lines = 0;
    while (fgets(buf, sizeof(buf), tmp) != NULL) {
        assert(strncmp(buf, "TRACE FLINE op=", 15) == 0);
        lines++;
    }
    fclose(tmp);
    return lines;
}

static void test_hook_gate(void) {
    static const uint16_t prog[] = {0x4E71};
    mc68k_state_t *cpu = make_cpu(prog, 1, 1);

    s_app.trace_fline = 0;
    s_app.fline_exclude_count = 0;
    assert(count_hook_lines(cpu, RESET_PC, 0xFF09) == 0);

    s_app.trace_fline = 1;
    assert(count_hook_lines(cpu, RESET_PC, 0xFF09) == 1);

    s_app.fline_exclude[0] = 0xFFFF;
    s_app.fline_exclude[1] = 0xFF09;
    s_app.fline_exclude_count = 2;
    assert(count_hook_lines(cpu, RESET_PC, 0xFF09) == 0);
    assert(count_hook_lines(cpu, RESET_PC, 0xFFFF) == 0);
    assert(count_hook_lines(cpu, RESET_PC, 0xFF1B) == 1);

    s_app.trace_fline = 0;
    s_app.fline_exclude_count = 0;
    mc68k_destroy(cpu);
    printf("test_hook_gate: OK\n");
}

int main(void) {
    test_parse_exclude();
    test_format_supervisor();
    test_format_user();
    test_format_no_peek();
    test_hook_gate();
    printf("fline_trace_test: 全テストOK\n");
    return 0;
}
