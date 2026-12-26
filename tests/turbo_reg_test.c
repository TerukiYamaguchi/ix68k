/* 実行速度レジスタ $EA2000-$EA200F（Issue #20）。 */
#include "bus/snapshot.h"
#include "bus/x68k_bus.h"
#include "mc68000/cpu.h"
#include "mc68000/debug.h"
#include "peripheral/turbo.h"
#include <assert.h>
#include <stdio.h>

#define REG(off)    (TURBO_BASE + (off))
#define INITIAL_SSP 0x00008000u
#define CODE_ADDR   0x00001000u
#define MOVE_TO_SR  0x46FCu /* move #imm,sr */

static x68k_bus_t *s_bus;
static mc68k_bus_t s_hooks;
static mc68k_state_t *s_cpu;

static uint8_t rd8(uint32_t addr) {
    uint8_t v = 0xAAu;
    assert(s_hooks.read_byte(s_hooks.ctx, addr, &v));
    return v;
}

static void wr8(uint32_t addr, uint8_t v) {
    assert(s_hooks.write_byte(s_hooks.ctx, addr, v));
}

static void setup(void) {
    s_bus = x68k_bus_create();
    assert(s_bus);
    s_hooks = x68k_bus_get_hooks(s_bus);
    s_cpu = mc68k_create(&s_hooks);
    assert(s_cpu);
    x68k_bus_set_cpu(s_bus, s_cpu);
}

static void teardown(void) {
    mc68k_destroy(s_cpu);
    x68k_bus_destroy(s_bus);
}

static void test_identity(void) {
    uint16_t word;
    uint32_t longword;
    /* 公開仕様の番地と値を直接照合する */
    assert(s_hooks.read_long(s_hooks.ctx, 0x00EA2000u, &longword) && longword == 0x54555242u);
    assert(s_hooks.read_word(s_hooks.ctx, 0x00EA2004u, &word) && word == 1u);
    assert(rd8(REG(TURBO_REG_MODE)) == TURBO_MODE_AUTO);
    assert(rd8(REG(TURBO_REG_REQUEST)) == 0 && rd8(REG(TURBO_REG_STATE)) == 0);
}

static void test_priority(void) {
    static const struct {
        uint8_t mode, request, host, active;
    } cases[] = {
        {TURBO_MODE_AUTO, 0, 0, 0}, {TURBO_MODE_AUTO, 1, 0, 1}, {TURBO_MODE_ON, 0, 0, 1},
        {TURBO_MODE_OFF, 1, 0, 0},  {TURBO_MODE_OFF, 0, 1, 1},  {TURBO_MODE_AUTO, 0, 1, 1},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        wr8(REG(TURBO_REG_MODE), cases[i].mode);
        wr8(REG(TURBO_REG_REQUEST), cases[i].request);
        x68k_bus_set_turbo_host(s_bus, cases[i].host);
        assert(x68k_bus_turbo_active(s_bus) == cases[i].active);
        assert(rd8(REG(TURBO_REG_STATE)) == cases[i].active);
    }
    x68k_bus_set_turbo_host(s_bus, 0);
}

static void test_writes(void) {
    uint32_t longword;
    assert(s_hooks.write_word(s_hooks.ctx, REG(TURBO_REG_MODE), 0x0201));
    assert(rd8(REG(TURBO_REG_MODE)) == TURBO_MODE_OFF && rd8(REG(TURBO_REG_REQUEST)) == 1);
    /* バイトごとに検証する */
    wr8(REG(TURBO_REG_REQUEST), 0);
    assert(s_hooks.write_word(s_hooks.ctx, REG(TURBO_REG_MODE), 0x0301));
    assert(rd8(REG(TURBO_REG_MODE)) == TURBO_MODE_OFF && rd8(REG(TURBO_REG_REQUEST)) == 1);
    assert(s_hooks.write_word(s_hooks.ctx, REG(TURBO_REG_MODE), 0x0102));
    assert(rd8(REG(TURBO_REG_MODE)) == TURBO_MODE_ON && rd8(REG(TURBO_REG_REQUEST)) == 1);
    /* 版からのロングは版・モード・要求。書き込みは版を変えずにモードと要求へ届く */
    assert(s_hooks.write_long(s_hooks.ctx, REG(TURBO_REG_VERSION), 0x12340200u));
    assert(s_hooks.read_long(s_hooks.ctx, REG(TURBO_REG_VERSION), &longword));
    assert(longword == 0x00010200u);
    /* 読み出し専用と予約は書き込み無視・読み出し 0 */
    assert(s_hooks.write_long(s_hooks.ctx, REG(TURBO_REG_ID), 0));
    assert(s_hooks.read_long(s_hooks.ctx, REG(TURBO_REG_ID), &longword) && longword == TURBO_ID);
    wr8(REG(TURBO_REG_STATE), 1);
    wr8(TURBO_END - 1u, 0xFFu);
    assert(rd8(REG(TURBO_REG_STATE)) == 0 && rd8(TURBO_END - 1u) == 0);
}

static void test_neighbors(void) {
    uint8_t v;
    assert(!s_hooks.read_byte(s_hooks.ctx, TURBO_BASE - 1u, &v));
    assert(!s_hooks.read_byte(s_hooks.ctx, TURBO_END, &v));
    assert(!s_hooks.write_byte(s_hooks.ctx, TURBO_END, 0));
}

static void test_reset_and_snapshot(void) {
    x68k_snapshot_status_t status;
    x68k_bus_guest_clock_set_paused(s_bus, 1); /* スナップショットは停止中に扱う */
    wr8(REG(TURBO_REG_MODE), TURBO_MODE_ON);
    wr8(REG(TURBO_REG_REQUEST), 1);
    x68k_bus_snapshot_t *snap = x68k_bus_snapshot_create(s_bus, &status);
    assert(snap);
    wr8(REG(TURBO_REG_MODE), TURBO_MODE_OFF);
    wr8(REG(TURBO_REG_REQUEST), 0);
    x68k_bus_set_turbo_host(s_bus, 1);
    x68k_bus_restore_plan_t *plan = x68k_bus_snapshot_prepare(s_bus, snap, &status);
    assert(plan);
    x68k_bus_snapshot_commit(s_bus, snap, plan);
    x68k_bus_snapshot_destroy(snap);
    x68k_bus_guest_clock_set_paused(s_bus, 0);
    assert(rd8(REG(TURBO_REG_MODE)) == TURBO_MODE_ON && rd8(REG(TURBO_REG_REQUEST)) == 1);
    assert(x68k_bus_turbo_host(s_bus) == 1); /* ホストの指定は現在値 */

    x68k_bus_reset_peripheral(s_bus);
    assert(rd8(REG(TURBO_REG_MODE)) == TURBO_MODE_AUTO && rd8(REG(TURBO_REG_REQUEST)) == 0);
    assert(x68k_bus_turbo_host(s_bus) == 1);
    x68k_bus_set_turbo_host(s_bus, 0);
}

/* ユーザーモードの書き込みはバスエラーになり、状態を変えない。 */
static void test_boot(void) {
    x68k_bus_reset_peripheral(s_bus);
    x68k_bus_arm_turbo_boot(s_bus); /* 既定は無効 */
    assert(rd8(REG(TURBO_REG_STATE)) == 0);
    x68k_bus_set_turbo_boot(s_bus, 1);
    assert(rd8(REG(TURBO_REG_STATE)) == 0); /* 次の起動かリセット操作から */
    x68k_bus_arm_turbo_boot(s_bus);
    assert(rd8(REG(TURBO_REG_STATE)) == 1);
    assert(rd8(REG(TURBO_REG_MODE)) == TURBO_MODE_AUTO);

    /* 要求、範囲外の値、SPEED、CPU の RESET 命令では残る */
    wr8(REG(TURBO_REG_REQUEST), 0);
    assert(rd8(REG(TURBO_REG_STATE)) == 1);
    wr8(REG(TURBO_REG_MODE), TURBO_MODE_OFF + 1u);
    assert(rd8(REG(TURBO_REG_STATE)) == 1);
    x68k_bus_set_turbo_host(s_bus, 1);
    x68k_bus_set_turbo_host(s_bus, 0);
    assert(rd8(REG(TURBO_REG_STATE)) == 1);
    x68k_bus_reset_peripheral(s_bus);
    assert(rd8(REG(TURBO_REG_STATE)) == 1);

    /* モードの同値書き戻しでも終わる */
    wr8(REG(TURBO_REG_MODE), TURBO_MODE_AUTO);
    assert(rd8(REG(TURBO_REG_STATE)) == 0);
    x68k_bus_reset_peripheral(s_bus); /* CPU の RESET 命令では立ち直らない */
    assert(rd8(REG(TURBO_REG_STATE)) == 0);
    /* 起動の完了でも終わる */
    x68k_bus_arm_turbo_boot(s_bus);
    x68k_bus_end_turbo_boot(s_bus);
    assert(rd8(REG(TURBO_REG_STATE)) == 0);
    /* ワードでも終わる */
    x68k_bus_arm_turbo_boot(s_bus);
    x68k_bus_write16(s_bus, REG(TURBO_REG_MODE), 0);
    assert(rd8(REG(TURBO_REG_STATE)) == 0);
    /* ロングの一部として届くモードでも終わる */
    x68k_bus_arm_turbo_boot(s_bus);
    x68k_bus_write32(s_bus, REG(TURBO_REG_VERSION), 0x00010000u);
    assert(rd8(REG(TURBO_REG_STATE)) == 0);

    /* 保護違反の書き込みでは残る */
    x68k_bus_arm_turbo_boot(s_bus);
    x68k_bus_set_super_protect(s_bus, 1);
    assert(!mc68k_is_supervisor(s_cpu));
    assert(!s_hooks.write_byte(s_hooks.ctx, REG(TURBO_REG_MODE), TURBO_MODE_AUTO));
    x68k_bus_set_super_protect(s_bus, 0);
    assert(x68k_bus_turbo_active(s_bus));

    /* スナップショットは boot を復元し、設定は現在値を保つ */
    x68k_snapshot_status_t status;
    x68k_bus_guest_clock_set_paused(s_bus, 1);
    for (int saved = 0; saved <= 1; saved++) {
        x68k_bus_set_turbo_boot(s_bus, saved);
        x68k_bus_arm_turbo_boot(s_bus);
        x68k_bus_snapshot_t *snap = x68k_bus_snapshot_create(s_bus, &status);
        assert(snap);
        x68k_bus_set_turbo_boot(s_bus, !saved);
        x68k_bus_arm_turbo_boot(s_bus);
        x68k_bus_restore_plan_t *plan = x68k_bus_snapshot_prepare(s_bus, snap, &status);
        assert(plan);
        x68k_bus_snapshot_commit(s_bus, snap, plan);
        x68k_bus_snapshot_destroy(snap);
        assert(x68k_bus_turbo_active(s_bus) == saved);
        x68k_bus_arm_turbo_boot(s_bus);
        assert(x68k_bus_turbo_active(s_bus) == !saved);
    }
    x68k_bus_guest_clock_set_paused(s_bus, 0);
    x68k_bus_set_turbo_boot(s_bus, 0);
    x68k_bus_arm_turbo_boot(s_bus);
}

static void test_user_mode_write(void) {
    x68k_bus_write32(s_bus, 0, INITIAL_SSP);
    x68k_bus_write32(s_bus, 4, CODE_ADDR);
    x68k_bus_write_byte(s_bus, CODE_ADDR, MOVE_TO_SR >> 8);
    x68k_bus_write_byte(s_bus, CODE_ADDR + 1u, MOVE_TO_SR & 0xFFu);
    x68k_bus_write_byte(s_bus, CODE_ADDR + 2u, 0);
    x68k_bus_write_byte(s_bus, CODE_ADDR + 3u, 0);
    mc68k_reset(s_cpu);
    mc68k_execute(s_cpu, 1);
    assert(!mc68k_is_supervisor(s_cpu));
    x68k_bus_set_super_protect(s_bus, 1);
    assert(!s_hooks.write_byte(s_hooks.ctx, REG(TURBO_REG_MODE), TURBO_MODE_ON));
    assert(!s_hooks.write_word(s_hooks.ctx, REG(TURBO_REG_MODE), 0x0101));
    assert(!s_hooks.write_long(s_hooks.ctx, REG(TURBO_REG_VERSION), 0x00010101u));
    assert(x68k_bus_read8(s_bus, REG(TURBO_REG_MODE)) == TURBO_MODE_AUTO);
    assert(x68k_bus_read8(s_bus, REG(TURBO_REG_REQUEST)) == 0);
    x68k_bus_set_super_protect(s_bus, 0);
}

int main(void) {
    setup();
    test_identity();
    test_priority();
    test_writes();
    test_neighbors();
    test_reset_and_snapshot();
    test_user_mode_write();
    test_boot(); /* ユーザーモードの CPU を使うので、この順 */
    teardown();
    printf("turbo_reg_test: OK\n");
    return 0;
}
