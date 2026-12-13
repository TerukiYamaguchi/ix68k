/*
 * CRTC R20 が %1??1? の間のスプライト領域未デコード（Issue #14）。
 *
 * R20 下位バイトの値ごとに、CPU バスコールバックが $EB0000-$EB07FF と $EB8000-$EBFFFF だけを
 * バスエラーにし、$EB0800-$EB7FFF は通すこと、バスエラーになった書き込みが sp_ram を
 * 変えないこと、68000/010 のロングで上位ワードが失敗したら下位ワードを書かないこと、
 * スプライト以外の隙間領域をまたぐロングの挙動は変えないこと、裏口
 * （x68k_bus_read8/write8/peek8）は影響を受けないことを確認する。
 */
#include "bus/bus_internal.h"
#include "bus/x68k_bus.h"
#include <assert.h>
#include <stdio.h>

#define R20_LO_ADDR    0xE80029u
#define R20_LO_MODE0   0x15u /* 512x512 31kHz */
#define R20_LO_OTOKO   0x11u /* OTOKO.X の正方形ドット */
#define R20_LO_SPRTEST 0x06u /* sprite_render_test J */
#define R20_LO_MODE16  0x16u /* 768x512 */
#define R20_LO_MODE18  0x1Au /* 1024x848 */
#define R20_LO_MODE19  0x17u /* 640x480 */
#define FILL_BYTE      0xA5u
#define FILL_WORD      0xA5A5u
#define TEST_LONG      0x12345678u
#define TEST_WORD      0x1234u
#define TEST_BYTE      0x5Au
#define GVRAM_FIRST    0xC00000u
#define RAM_GAP_LAST_W 0xBFFFFEu /* 既定の RAM 1MB では未増設メモリの隙間 */
#define DEV_LAST_W     0xEAFFFEu /* 拡張スロット領域の隙間 */

static const uint32_t undecoded_addrs[] = {0xEB0000u, 0xEB07FCu, 0xEB8000u, 0xEBFFFCu};
static const uint32_t decoded_addrs[] = {0xEB0800u, 0xEB0808u, 0xEB0810u,
                                         0xEB0840u, 0xEB4000u, 0xEB7FFCu};
static const uint8_t allowed_modes[] = {R20_LO_MODE0, R20_LO_OTOKO, R20_LO_SPRTEST};
static const uint8_t blocked_modes[] = {R20_LO_MODE16, R20_LO_MODE18, R20_LO_MODE19};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static void set_r20_lo(x68k_bus_t *b, uint8_t v) {
    x68k_bus_write8(b, R20_LO_ADDR, v);
    assert(b->crtc_regs[R20_LO_ADDR - CRTC_BASE] == v);
}

static uint8_t sp_byte(const x68k_bus_t *b, uint32_t addr) {
    return b->sp_ram[addr - SPRITE_BASE];
}

static uint16_t sp_word(const x68k_bus_t *b, uint32_t addr) {
    return (uint16_t)((sp_byte(b, addr) << 8) | sp_byte(b, addr + 1u));
}

static void fill_sp(x68k_bus_t *b) {
    for (uint32_t i = 0; i < SPRITE_SIZE; i++)
        b->sp_ram[i] = FILL_BYTE;
}

/* byte/word/long の read/write がすべて ok/バスエラーになること。
 * ok のときは値が書けて読めること、バスエラーのときは sp_ram が変わらないこと。 */
static void check_access(x68k_bus_t *b, uint32_t addr, bool expect_ok) {
    mc68k_bus_t h = x68k_bus_get_hooks(b);
    uint8_t v8 = 0;
    uint16_t v16 = 0;
    uint32_t v32 = 0;
    fill_sp(b);

    assert(h.read_byte(h.ctx, addr, &v8) == expect_ok);
    assert(h.read_word(h.ctx, addr, &v16) == expect_ok);
    assert(h.read_long(h.ctx, addr, &v32) == expect_ok);
    if (expect_ok)
        assert(v8 == FILL_BYTE && v16 == FILL_WORD);

    assert(h.write_byte(h.ctx, addr, TEST_BYTE) == expect_ok);
    assert(sp_byte(b, addr) == (expect_ok ? TEST_BYTE : FILL_BYTE));
    assert(h.write_word(h.ctx, addr, TEST_WORD) == expect_ok);
    assert(sp_word(b, addr) == (expect_ok ? TEST_WORD : FILL_WORD));
    assert(h.write_long(h.ctx, addr, TEST_LONG) == expect_ok);
    assert(sp_word(b, addr) == (expect_ok ? (uint16_t)(TEST_LONG >> 16) : FILL_WORD));
    assert(sp_word(b, addr + 2u) == (expect_ok ? (uint16_t)TEST_LONG : FILL_WORD));
    if (expect_ok) {
        assert(h.read_long(h.ctx, addr, &v32) && v32 == TEST_LONG);
    }
}

/* 裏口はバスエラーを持たず、R20 に関係なく sp_ram を読み書きする */
static void check_backdoor(x68k_bus_t *b, uint32_t addr) {
    fill_sp(b);
    assert(x68k_bus_read8(b, addr) == FILL_BYTE);
    assert(x68k_bus_peek8(b, addr) == FILL_BYTE);
    x68k_bus_write8(b, addr, TEST_BYTE);
    assert(sp_byte(b, addr) == TEST_BYTE);
    assert(x68k_bus_read8(b, addr) == TEST_BYTE);
}

/* 境界をまたぐロング（R20 は禁止条件） */
static void check_long_boundaries_blocked(x68k_bus_t *b) {
    mc68k_bus_t h = x68k_bus_get_hooks(b);
    uint32_t v32 = 0;

    /* $EB07FE: 上位ワードが未デコードで失敗 → 下位ワード $EB0800 は書かない */
    fill_sp(b);
    assert(!h.write_long(h.ctx, 0xEB07FEu, TEST_LONG));
    assert(sp_word(b, 0xEB07FEu) == FILL_WORD);
    assert(sp_word(b, 0xEB0800u) == FILL_WORD);
    assert(!h.read_long(h.ctx, 0xEB07FEu, &v32));

    /* $EB7FFE: 上位ワードは書け、下位ワード $EB8000 は捨てられる */
    fill_sp(b);
    assert(!h.write_long(h.ctx, 0xEB7FFEu, TEST_LONG));
    assert(sp_word(b, 0xEB7FFEu) == (uint16_t)(TEST_LONG >> 16));
    assert(sp_word(b, 0xEB8000u) == FILL_WORD);
    assert(!h.read_long(h.ctx, 0xEB7FFEu, &v32));

    /* $EBFFFE: 上位ワードは未デコード、下位ワードは XB3 の隙間。どちらも書かない */
    fill_sp(b);
    assert(!h.write_long(h.ctx, 0xEBFFFEu, TEST_LONG));
    assert(sp_word(b, 0xEBFFFEu) == FILL_WORD);

    /* $EAFFFE: 上位ワードは拡張スロットの隙間、下位ワード $EB0000 は未デコード */
    fill_sp(b);
    assert(!h.write_long(h.ctx, DEV_LAST_W, TEST_LONG));
    assert(sp_word(b, 0xEB0000u) == FILL_WORD);
}

/* 境界をまたぐロング（R20 は許可条件）。スプライト以外の既存の挙動を変えないこと */
static void check_long_boundaries_allowed(x68k_bus_t *b) {
    mc68k_bus_t h = x68k_bus_get_hooks(b);

    /* $EBFFFE: 下位ワードが XB3 の隙間でバスエラー。上位ワードは書かれる（従来どおり） */
    fill_sp(b);
    assert(!h.write_long(h.ctx, 0xEBFFFEu, TEST_LONG));
    assert(sp_word(b, 0xEBFFFEu) == (uint16_t)(TEST_LONG >> 16));

    /* $EAFFFE: 上位ワードは拡張スロットの隙間で失敗しても、下位ワード $EB0000 は書かれる
     * （従来どおり。早期終了は今回の未デコード判定に限る） */
    fill_sp(b);
    assert(!h.write_long(h.ctx, DEV_LAST_W, TEST_LONG));
    assert(sp_word(b, 0xEB0000u) == (uint16_t)TEST_LONG);

    /* $BFFFFE（RAM 1MB）: 上位ワードは未増設メモリで失敗しても、下位ワードは GVRAM に
     * 書かれる（従来どおり） */
    b->gvram[0] = FILL_BYTE;
    b->gvram[1] = FILL_BYTE;
    assert(!h.write_long(h.ctx, RAM_GAP_LAST_W, TEST_LONG));
    assert(b->gvram[GVRAM_FIRST - GVRAM_BASE] == (uint8_t)(TEST_LONG >> 8));
    assert(b->gvram[GVRAM_FIRST - GVRAM_BASE + 1u] == (uint8_t)TEST_LONG);
}

int main(void) {
    x68k_bus_t *b = x68k_bus_create();
    assert(b != NULL);

    for (size_t m = 0; m < COUNT(allowed_modes); m++) {
        set_r20_lo(b, allowed_modes[m]);
        for (size_t i = 0; i < COUNT(undecoded_addrs); i++)
            check_access(b, undecoded_addrs[i], true);
        for (size_t i = 0; i < COUNT(decoded_addrs); i++)
            check_access(b, decoded_addrs[i], true);
        check_long_boundaries_allowed(b);
    }
    printf("sprite_undecoded_test: 許可モード ($15/$11/$06) OK\n");

    for (size_t m = 0; m < COUNT(blocked_modes); m++) {
        set_r20_lo(b, blocked_modes[m]);
        for (size_t i = 0; i < COUNT(undecoded_addrs); i++) {
            check_access(b, undecoded_addrs[i], false);
            check_backdoor(b, undecoded_addrs[i]);
        }
        for (size_t i = 0; i < COUNT(decoded_addrs); i++)
            check_access(b, decoded_addrs[i], true);
        check_long_boundaries_blocked(b);
    }
    printf("sprite_undecoded_test: 禁止モード ($16/$1A/$17) OK\n");

    /* 禁止 → 許可に戻すと、保持値をそのまま読める */
    set_r20_lo(b, R20_LO_MODE18);
    fill_sp(b);
    set_r20_lo(b, R20_LO_MODE0);
    {
        mc68k_bus_t h = x68k_bus_get_hooks(b);
        uint16_t v16 = 0;
        assert(h.read_word(h.ctx, 0xEB0000u, &v16) && v16 == FILL_WORD);
    }
    printf("sprite_undecoded_test: 禁止→許可 OK\n");

    x68k_bus_destroy(b);
    printf("sprite_undecoded_test: all OK\n");
    return 0;
}
