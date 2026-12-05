#include "mcp/text_probe.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "mc68000/cpu.h"
#include "mc68000/debug.h"
#include "memory/bus.h"
#include "memory/memory.h"

#define RAM_SIZE 0x10000u
#define PC       0x1000u
#define SSP      0x8000u

static void put16(uint8_t *ram, uint32_t addr, uint16_t value) {
    ram[addr] = (uint8_t)(value >> 8);
    ram[addr + 1] = (uint8_t)value;
}
static void put32(uint8_t *ram, uint32_t addr, uint32_t value) {
    ram[addr] = (uint8_t)(value >> 24);
    ram[addr + 1] = (uint8_t)(value >> 16);
    ram[addr + 2] = (uint8_t)(value >> 8);
    ram[addr + 3] = (uint8_t)value;
}
static uint8_t peek8(void *ctx, uint32_t addr) { return ((uint8_t *)ctx)[addr & 0xFFFFu]; }
static uint16_t peek16(void *ctx, uint32_t addr) { return (uint16_t)((peek8(ctx, addr) << 8) | peek8(ctx, addr + 1)); }
static uint32_t peek32(void *ctx, uint32_t addr) { return ((uint32_t)peek16(ctx, addr) << 16) | peek16(ctx, addr + 2); }

static mc68k_state_t *make_cpu(uint8_t *ram) {
    mem_ctx_t *mem = mem_create();
    mem_region_t *region = calloc(1, sizeof(*region));
    assert(region);
    region->data = ram;
    region->size = RAM_SIZE;
    mem_add_region(mem, region);
    mc68k_bus_t bus = bus_make_hooks(mem);
    mc68k_state_t *cpu = mc68k_create(&bus);
    assert(cpu);
    mc68k_set_peek_hooks(cpu, peek8, peek16, peek32, ram);
    return cpu;
}

static void test_dreg_string_and_stack_char(void) {
    uint8_t ram[RAM_SIZE] = {0};
    put32(ram, 0, SSP);
    put32(ram, 4, PC);
    put16(ram, PC, 0x4E71); /* NOP */
    put16(ram, PC + 2, 0x4E71);
    memcpy(ram + 0x200, "text", 5);
    put32(ram, SSP, 0x00000041u);
    mc68k_state_t *cpu = make_cpu(ram);
    mc68k_reset(cpu);
    mc68k_set_dreg(cpu, 0, 0x200);
    const mcp_text_probe_def_t defs[] = {
        {.pc = PC, .source = "title", .probe = "puts", .encoding = "shift-jis",
         .action = MCP_TEXT_PROBE_EMIT_STRING, .value_source = MCP_TEXT_PROBE_DREG,
         .value_index = 0, .max_length = 32, .x = 1, .y = 2, .attr = 3},
        {.pc = PC + 2, .source = "kernel", .probe = "putc", .encoding = "raw",
         .action = MCP_TEXT_PROBE_EMIT_CHAR, .value_source = MCP_TEXT_PROBE_STACK,
         .value_width = 1, .x = MCP_TEXT_EVENT_UNSPECIFIED,
         .y = MCP_TEXT_EVENT_UNSPECIFIED, .attr = MCP_TEXT_EVENT_UNSPECIFIED},
    };
    mcp_text_events_reset();
    assert(mcp_text_probe_enable(cpu, defs, 2) == 0);
    mc68k_execute(cpu, 8);
    mcp_text_event_t event;
    uint8_t payload[32];
    assert(mcp_text_event_get(0, &event, payload, sizeof(payload)) == 0);
    assert(event.payload_len == 4 && memcmp(payload, "text", 4) == 0 && event.x == 1);
    assert(mcp_text_event_get(1, &event, payload, sizeof(payload)) == 0);
    assert(event.payload_len == 1 && payload[0] == 'A');
    mcp_text_probe_disable(cpu);
    assert(!mcp_text_probe_is_enabled());
    mc68k_destroy(cpu);
}

/* supervisor_only のプローブは、ユーザーモード中に同じPCを実行しても採取しない。 */
static void test_supervisor_only_filter(void) {
    uint8_t ram[RAM_SIZE] = {0};
    put32(ram, 0, SSP);
    put32(ram, 4, PC);
    put16(ram, PC, 0x46FC);     /* MOVE #0,SR（ユーザーモードへ） */
    put16(ram, PC + 2, 0x0000);
    put16(ram, PC + 4, 0x4E71); /* NOP: supervisor_only */
    put16(ram, PC + 6, 0x4E71); /* NOP: モードを問わない */
    put16(ram, PC + 8, 0x4E71);
    mc68k_state_t *cpu = make_cpu(ram);
    mc68k_reset(cpu);
    mc68k_set_dreg(cpu, 0, 0x41);
    const mcp_text_probe_def_t defs[] = {
        {.pc = PC + 4, .source = "kernel", .probe = "super", .encoding = "raw",
         .action = MCP_TEXT_PROBE_EMIT_CHAR, .value_source = MCP_TEXT_PROBE_DREG,
         .value_width = 1, .x = MCP_TEXT_EVENT_UNSPECIFIED, .y = MCP_TEXT_EVENT_UNSPECIFIED,
         .attr = MCP_TEXT_EVENT_UNSPECIFIED, .supervisor_only = 1},
        {.pc = PC + 6, .source = "user", .probe = "any", .encoding = "raw",
         .action = MCP_TEXT_PROBE_EMIT_CHAR, .value_source = MCP_TEXT_PROBE_DREG,
         .value_width = 1, .x = MCP_TEXT_EVENT_UNSPECIFIED, .y = MCP_TEXT_EVENT_UNSPECIFIED,
         .attr = MCP_TEXT_EVENT_UNSPECIFIED},
    };
    mcp_text_events_reset();
    assert(mcp_text_probe_enable(cpu, defs, 2) == 0);
    mc68k_execute(cpu, 40);
    mcp_text_event_t event;
    uint8_t payload[4];
    assert(mcp_text_event_get(0, &event, payload, sizeof(payload)) == 0);
    assert(event.payload_len == 1 && strcmp(event.probe, "any") == 0);
    assert(mcp_text_event_get(1, &event, payload, sizeof(payload)) != 0);
    mcp_text_probe_disable(cpu);

    /* スーパーバイザ実行中は採取する。 */
    mc68k_reset(cpu);
    mc68k_set_dreg(cpu, 0, 0x42);
    put16(ram, PC, 0x4E71);
    put16(ram, PC + 2, 0x4E71);
    mcp_text_events_reset();
    assert(mcp_text_probe_enable(cpu, defs, 2) == 0);
    mc68k_execute(cpu, 40);
    assert(mcp_text_event_get(0, &event, payload, sizeof(payload)) == 0);
    assert(strcmp(event.probe, "super") == 0 && payload[0] == 0x42);
    mcp_text_probe_disable(cpu);
    mc68k_destroy(cpu);
}

/* NetBSD の ttwrite 後の採取点と同じ形: 引数はスタック、長さは count-D0、条件は tp の t_oproc。 */
#define TP_ADDR   0x3000u
#define TP_OPROC  0x16Cu
#define Q_ADDR    (TP_ADDR + 0x68u)
#define PTSSTART  0x4000u
#define CP_ADDR   0x200u

static mcp_text_probe_def_t make_len_cond_def(unsigned max_length) {
    mcp_text_probe_def_t def = {
        .pc = PC, .source = "pty", .probe = "ttwrite", .encoding = "raw",
        .action = MCP_TEXT_PROBE_EMIT_STRING, .value_source = MCP_TEXT_PROBE_STACK,
        .stack_offset = 0, .max_length = max_length,
        .x = MCP_TEXT_EVENT_UNSPECIFIED, .y = MCP_TEXT_EVENT_UNSPECIFIED,
        .attr = MCP_TEXT_EVENT_UNSPECIFIED, .supervisor_only = 1,
        .has_len = 1, .len_a = {.source = MCP_TEXT_PROBE_STACK, .stack_offset = 4},
        .has_len_b = 1, .len_b = {.source = MCP_TEXT_PROBE_DREG, .index = 0},
        .has_cond = 1, .cond_ptr = {.source = MCP_TEXT_PROBE_STACK, .stack_offset = 8},
        .cond_offset = (int32_t)(TP_OPROC - 0x68u), .cond_value = PTSSTART,
    };
    return def;
}

/* 戻り番地の命令を実行する前の状態を作り、NOP を1つ実行して採取を走らせる。 */
static unsigned run_len_cond(uint32_t count, uint32_t d0, uint32_t oproc, unsigned max_length,
                             mcp_text_event_t *event, uint8_t *payload, size_t payload_cap,
                             uint32_t *miss) {
    uint8_t ram[RAM_SIZE] = {0};
    put32(ram, 0, SSP);
    put32(ram, 4, PC);
    put16(ram, PC, 0x4E71);
    put16(ram, PC + 2, 0x4E71);
    memcpy(ram + CP_ADDR, "abc\0defgh", 10);
    put32(ram, SSP, CP_ADDR);
    put32(ram, SSP + 4, count);
    put32(ram, SSP + 8, Q_ADDR);
    put32(ram, TP_ADDR + TP_OPROC, oproc);
    mc68k_state_t *cpu = make_cpu(ram);
    mc68k_reset(cpu);
    mc68k_set_dreg(cpu, 0, d0);
    mcp_text_probe_def_t def = make_len_cond_def(max_length);
    mcp_text_events_reset();
    assert(mcp_text_probe_enable(cpu, &def, 1) == 0);
    mc68k_execute(cpu, 8);
    unsigned events = mcp_text_events_status().count;
    if (events)
        assert(mcp_text_event_get(0, event, payload, payload_cap) == 0);
    mcp_text_probe_cond_stats(miss, NULL);
    mcp_text_probe_disable(cpu);
    mc68k_destroy(cpu);
    return events;
}

static void test_len_and_cond(void) {
    mcp_text_event_t event;
    uint8_t payload[32];
    uint32_t miss;

    /* count=10, 積めたのは 7 バイト（D0=3 が残り）。NUL を含めて読む。 */
    assert(run_len_cond(10, 3, PTSSTART, 32, &event, payload, sizeof(payload), &miss) == 1);
    assert(event.payload_len == 7 && event.flags == 0 && memcmp(payload, "abc\0def", 7) == 0);
    assert(miss == 0);

    /* t_oproc が ptsstart でなければ（ite など）何も出さず、miss を数える。 */
    assert(run_len_cond(10, 3, 0xA28C, 32, &event, payload, sizeof(payload), &miss) == 0);
    assert(miss == 1);

    /* 全部残った（長さ 0）・戻り値が count より大きい場合は何も出さない。 */
    assert(run_len_cond(10, 10, PTSSTART, 32, &event, payload, sizeof(payload), &miss) == 0);
    assert(run_len_cond(10, 11, PTSSTART, 32, &event, payload, sizeof(payload), &miss) == 0);

    /* 上限で切り詰める。 */
    assert(run_len_cond(10, 0, PTSSTART, 4, &event, payload, sizeof(payload), &miss) == 1);
    assert(event.payload_len == 4 && (event.flags & MCP_TEXT_EVENT_TRUNCATED));
}

/* LEN/IF の不正な定義は enable で拒否する。 */
static void test_len_cond_validation(void) {
    uint8_t ram[RAM_SIZE] = {0};
    put32(ram, 0, SSP);
    put32(ram, 4, PC);
    mc68k_state_t *cpu = make_cpu(ram);
    mc68k_reset(cpu);

    mcp_text_probe_def_t def = make_len_cond_def(32);
    assert(mcp_text_probe_enable(cpu, &def, 1) == 0);
    mcp_text_probe_disable(cpu);

    def = make_len_cond_def(32);
    def.supervisor_only = 0; /* IF には SUPER が必須 */
    assert(mcp_text_probe_enable(cpu, &def, 1) != 0);

    def = make_len_cond_def(32);
    def.action = MCP_TEXT_PROBE_EMIT_CHAR; /* LEN は STRING 専用 */
    def.value_width = 1;
    assert(mcp_text_probe_enable(cpu, &def, 1) != 0);

    def = make_len_cond_def(32);
    def.len_a.source = MCP_TEXT_PROBE_DREG;
    def.len_a.index = 8;
    assert(mcp_text_probe_enable(cpu, &def, 1) != 0);

    def = make_len_cond_def(32);
    def.cond_ptr.source = MCP_TEXT_PROBE_AREG;
    def.cond_ptr.index = 9;
    assert(mcp_text_probe_enable(cpu, &def, 1) != 0);
    assert(!mcp_text_probe_is_enabled());
    mc68k_destroy(cpu);
}

int main(void) {
    test_dreg_string_and_stack_char();
    test_supervisor_only_filter();
    test_len_and_cond();
    test_len_cond_validation();
}
