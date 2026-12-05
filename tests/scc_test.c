/*
 * scc.c（Z8530）の単体テスト。bus/CPU非依存: $0ACE の読み出しは偽の
 * mem_read32 で与える。
 *   - RR3(ch A)の割り込み要因ビット
 *   - NetBSD の順序（$38 → データを読む）で読み切った後に要求が残らないこと
 *   - Human68k の順序（データを読む → $38）で次のバイトの要求が立つこと
 *   - WR2 による移動量の作り方の切り替え（$50=IOCS、それ以外=相対）
 *   - ウィンドウに入り直したときのそろえ直し（相対モードのみ）
 */
#include "peripheral/scc.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#define CH_B_CTRL 0xE98001u
#define CH_B_DATA 0xE98003u
#define CH_A_CTRL 0xE98005u
#define CH_A_DATA 0xE98007u

#define WR0_RESET_HIGHEST_IUS 0x38u
#define WR1_RX_INT_ALL 0x10u /* Rx割り込み: 全キャラクタ */
#define WR2_HUMAN68K 0x50u
#define WR2_NETBSD 0x70u
#define WR5_RTS 0x02u
#define RR3_CHB_RX_IP 0x04u
#define RR3_CHA_RX_IP 0x20u
#define PACKET_LEN 3

/* 偽の IOCS カーソル座標ワーク($0ACE、上位16bit=X、下位16bit=Y) */
static uint32_t s_iocs_cursor_xy;

static uint32_t fake_mem_read32(void *ctx, uint32_t addr) {
    (void)ctx;
    assert(addr == 0x0ACEu);
    return s_iocs_cursor_xy;
}

static void write_reg(scc_t *scc, uint32_t ctrl, uint8_t reg, uint8_t val) {
    scc_write8(scc, ctrl, reg);
    scc_write8(scc, ctrl, val);
}

static uint8_t read_reg(scc_t *scc, uint32_t ctrl, uint8_t reg) {
    scc_write8(scc, ctrl, reg);
    return scc_read8(scc, ctrl);
}

static void setup(scc_t *scc, uint8_t wr2) {
    scc_reset(scc);
    scc_set_mem_read32(scc, fake_mem_read32, NULL);
    write_reg(scc, CH_A_CTRL, 2, wr2); /* WR2 は ch A 経由で書く（ROM と同じ） */
    write_reg(scc, CH_B_CTRL, 1, WR1_RX_INT_ALL);
}

/* RTS を 0→1 にしてマウスに 1 パケット送らせる */
static void request_packet(scc_t *scc) {
    write_reg(scc, CH_B_CTRL, 5, 0x00u);
    write_reg(scc, CH_B_CTRL, 5, WR5_RTS);
}

static void read_packet(scc_t *scc, int8_t *dx, int8_t *dy) {
    (void)scc_read8(scc, CH_B_DATA); /* status */
    *dx = (int8_t)scc_read8(scc, CH_B_DATA);
    *dy = (int8_t)scc_read8(scc, CH_B_DATA);
}

static void test_rr3(void) {
    static scc_t scc;
    setup(&scc, WR2_NETBSD);

    /* 未読データなし */
    assert(read_reg(&scc, CH_A_CTRL, 3) == 0u);

    /* ch B に未読データあり・受信割り込み許可 → bit2 */
    request_packet(&scc);
    assert(read_reg(&scc, CH_A_CTRL, 3) == RR3_CHB_RX_IP);
    /* ch B 側の RR3 は常に 0 */
    assert(read_reg(&scc, CH_B_CTRL, 3) == 0u);

    /* ch B の受信割り込みを禁止すると立たない */
    write_reg(&scc, CH_B_CTRL, 1, 0x00u);
    assert(read_reg(&scc, CH_A_CTRL, 3) == 0u);
    write_reg(&scc, CH_B_CTRL, 1, WR1_RX_INT_ALL);

    /* ch A に未読データあり（割り込み禁止）→ bit5 は立たない */
    const uint8_t byte = 0x41u;
    scc_recv_a(&scc, &byte, 1);
    assert(read_reg(&scc, CH_A_CTRL, 3) == RR3_CHB_RX_IP);

    /* ch A の受信割り込みを許可 → bit5 も立つ */
    write_reg(&scc, CH_A_CTRL, 1, WR1_RX_INT_ALL);
    assert(read_reg(&scc, CH_A_CTRL, 3) == (RR3_CHB_RX_IP | RR3_CHA_RX_IP));

    /* ch B を読み切ると bit2 が消え、ch A を読み切ると bit5 も消える */
    for (int i = 0; i < PACKET_LEN; i++)
        (void)scc_read8(&scc, CH_B_DATA);
    assert(read_reg(&scc, CH_A_CTRL, 3) == RR3_CHA_RX_IP);
    assert(scc_read8(&scc, CH_A_DATA) == byte);
    assert(read_reg(&scc, CH_A_CTRL, 3) == 0u);
}

/* NetBSD の順序: IACK → $38 → データを 3 回読む。読み切った後に要求が残らない。 */
static void test_netbsd_order_no_spurious(void) {
    static scc_t scc;
    setup(&scc, WR2_NETBSD);

    request_packet(&scc);
    assert(scc_pending_irq(&scc));
    (void)scc_iack(&scc);
    scc_write8(&scc, CH_B_CTRL, WR0_RESET_HIGHEST_IUS);
    for (int i = 0; i < PACKET_LEN; i++)
        (void)scc_read8(&scc, CH_B_DATA);
    assert(!scc_pending_irq(&scc));

    /* ch A も同じ */
    write_reg(&scc, CH_A_CTRL, 1, WR1_RX_INT_ALL);
    const uint8_t bytes[2] = {0x31u, 0x32u};
    scc_recv_a(&scc, bytes, 2);
    assert(scc_pending_irq(&scc));
    (void)scc_iack_a(&scc);
    scc_write8(&scc, CH_A_CTRL, WR0_RESET_HIGHEST_IUS);
    assert(scc_read8(&scc, CH_A_DATA) == bytes[0]);
    assert(scc_read8(&scc, CH_A_DATA) == bytes[1]);
    assert(!scc_pending_irq(&scc));
}

/* Human68k の順序: IACK → データを 1 バイト読む → $38。次のバイトの要求が立つ。 */
static void test_human68k_order_rearm(void) {
    static scc_t scc;
    setup(&scc, WR2_HUMAN68K);

    request_packet(&scc);
    for (int i = 0; i < PACKET_LEN; i++) {
        assert(scc_pending_irq(&scc));
        (void)scc_iack(&scc);
        assert(!scc_pending_irq(&scc));
        (void)scc_read8(&scc, CH_B_DATA);
        scc_write8(&scc, CH_B_CTRL, WR0_RESET_HIGHEST_IUS);
    }
    /* 3 バイト読み切った後の $38 では立たない */
    assert(!scc_pending_irq(&scc));
}

/* WR2=$70: 最初のパケットは 0。以後はホストの移動分だけが 1 回送られる。
 * ±127 を超える分は次のパケットへ繰り越す。$0ACE は見ない。 */
static void test_relative_mode(void) {
    static scc_t scc;
    int8_t dx, dy;
    setup(&scc, WR2_NETBSD);
    s_iocs_cursor_xy = 0; /* NetBSD は $0ACE を更新しない */

    scc_mouse_set_host_pos(&scc, 300, 200);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 0 && dy == 0);

    scc_mouse_set_host_pos(&scc, 310, 195);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 10 && dy == -5);

    scc_mouse_capture(&scc, 1);
    scc_mouse_relative(&scc, 300, -200);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 127 && dy == -127);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 127 && dy == -73);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 46 && dy == 0);
    scc_mouse_capture(&scc, 0);
    scc_mouse_set_host_pos(&scc, 310, 195);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);

    /* 動かなければ 0（同じ移動量が送られ続けない） */
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 0 && dy == 0);

    /* 300 / -200 の移動は 127+127+46 / -127-73 に分けて送る */
    scc_mouse_set_host_pos(&scc, 610, -5);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 127 && dy == -127);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 127 && dy == -73);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 46 && dy == 0);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 0 && dy == 0);

    /* スナップショット復元後は送信位置をそろえ直す（飛ばない） */
    scc_mouse_set_host_pos(&scc, 100, 100);
    scc_rebase_host_pos(&scc);
    assert(scc.host_x == 100 && scc.host_y == 100); /* $0ACE で上書きしない */
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 0 && dy == 0);

    /* ウィンドウに入り直した（外にいた間にホスト位置が大きく変わった）ときは
     * その移動を送らない */
    scc_mouse_set_host_pos(&scc, 700, 400);
    scc_mouse_resync(&scc);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 0 && dy == 0);
    scc_mouse_set_host_pos(&scc, 705, 398);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 5 && dy == -2);

    /* ボタンは status に載る */
    scc_mouse_button(&scc, 1, 1);
    request_packet(&scc);
    assert((scc_read8(&scc, CH_B_DATA) & 0x03u) == 0x03u);
}

/* WR2=$50: 今までどおり「ホスト − $0ACE」を変換表に通して送る。 */
static void test_iocs_mode(void) {
    static scc_t scc;
    int8_t dx, dy;
    setup(&scc, WR2_HUMAN68K);
    s_iocs_cursor_xy = ((uint32_t)100u << 16) | 100u;

    /* 小さい差分は変換表でもそのまま（1→1） */
    scc_mouse_set_host_pos(&scc, 101, 99);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 1 && dy == -1);

    /* $0ACE が変わらなければ同じ移動量が再送される（IOCS が $0ACE を進める前提） */
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 1 && dy == -1);

    /* 大きい差分は変換表で縮む（100 は 100 未満の値になる） */
    scc_mouse_set_host_pos(&scc, 200, 100);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx > 0 && dx < 100 && dy == 0);

    /* ウィンドウに入り直しても IOCS モードの移動量は変わらない */
    scc_mouse_set_host_pos(&scc, 101, 99);
    scc_mouse_resync(&scc);
    request_packet(&scc);
    read_packet(&scc, &dx, &dy);
    assert(dx == 1 && dy == -1);

    /* 復元後は host を $0ACE にそろえる */
    scc_rebase_host_pos(&scc);
    assert(scc.host_x == 100 && scc.host_y == 100);
}

int main(void) {
    test_rr3();
    test_netbsd_order_no_spurious();
    test_human68k_order_rearm();
    test_relative_mode();
    test_iocs_mode();
    printf("scc_test: OK\n");
    return 0;
}
