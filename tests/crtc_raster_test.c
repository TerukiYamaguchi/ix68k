/*
 * CRTCラスターモデルの単体テスト
 * （docs/ix68k-internals/design/crtc_design.md §6.3）。
 * CPUを一切動かさず、x68k_bus_crtc_raster_advance()/flush()にサイクル数を流し込むだけで
 * 走査線位置追跡のドリフト・妥当性判定・MFP割り込み判定への配線を検証する。
 *
 * 縦スクロールのラッチ値（raster.tx_y_zero/gr_y_zero[]）はまだ
 * x68k_bus_get_tvram_scroll_y()等の公開getterからは参照されないため、
 * テストHはbus_internal.hのrasterフィールドを直接見て検証する。
 */
#include "bus/bus_internal.h"
#include <assert.h>
#include <stdio.h>

static void set_crtc_reg(x68k_bus_t *b, int reg_num, uint16_t val) {
    b->crtc_regs[reg_num * 2] = (uint8_t)(val >> 8);
    b->crtc_regs[reg_num * 2 + 1] = (uint8_t)(val & 0xFFu);
}

/* 31.5kHz/512ライン標準設定。lines_per_frame = R04+1 なので、567走査線
 * （旧MFP_LINES_PER_FRAME定数と一致）にするには R04=566 を書く。
 * R05=16(vsync end), R06=40(vdisp_start-1), R07=552(vdisp end)。 */
static void setup_standard_crtc(x68k_bus_t *b) {
    set_crtc_reg(b, 4, 566);
    set_crtc_reg(b, 5, 16);
    set_crtc_reg(b, 6, 40);
    set_crtc_reg(b, 7, 552);
}

/* cycles_per_frame分をchunk刻みでadvance()し続け、返ってきたラスタ番号が
 * 0から連続昇順でlines_per_frame-1まで、合計lines_per_frame本になることを確認する。
 * 呼び出し元でframe_start済みであること。 */
static int drive_frame(x68k_bus_t *b, int cycles_per_frame, int chunk, int lines_per_frame) {
    int remaining = cycles_per_frame;
    int total = 0;
    int expect_next = 0;
    while (remaining > 0) {
        int c = remaining < chunk ? remaining : chunk;
        int lines[64];
        int n = x68k_bus_crtc_raster_advance(b, c, lines, 64);
        int cap = n < 64 ? n : 64;
        for (int i = 0; i < cap; i++) {
            assert(lines[i] == expect_next);
            expect_next++;
        }
        total += n;
        remaining -= c;
    }
    (void)lines_per_frame;
    return total;
}

/* 1ラスタずつ1フレーム進め、V-DISP割り込み(GPIP4)とTimer Aの発火回数を確認する。
 * 戻り値はGPIP bit4の立ち下がり回数。 */
static int run_vdisp_frame(x68k_bus_t *b, int display_h) {
    const int cycles_per_line = 100;
    const uint8_t ta_start = 100;
    int lines_per_frame = (((int)b->crtc_regs[8] << 8) | b->crtc_regs[9]) + 1;
    int falls = 0, irqs = 0, prev = 0;

    b->mfp.ta = ta_start;
    x68k_bus_crtc_raster_frame_start(b, cycles_per_line * lines_per_frame, display_h);
    for (int i = 0; i < lines_per_frame; i++) {
        int lines[64];
        mfp_ch_pending_clear(&b->mfp, MFP_CH_GPIP4);
        x68k_bus_crtc_raster_advance(b, cycles_per_line, lines, 64);
        irqs += mfp_ch_pending_test(&b->mfp, MFP_CH_GPIP4) != 0;
        int high = (mfp_reg_read8(b, 0xE88001u) & 0x10u) != 0u;
        falls += prev && !high;
        prev = high;
    }
    mfp_ch_pending_clear(&b->mfp, MFP_CH_GPIP4);
    x68k_bus_crtc_raster_frame_end(b);
    irqs += mfp_ch_pending_test(&b->mfp, MFP_CH_GPIP4) != 0;
    assert(irqs == 1);
    assert(b->mfp.ta == ta_start - 1);
    return falls;
}

/* J: 表示期間が表示高さの整数倍でないモード（Issue #13）と R07==R04 */
static void test_vdisp_modes(void) {
    static const struct {
        uint16_t r04, r05, r06, r07;
        int display_h;
    } modes[] = {
        {259, 2, 16, 256, 512}, /* CRTMOD 9 */
        {259, 2, 16, 256, 256}, /* CRTMOD 11 */
        {567, 5, 72, 520, 256}, /* 320x224 */
        {566, 16, 54, 566, 512} /* R07==R04 */
    };
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        x68k_bus_t *b = x68k_bus_create();
        assert(b != NULL);
        set_crtc_reg(b, 4, modes[i].r04);
        set_crtc_reg(b, 5, modes[i].r05);
        set_crtc_reg(b, 6, modes[i].r06);
        set_crtc_reg(b, 7, modes[i].r07);
        b->mfp.ierb |= 0x40u; /* GPIP4/V-DISP */
        b->mfp.imrb |= 0x40u;
        b->mfp.tacr = 0x08u; /* Timer A イベントカウント */

        int ends_in_frame = modes[i].r07 < modes[i].r04;
        for (int frame = 0; frame < 3; frame++) {
            int falls = run_vdisp_frame(b, modes[i].display_h);
            assert(x68k_bus_crtc_raster_valid(b) == 1);
            /* R07==R04は次フレーム先頭でLOWになるため、フレーム内の立ち下がりは無い */
            assert(falls == (ends_in_frame ? 1 : 0));
        }

        /* 境界の bit4。同じ走査位置で繰り返し読んでも変化しない */
        const struct {
            int line, high;
        } edges[] = {
            {modes[i].r06, 0}, {modes[i].r06 + 1, 1}, {modes[i].r07, 1}, {modes[i].r07 + 1, 0}};
        for (size_t e = 0; e < sizeof(edges) / sizeof(edges[0]); e++) {
            b->crtc.raster.line = edges[e].line;
            for (int n = 0; n < 32; n++)
                assert(((mfp_reg_read8(b, 0xE88001u) & 0x10u) != 0u) == edges[e].high);
        }
        x68k_bus_destroy(b);
    }

    /* 不正な垂直設定でも V-DISP はフレーム末尾で1回 */
    x68k_bus_t *b = x68k_bus_create();
    assert(b != NULL);
    b->mfp.ierb |= 0x40u;
    b->mfp.imrb |= 0x40u;
    x68k_bus_crtc_raster_frame_start(b, 10000000 / 60, 512);
    int lines[64];
    x68k_bus_crtc_raster_flush(b, lines, 64);
    assert(!mfp_ch_pending_test(&b->mfp, MFP_CH_GPIP4));
    x68k_bus_crtc_raster_frame_end(b);
    assert(mfp_ch_pending_test(&b->mfp, MFP_CH_GPIP4));
    x68k_bus_destroy(b);
}

/* K: CRTMOD 11 の走査線数で R09 一致(bit6/ch14)が決まる。R02=0 で bit7 は代替動作のまま
 * でも bit4 は走査線に従う。CRTMOD 18 は行対応不可でもタイミング有効。 */
static void test_raster_compare_and_mode18(void) {
    x68k_bus_t *b = x68k_bus_create();
    assert(b != NULL);
    set_crtc_reg(b, 0, 0x25);
    set_crtc_reg(b, 1, 0x01);
    set_crtc_reg(b, 2, 0x00);
    set_crtc_reg(b, 3, 0x20);
    set_crtc_reg(b, 4, 259);
    set_crtc_reg(b, 5, 2);
    set_crtc_reg(b, 6, 16);
    set_crtc_reg(b, 7, 256);
    b->mfp.iera |= 0x40u;
    b->mfp.imra |= 0x40u;

    const int r09_values[] = {259, 260};
    for (size_t i = 0; i < 2; i++) {
        set_crtc_reg(b, 9, (uint16_t)r09_values[i]);
        mfp_ch_pending_clear(&b->mfp, MFP_CH_RASTER);
        x68k_bus_crtc_raster_frame_start(b, 26000, 256);
        int lines[64];
        x68k_bus_crtc_raster_flush(b, lines, 64);
        int in_range = r09_values[i] <= 259;
        assert((mfp_ch_pending_test(&b->mfp, MFP_CH_RASTER) != 0) == in_range);
        assert(((mfp_reg_read8(b, 0xE88001u) & 0x40u) == 0u) == in_range);
    }
    b->crtc.raster.line = 100;
    for (int n = 0; n < 32; n++)
        assert((mfp_reg_read8(b, 0xE88001u) & 0x10u) != 0u);

    /* CRTMOD 18 相当: 表示期間424ラスタ、表示高さ848 */
    set_crtc_reg(b, 4, 464);
    set_crtc_reg(b, 5, 7);
    set_crtc_reg(b, 6, 32);
    set_crtc_reg(b, 7, 456);
    x68k_bus_crtc_raster_frame_start(b, 10000000 / 60, 848);
    assert(x68k_bus_crtc_raster_valid(b) == 1);
    assert(x68k_bus_crtc_raster_row_mapped(b) == 0);
    x68k_bus_destroy(b);
}

/* L: 起動順（TACRだけ設定し、後でTADRを書く）でも最初のV-DISPでTimer Aが割り込む。
 * 電源投入後と RESET 後の両方（Issue #13） */
static void test_timer_a_initial_count(void) {
    x68k_bus_t *b = x68k_bus_create();
    assert(b != NULL);
    for (int pass = 0; pass < 2; pass++) {
        mfp_reg_write8(b, 0xE88019u, 0x08u); /* TACR: イベントカウント */
        mfp_reg_write8(b, 0xE8801Fu, 1u);    /* TADR（_VDISPST count=1 相当） */
        b->mfp.iera |= 0x20u;                /* Timer A */
        b->mfp.imra |= 0x20u;
        assert(!mfp_ch_pending_test(&b->mfp, MFP_CH_TIMER_A));
        x68k_bus_mfp_vdisp_tick(b);
        assert(mfp_ch_pending_test(&b->mfp, MFP_CH_TIMER_A));

        b->mfp.ta = 100;
        mfp_reset(b);
    }
    x68k_bus_destroy(b);
}

int main(void) {
    x68k_bus_t *b = x68k_bus_create();
    assert(b != NULL);

    /* A/B: ドリフトゼロ・走査線番号の連続性（10フレーム連続） */
    setup_standard_crtc(b);
    for (int frame = 0; frame < 10; frame++) {
        int cycles_per_frame = 10000000 / 60; /* 10MHz */
        x68k_bus_crtc_raster_frame_start(b, cycles_per_frame, 512);
        assert(x68k_bus_crtc_raster_valid(b) == 1);
        int total = drive_frame(b, cycles_per_frame, 200, 567);
        assert(total == 567);
        assert(b->crtc.raster.line == 566);
    }

    /* C: 表示行マッピング（dup=1） */
    x68k_bus_crtc_raster_frame_start(b, 10000000 / 60, 512);
    assert(x68k_bus_crtc_raster_valid(b) == 1);
    assert(x68k_bus_crtc_raster_display_row(b, 41) == 0);
    assert(x68k_bus_crtc_raster_display_row(b, 552) == 511);
    assert(x68k_bus_crtc_raster_display_row(b, 40) == -1);
    assert(x68k_bus_crtc_raster_display_row(b, 553) == -1);

    /* D: dup=2（vdisp_lines=512, display_h=256） */
    x68k_bus_crtc_raster_frame_start(b, 10000000 / 60, 256);
    assert(x68k_bus_crtc_raster_valid(b) == 1);
    assert(x68k_bus_crtc_raster_display_row(b, 41) == 0);
    assert(x68k_bus_crtc_raster_display_row(b, 42) == -1);
    assert(x68k_bus_crtc_raster_display_row(b, 43) == 1);

    /* E: 妥当性判定 */
    {
        x68k_bus_t *e = x68k_bus_create();
        assert(e != NULL);
        /* R04-R07 全0（起動直後相当） */
        x68k_bus_crtc_raster_frame_start(e, 10000000 / 60, 512);
        assert(x68k_bus_crtc_raster_valid(e) == 0);

        /* R06 >= R07 */
        set_crtc_reg(e, 4, 566);
        set_crtc_reg(e, 5, 16);
        set_crtc_reg(e, 6, 600);
        set_crtc_reg(e, 7, 552);
        x68k_bus_crtc_raster_frame_start(e, 10000000 / 60, 512);
        assert(x68k_bus_crtc_raster_valid(e) == 0);

        /* vdisp_linesがdisplay_hの非整数倍: タイミングは有効、行対応は不可 */
        setup_standard_crtc(e); /* vdisp_lines=512 */
        x68k_bus_crtc_raster_frame_start(e, 10000000 / 60, 300);
        assert(x68k_bus_crtc_raster_valid(e) == 1);
        assert(x68k_bus_crtc_raster_row_mapped(e) == 0);
        assert(x68k_bus_crtc_raster_display_row(e, 41) == -1);
        int lines[64];
        x68k_bus_crtc_raster_flush(e, lines, 64);
        assert(e->crtc.raster.y_latched == 0);

        x68k_bus_destroy(e);
    }

    /* F: MFP ch14の発火（ドリフトで取りこぼされないこと） */
    setup_standard_crtc(b);
    set_crtc_reg(b, 9, 100); /* R09 = ラスタ一致比較値 */
    b->mfp.iera |= 0x40u;    /* IER-A bit6 = ラスタ一致イネーブル */
    b->mfp.imra |= 0x40u;    /* IMR-A bit6 */
    mfp_ch_pending_clear(&b->mfp, MFP_CH_RASTER);
    {
        int cycles_per_frame = 10000000 / 60;
        x68k_bus_crtc_raster_frame_start(b, cycles_per_frame, 512);
        int lines[64];
        x68k_bus_crtc_raster_flush(b, lines, 64);
    }
    assert(mfp_ch_pending_test(&b->mfp, MFP_CH_RASTER));

    /* G: CPUクロック非依存 */
    {
        const uint32_t hz_list[] = {10000000u, 16000000u, 25000000u, 33000000u, 50000000u};
        for (int i = 0; i < 5; i++) {
            setup_standard_crtc(b);
            int cycles_per_frame = (int)(hz_list[i] / 60u);
            x68k_bus_crtc_raster_frame_start(b, cycles_per_frame, 512);
            assert(x68k_bus_crtc_raster_valid(b) == 1);
            int total = drive_frame(b, cycles_per_frame, 200, 567);
            assert(total == 567);
        }
    }

    /* H: 縦スクロールのラッチ点（raster内部フィールドを直接検証） */
    setup_standard_crtc(b);
    set_crtc_reg(b, 11, 100); /* R11 = テキストYスクロール */
    {
        int cycles_per_frame = 10000000 / 60;
        x68k_bus_crtc_raster_frame_start(b, cycles_per_frame, 512);
        assert(b->crtc.raster.y_latched == 0);

        /* vdisp_start(=41)の直前まで進める: まだラッチされていない */
        int lines[64];
        int cycles_to_line40 = (int)((int64_t)40 * cycles_per_frame / 567) + 1;
        x68k_bus_crtc_raster_advance(b, cycles_to_line40, lines, 64);
        assert(b->crtc.raster.line < 41);
        assert(b->crtc.raster.y_latched == 0);

        /* vdisp_start到達後: ラッチされ、R11=100が反映される */
        while (b->crtc.raster.line < 41) {
            x68k_bus_crtc_raster_advance(b, 50, lines, 64);
        }
        assert(b->crtc.raster.y_latched == 1);
        assert(b->crtc.raster.tx_y_zero == 100);

        /* フレーム途中でR11を変えてもラッチ値は変わらない */
        set_crtc_reg(b, 11, 200);
        x68k_bus_crtc_raster_flush(b, lines, 64);
        assert(b->crtc.raster.tx_y_zero == 100);

        /* 次フレーム: 新しいR11=200がラッチされる */
        x68k_bus_crtc_raster_frame_start(b, cycles_per_frame, 512);
        assert(b->crtc.raster.y_latched == 0);
        x68k_bus_crtc_raster_flush(b, lines, 64);
        assert(b->crtc.raster.y_latched == 1);
        assert(b->crtc.raster.tx_y_zero == 200);
    }

    /* I: ラスターフラッシュ単独（CPU停止フレームで全行合成される保証） */
    setup_standard_crtc(b);
    {
        int cycles_per_frame = 10000000 / 60;
        x68k_bus_crtc_raster_frame_start(b, cycles_per_frame, 512);
        int lines[64];
        int total = x68k_bus_crtc_raster_flush(b, lines, 64);
        assert(total == 567);
        assert(b->crtc.raster.line == 566);
    }

    x68k_bus_destroy(b);
    test_vdisp_modes();
    test_raster_compare_and_mode18();
    test_timer_a_initial_count();
    printf("crtc_raster_test: OK\n");
    return 0;
}
