/* ユーザ/スーパーバイザ メモリ保護（Issue #21）: 保護違反のアクセスはバスエラーになり、状態を変えない。 */
#include "bus/bus_internal.h"
#include "mc68000/cpu.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define SRAM_RAM_LIMIT_ADDR 0xED0008u
#define EXT_AREA_ADDR       0xEAFF81u
#define RAM_1MB             0x100000u
#define RAM_12MB            0xC00000u

#define LOW_EDGE   0x001FFEu /* 既定のエリアセット: $2000 未満が保護 */
#define EXT_EDGE   0x23FFFEu /* $EAFF81 bit1 で $240000-$27FFFF を保護 */
#define GVRAM_EDGE 0xBFFFFEu
#define EXT_BLOCK1 0x02u

#define BG        0x11111111u
#define WV        0xEEEEEEEEu
#define ALL_ONES  0xFFFFFFFFu
#define RAPID_BIT 0x02u

#define SSP_INIT     0x8000u
#define USP_INIT     0x9000u
#define CODE_ADDR    0x3000u /* 保護境界より上（ユーザがフェッチできる） */
#define HANDLER_ADDR 0x4000u
#define VEC_BUSERR   8u
#define RUN_CYCLES   2000

typedef struct {
    x68k_bus_t *b;
    mc68k_bus_t h;
    mc68k_state_t *cpu;
} machine_t;

static void emit16(x68k_bus_t *b, uint32_t *pc, uint16_t v) {
    x68k_bus_write16(b, *pc, v);
    *pc += 2u;
}

static void emit32(x68k_bus_t *b, uint32_t *pc, uint32_t v) {
    x68k_bus_write32(b, *pc, v);
    *pc += 4u;
}

static void set_ram_limit(x68k_bus_t *b, uint32_t limit) {
    for (unsigned i = 0; i < 4; i++)
        x68k_bus_write8(b, SRAM_RAM_LIMIT_ADDR + i, (uint8_t)(limit >> (24u - 8u * i)));
}

static machine_t make_machine(mc68k_model_t model, bool page_map, uint32_t ram) {
    machine_t m;
    m.b = x68k_bus_create();
    assert(m.b);
    m.h = x68k_bus_get_hooks(m.b);
    if (!page_map)
        m.h.page_map = NULL;
    m.cpu = mc68k_create_model(&m.h, model);
    assert(m.cpu);
    x68k_bus_set_cpu(m.b, m.cpu);
    set_ram_limit(m.b, ram);
    return m;
}

static void destroy_machine(machine_t *m) {
    mc68k_destroy(m->cpu);
    x68k_bus_destroy(m->b);
}

/* code を置いてユーザ状態へ落ち、命令を実行する */
static void run_user(machine_t *m, const uint16_t *code, unsigned words) {
    x68k_bus_write32(m->b, 0, SSP_INIT);
    x68k_bus_write32(m->b, 4, CODE_ADDR);
    x68k_bus_write32(m->b, VEC_BUSERR, HANDLER_ADDR);
    x68k_bus_write16(m->b, HANDLER_ADDR, 0x60FEu); /* bra.s * */
    uint32_t pc = CODE_ADDR;
    emit16(m->b, &pc, 0x207Cu); /* movea.l #USP_INIT,a0 */
    emit32(m->b, &pc, USP_INIT);
    emit16(m->b, &pc, 0x4E60u); /* move a0,usp */
    emit16(m->b, &pc, 0x46FCu); /* move #0,sr */
    emit16(m->b, &pc, 0);
    for (unsigned i = 0; i < words; i++)
        emit16(m->b, &pc, code[i]);
    emit16(m->b, &pc, 0x60FEu);
    mc68k_reset(m->cpu);
    mc68k_execute(m->cpu, RUN_CYCLES);
}

static void enter_user(machine_t *m) {
    run_user(m, NULL, 0);
    assert(!mc68k_is_supervisor(m->cpu));
}

/* 保護違反のアクセスは false。値は裏口アクセスで確かめる */
static void check_denied(machine_t *m, uint32_t addr) {
    x68k_bus_write32(m->b, addr, BG);
    const uint32_t before = x68k_bus_read32(m->b, addr);
    assert(!m->h.write_byte(m->h.ctx, addr, (uint8_t)WV));
    assert(!m->h.write_word(m->h.ctx, addr, (uint16_t)WV));
    assert(!m->h.write_long(m->h.ctx, addr, WV));
    assert(x68k_bus_read32(m->b, addr) == before);

    uint8_t v8 = 0;
    uint16_t v16 = 0;
    uint32_t v32 = 0;
    assert(!m->h.read_byte(m->h.ctx, addr, &v8) && v8 == (uint8_t)ALL_ONES);
    assert(!m->h.read_word(m->h.ctx, addr, &v16) && v16 == (uint16_t)ALL_ONES);
    assert(!m->h.read_long(m->h.ctx, addr, &v32) && v32 == ALL_ONES);
}

static void test_regions(void) {
    static const uint32_t addrs[] = {0x3F0u, 0xC00000u, 0xE7FFF0u, 0xE821FCu};
    machine_t m = make_machine(MC68K_MODEL_68000, true, RAM_1MB);
    enter_user(&m);
    x68k_bus_set_super_protect(m.b, 1);
    for (unsigned i = 0; i < sizeof addrs / sizeof addrs[0]; i++)
        check_denied(&m, addrs[i]);
    destroy_machine(&m);
}

/* 読み出しで消費される高速クリア完了ビット($E80481) */
static void test_read_side_effect(void) {
    machine_t m = make_machine(MC68K_MODEL_68000, true, RAM_1MB);
    enter_user(&m);
    x68k_bus_set_super_protect(m.b, 1);
    uint8_t *reg = &m.b->crtc_regs[0xE80481u - CRTC_BASE];
    m.b->crtc.rapid_clear_pending = 1;
    *reg |= RAPID_BIT;
    uint8_t v8;
    uint16_t v16;
    uint32_t v32;
    assert(!m.h.read_byte(m.h.ctx, 0xE80481u, &v8));
    assert(!m.h.read_word(m.h.ctx, 0xE80480u, &v16));
    assert(!m.h.read_long(m.h.ctx, 0xE80480u, &v32));
    assert(m.b->crtc.rapid_clear_pending && (*reg & RAPID_BIT));
    x68k_bus_set_super_protect(m.b, 0);
    assert(m.h.read_byte(m.h.ctx, 0xE80481u, &v8));
    assert(!m.b->crtc.rapid_clear_pending);
    destroy_machine(&m);
}

static void test_boundaries(void) {
    machine_t m = make_machine(MC68K_MODEL_68000, true, RAM_12MB);
    x68k_bus_write8(m.b, EXT_AREA_ADDR, EXT_BLOCK1);
    enter_user(&m);
    x68k_bus_set_super_protect(m.b, 1);
    uint32_t v;

    /* 保護→許可: 何も書かれない */
    x68k_bus_write32(m.b, LOW_EDGE, BG);
    v = 0;
    assert(!m.h.write_long(m.h.ctx, LOW_EDGE, WV));
    assert(x68k_bus_read32(m.b, LOW_EDGE) == BG);
    assert(!m.h.read_long(m.h.ctx, LOW_EDGE, &v) && v == ALL_ONES);

    /* 許可→保護: 前半のワードだけ書かれる */
    x68k_bus_write32(m.b, EXT_EDGE, BG);
    assert(!m.h.write_long(m.h.ctx, EXT_EDGE, WV));
    assert(x68k_bus_read32(m.b, EXT_EDGE) == 0xEEEE1111u);
    v = 0;
    assert(!m.h.read_long(m.h.ctx, EXT_EDGE, &v) && v == 0xEEEEFFFFu);

    /* RAM と GVRAM の境目 */
    x68k_bus_write32(m.b, GVRAM_EDGE, BG);
    assert(!m.h.write_long(m.h.ctx, GVRAM_EDGE, WV));
    assert(x68k_bus_read32(m.b, GVRAM_EDGE) == 0xEEEE1111u);
    v = 0;
    assert(!m.h.read_long(m.h.ctx, GVRAM_EDGE, &v) && v == 0xEEEEFFFFu);
    destroy_machine(&m);
}

/* 上位ワードが未増設メモリ、下位ワードが保護領域 */
static void test_gap_then_protected(void) {
    machine_t m = make_machine(MC68K_MODEL_68000, true, RAM_1MB);
    enter_user(&m);
    x68k_bus_set_super_protect(m.b, 1);
    x68k_bus_write32(m.b, 0xC00000u, BG);
    assert(!m.h.write_long(m.h.ctx, GVRAM_EDGE, WV));
    assert(x68k_bus_read32(m.b, 0xC00000u) == BG);
    destroy_machine(&m);
}

static void test_ram_watch(void) {
    static const char *log_path = "super_protect_test.ramwatch.log";
    machine_t m = make_machine(MC68K_MODEL_68000, true, RAM_1MB);
    enter_user(&m);
    x68k_bus_set_super_protect(m.b, 1);
    x68k_bus_set_ram_watch(m.b, 0x3F0u, 4);
    assert(freopen(log_path, "w", stderr));
    (void)m.h.write_byte(m.h.ctx, 0x3F0u, 1);
    (void)m.h.write_word(m.h.ctx, 0x3F0u, 0x0203u);
    (void)m.h.write_long(m.h.ctx, 0x3F0u, 0x04050607u);
    fflush(stderr);
    FILE *f = fopen(log_path, "r");
    const int first = f ? fgetc(f) : 0;
    if (f)
        fclose(f);
    remove(log_path);
    if (first != EOF)
        puts("super_protect_test: 拒否した書き込みで ram_watch が反応した");
    assert(first == EOF);
    destroy_machine(&m);
}

/* HOSTDRV / HOSTFILE の窓: 拒否した書き込みは内部状態を変えない */
static void test_host_windows(void) {
    static const struct {
        uint32_t base, end;
    } windows[] = {{HOSTFILE_BASE, HOSTFILE_END}, {HOSTDRV_RD_BASE, HOSTDRV_RD_END}};
    machine_t m = make_machine(MC68K_MODEL_68000, true, RAM_1MB);
    enter_user(&m);
    x68k_bus_set_super_protect(m.b, 1);
    hostfile_t hostfile_before;
    hostdrv_remote_t hostdrv_before;
    memcpy(&hostfile_before, &m.b->hostfile, sizeof hostfile_before);
    memcpy(&hostdrv_before, &m.b->hostdrv_rd, sizeof hostdrv_before);
    for (unsigned i = 0; i < sizeof windows / sizeof windows[0]; i++) {
        for (uint32_t a = windows[i].base; a + 4u <= windows[i].end; a += 2u) {
            assert(!m.h.write_byte(m.h.ctx, a + 1u, 1));
            assert(!m.h.write_word(m.h.ctx, a, 0x0101u));
            assert(!m.h.write_long(m.h.ctx, a, 0x01010101u));
        }
    }
    assert(memcmp(&hostfile_before, &m.b->hostfile, sizeof hostfile_before) == 0);
    assert(memcmp(&hostdrv_before, &m.b->hostdrv_rd, sizeof hostdrv_before) == 0);
    destroy_machine(&m);
}

static void test_local_memory(void) {
    x68k_bus_t *b = x68k_bus_create();
    assert(b && x68k_bus_set_local_memory(b, 16));
    machine_t m = {.b = b, .h = x68k_bus_get_hooks(b)};
    m.cpu = mc68k_create_model(&m.h, MC68K_MODEL_68030);
    assert(m.cpu);
    x68k_bus_set_cpu(b, m.cpu);
    enter_user(&m);
    x68k_bus_set_super_protect(b, 1);
    uint32_t v = 0;
    assert(m.h.write_long(m.h.ctx, 0x10000000u, WV));
    assert(m.h.read_long(m.h.ctx, 0x10000000u, &v) && v == WV);
    /* 前半はローカルメモリ、後半は低位 RAM $000000 のミラー */
    x68k_bus_write32(b, 0, BG);
    assert(!m.h.write_long(m.h.ctx, 0x10FFFFFEu, WV));
    assert(x68k_bus_read32(b, 0) == BG);
    uint16_t w = 0;
    assert(m.h.read_word(m.h.ctx, 0x10FFFFFEu, &w) && w == (uint16_t)WV);
    v = 0;
    assert(!m.h.read_long(m.h.ctx, 0x10FFFFFEu, &v) && v == 0xEEEEFFFFu);
    destroy_machine(&m);
}

/* 保護が有効でもスーパーバイザ、および保護無効のユーザは読み書きできる。
 * DEV 窓の偶数番地へのワードは、従来どおりエリアセットに届かない（現状の確認） */
static void test_allowed(void) {
    static const struct {
        bool user, protect;
    } cases[] = {{false, true}, {true, false}, {false, false}};
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        machine_t m = make_machine(MC68K_MODEL_68000, true, RAM_12MB);
        if (cases[i].user)
            enter_user(&m);
        else
            mc68k_reset(m.cpu);
        x68k_bus_set_super_protect(m.b, cases[i].protect);
        uint32_t v = 0;
        assert(m.h.write_long(m.h.ctx, 0x3F0u, WV));
        assert(m.h.read_long(m.h.ctx, 0x3F0u, &v) && v == WV);
        assert(!m.h.write_word(m.h.ctx, 0xEAFF80u, 0x0101u));
        assert(!m.h.write_word(m.h.ctx, 0xEAFFEAu, 0x0101u));
        assert(x68k_bus_read8(m.b, 0xEAFF81u) == 0);
        assert(x68k_bus_read8(m.b, 0xEAFFEBu) == 0);
        destroy_machine(&m);
    }
}

/* CPU の命令で境界をまたぎ、ベクタ 2 への到達と両ワードの値を確かめる */
static void test_cpu_boundaries(void) {
    static const mc68k_model_t models[] = {MC68K_MODEL_68000, MC68K_MODEL_68030};
    static const struct {
        uint32_t addr, written;
    } edges[] = {{LOW_EDGE, BG}, {EXT_EDGE, 0xEEEE1111u}, {GVRAM_EDGE, 0xEEEE1111u}};
    for (unsigned mi = 0; mi < 2u; mi++) {
        for (unsigned pm = 0; pm < 2u; pm++) {
            for (unsigned e = 0; e < sizeof edges / sizeof edges[0]; e++) {
                for (unsigned wr = 0; wr < 2u; wr++) {
                    machine_t m = make_machine(models[mi], pm != 0u, RAM_12MB);
                    x68k_bus_write8(m.b, EXT_AREA_ADDR, EXT_BLOCK1);
                    x68k_bus_set_super_protect(m.b, 1);
                    x68k_bus_write32(m.b, edges[e].addr, BG);
                    const uint16_t code[] = {
                        0x207Cu, (uint16_t)(edges[e].addr >> 16), (uint16_t)edges[e].addr,
                        0x203Cu, (uint16_t)(WV >> 16), (uint16_t)WV,
                        wr ? 0x2080u : 0x2010u}; /* move.l d0,(a0) / move.l (a0),d0 */
                    run_user(&m, code, sizeof code / sizeof code[0]);
                    assert(mc68k_get_pc(m.cpu) == HANDLER_ADDR);
                    assert(x68k_bus_read32(m.b, edges[e].addr) == (wr ? edges[e].written : BG));
                    destroy_machine(&m);
                }
            }
        }
    }
}

int main(void) {
    test_regions();
    test_read_side_effect();
    test_boundaries();
    test_gap_then_protected();
    test_host_windows();
    test_local_memory();
    test_allowed();
    test_cpu_boundaries();
    test_ram_watch(); /* stderr を差し替えるので最後 */
    printf("super_protect_test: OK\n");
    return 0;
}
