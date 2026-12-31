/*
 * プリンタポートの単体テスト: ストローブ、READY と予備枠、満杯と回復、
 * IOI のプリンタ割り込み、RESET。
 */
#include "bus/bus_internal.h"
#include <assert.h>
#include <stdio.h>

#define IOI_STATUS  0xE9C001u
#define IOI_VECTOR  0xE9C003u
#define VECTOR_BASE 0x60u
#define READY_BIT   0x20u

static mc68k_bus_t s_hooks;

static void wr(x68k_bus_t *b, uint32_t addr, uint8_t val) {
    assert(s_hooks.write_byte(b, addr, val));
}
static int ready(x68k_bus_t *b) {
    uint8_t status = 0;
    assert(s_hooks.read_byte(b, IOI_STATUS, &status));
    return (status & READY_BIT) != 0;
}
/* ROM の _OUTLPT と同じ順で 1 バイト出す。 */
static void send(x68k_bus_t *b, uint8_t data) {
    wr(b, PRN_DATA_ADDR, data);
    wr(b, PRN_STROBE_ADDR, 0);
    wr(b, PRN_STROBE_ADDR, 1);
}
static int requested(x68k_bus_t *b) {
    return (b->ioi_request & IOI_PRN_REQUEST) != 0;
}

static x68k_bus_t *make_bus(int attach) {
    x68k_bus_t *b = x68k_bus_create();
    assert(b != NULL);
    s_hooks = x68k_bus_get_hooks(b);
    x68k_bus_reset_peripheral(b);
    if (attach) {
        x68k_bus_printer_attach(b);
        x68k_bus_printer_set_usable(b, 1);
    }
    return b;
}

static void test_unconfigured(void) {
    x68k_bus_t *b = make_bus(0);
    assert(!ready(b));
    send(b, 'a');
    assert(x68k_bus_printer_pending(b) == 0);
    x68k_bus_destroy(b);
}

static void test_strobe(void) {
    x68k_bus_t *b = make_bus(1);
    assert(ready(b));
    /* 生成・RESET 直後と、_INIT_PRN の「1 を書く」の繰り返しは出力しない。 */
    wr(b, PRN_STROBE_ADDR, 1);
    wr(b, PRN_STROBE_ADDR, 1);
    assert(x68k_bus_printer_pending(b) == 0);
    send(b, 0x00);
    send(b, 0xFF);
    uint8_t out[4];
    assert(x68k_bus_printer_peek(b, out, 4) == 2 && out[0] == 0x00 && out[1] == 0xFF);
    x68k_bus_printer_consume(b, 1);
    assert(x68k_bus_printer_peek(b, out, 4) == 1 && out[0] == 0xFF);
    x68k_bus_destroy(b);
}

static void test_ready_reserve_and_full(void) {
    x68k_bus_t *b = make_bus(1);
    const uint32_t limit = PRINTER_BUF_SIZE - PRINTER_BUF_RESERVE;
    for (uint32_t i = 0; i < limit; i++) {
        assert(ready(b));
        send(b, (uint8_t)i);
    }
    assert(!ready(b));
    /* READY を読んだ後のストローブは、予備枠で受け取る。切断後も同じ。 */
    x68k_bus_printer_set_usable(b, 0);
    for (uint32_t i = 0; i < PRINTER_BUF_RESERVE; i++)
        send(b, 1);
    assert(x68k_bus_printer_pending(b) == (int)PRINTER_BUF_SIZE);
    send(b, 2); /* 空きがなければ捨てる */
    assert(x68k_bus_printer_pending(b) == (int)PRINTER_BUF_SIZE);
    x68k_bus_printer_set_usable(b, 1);
    assert(!ready(b));
    x68k_bus_printer_consume(b, PRINTER_BUF_RESERVE);
    assert(!ready(b));
    x68k_bus_printer_consume(b, 1);
    assert(ready(b));
    x68k_bus_destroy(b);
}

static void test_interrupt(void) {
    x68k_bus_t *b = make_bus(1);
    wr(b, IOI_VECTOR, VECTOR_BASE);
    assert(!requested(b));
    wr(b, IOI_STATUS, IOI_PRN_REQUEST); /* _PRNINTST 登録直後（READY=1） */
    assert(requested(b));
    assert(s_hooks.iack(b, 1) == (VECTOR_BASE | 3u));
    wr(b, IOI_STATUS, IOI_PRN_REQUEST); /* 同じ値の再書き込み */
    assert(!requested(b));
    send(b, 'a'); /* READY が 1→0→1 */
    assert(requested(b));
    x68k_bus_printer_set_usable(b, 0); /* READY が落ちても保留は残る */
    assert(requested(b));
    assert(s_hooks.iack(b, 1) == (VECTOR_BASE | 3u));
    x68k_bus_printer_set_usable(b, 1);
    assert(requested(b));
    wr(b, IOI_STATUS, 0);
    assert(!requested(b));
    /* FDC と同時なら後に受け付ける */
    wr(b, IOI_STATUS, IOI_PRN_REQUEST | IOI_FDC_REQUEST);
    b->ioi_request |= IOI_FDC_REQUEST;
    assert(s_hooks.iack(b, 1) == (VECTOR_BASE | 0u));
    assert(s_hooks.iack(b, 1) == (VECTOR_BASE | 3u));
    /* FDD と同時でも後に受け付ける */
    b->ioi_request |= IOI_FDD_REQUEST;
    send(b, 'b');
    assert(s_hooks.iack(b, 1) == (VECTOR_BASE | 1u));
    assert(requested(b));
    x68k_bus_reset_peripheral(b);
    assert(!requested(b) && ready(b));
    assert(x68k_bus_printer_pending(b) == 2); /* RESET は未送信分を保つ */
    /* ストローブを下げた途中の RESET は、次の 1 の書き込みで出力しない */
    wr(b, PRN_STROBE_ADDR, 0);
    x68k_bus_reset_peripheral(b);
    wr(b, PRN_STROBE_ADDR, 1);
    assert(x68k_bus_printer_pending(b) == 2);
    x68k_bus_destroy(b);
}

int main(void) {
    test_unconfigured();
    test_strobe();
    test_ready_reserve_and_full();
    test_interrupt();
    puts("printer_port_test: OK");
    return 0;
}
