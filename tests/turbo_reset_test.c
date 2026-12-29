/*
 * 起動時の最速（turbo_boot）が、共通のリセット処理（app_reset_machine_ram）で立ち直ること。
 * runtime.c は実物を使い、それが呼ぶホスト側の関数だけを置き換える。
 */

#include "app_internal.h"
#include "mc68000/cpu.h"
#include "mcp/debugger.h"
#include "mcp/fline_trace.h"
#include "mcp/perf.h"
#include "mcp/text_event.h"
#include "peripheral/turbo.h"
#include "platform/platform.h"
#include "render/renderer.h"

#include <assert.h>
#include <stdio.h>

x68k_app_t s_app;

static int s_trace_calls;
static uint16_t s_trace_opword;
void fline_trace_hook(mc68k_state_t *cpu, uint32_t pc, uint16_t opword, void *ctx) {
    (void)cpu;
    (void)pc;
    (void)ctx;
    s_trace_calls++;
    s_trace_opword = opword;
}
void dbg_continue(void) {}
void iocs_key_wait_reset(void) {}
void iocs_key_wait_linef(x68k_bus_t *bus, uint16_t opword) {
    (void)bus;
    (void)opword;
}
void mcp_perf_reset(void) {}
void mcp_text_events_reset(void) {}
void pal_audio_reset(void) {}
uint64_t pal_get_ticks_us(void) { return 0; }
void pal_key_inject_ascii(uint8_t c) { (void)c; }
void pal_log(const char *fmt, ...) { (void)fmt; }
int pal_nmi_requested(void) { return 0; }
int pal_power_switch_off_requested(void) { return 0; }
void x68k_compose_line(x68k_bus_t *bus, uint32_t *out_rgba, int width, int height, int y) {
    (void)bus;
    (void)out_rgba;
    (void)width;
    (void)height;
    (void)y;
}

#define CODE_ADDR   0x1000u
#define INITIAL_SSP 0x2000u

/* CPU に 1 命令の Line-F を実行させ、登録したフックを通す */
static void execute_linef(x68k_bus_t *bus, mc68k_state_t *cpu, uint16_t opword) {
    x68k_bus_write32(bus, 0, INITIAL_SSP);
    x68k_bus_write32(bus, 4, CODE_ADDR);
    x68k_bus_write_byte(bus, CODE_ADDR, (uint8_t)(opword >> 8));
    x68k_bus_write_byte(bus, CODE_ADDR + 1u, (uint8_t)opword);
    mc68k_reset(cpu);
    int before = s_trace_calls;
    mc68k_execute(cpu, 1);
    assert(s_trace_calls == before + 1 && s_trace_opword == opword); /* DIAG FLINE にも届く */
}

/* 起動の完了。行入力（DOS _GETS）以外の DOS コールでは最速のままで、_GETS で終わる */
static void finish_boot(x68k_bus_t *bus, mc68k_state_t *cpu, int enabled) {
    execute_linef(bus, cpu, 0xFF09u); /* _PRINT */
    execute_linef(bus, cpu, 0xFF07u); /* _INKEY */
    assert(x68k_bus_turbo_active(bus) == enabled);
    execute_linef(bus, cpu, 0xFF0Au); /* _GETS */
    assert(!x68k_bus_turbo_active(bus));
}

int main(void) {
    x68k_bus_t *bus = x68k_bus_create();
    assert(bus);
    mc68k_bus_t hooks = x68k_bus_get_hooks(bus);
    mc68k_state_t *cpu = mc68k_create(&hooks);
    assert(cpu);
    mc68k_set_linef_hook(cpu, app_linef_hook, bus);

    for (int enabled = 0; enabled <= 1; enabled++) {
        x68k_bus_set_turbo_boot(bus, enabled);

        app_reset_machine(bus);
        assert(x68k_bus_turbo_active(bus) == enabled);
        finish_boot(bus, cpu, enabled);

        app_reset_machine(bus); /* RESET */
        assert(x68k_bus_turbo_active(bus) == enabled);
        finish_boot(bus, cpu, enabled);

        app_reset_machine(bus); /* RESET FD0 */
        app_force_fd0_boot_begin(bus);
        assert(x68k_bus_turbo_active(bus) == enabled);
        app_force_fd0_boot_cancel(bus);
        finish_boot(bus, cpu, enabled);
    }

    /* 最速のまま設定を無効にしてリセットすると、設定値が写って実時間になる */
    x68k_bus_set_turbo_boot(bus, 1);
    app_reset_machine(bus);
    assert(x68k_bus_turbo_active(bus));
    x68k_bus_set_turbo_boot(bus, 0);
    app_reset_machine(bus);
    assert(!x68k_bus_turbo_active(bus));

    /* ほかの最速の指定（SPEED MAX、常駐の要求）があれば、_GETS の後も最速のまま */
    x68k_bus_set_turbo_boot(bus, 1);
    app_reset_machine(bus);
    x68k_bus_set_turbo_host(bus, 1);
    x68k_bus_write_byte(bus, TURBO_BASE + TURBO_REG_REQUEST, 1);
    execute_linef(bus, cpu, 0xFF0Au);
    x68k_bus_set_turbo_host(bus, 0);
    assert(x68k_bus_turbo_active(bus));
    x68k_bus_write_byte(bus, TURBO_BASE + TURBO_REG_REQUEST, 0);
    assert(!x68k_bus_turbo_active(bus));

    mc68k_destroy(cpu);
    x68k_bus_destroy(bus);
    printf("turbo_reset_test: OK\n");
    return 0;
}
