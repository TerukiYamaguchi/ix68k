/* KEY CHECK / KEY WAIT の入力待ち判定（Issue #24）の単体試験。ROM は合成する。 */
#undef NDEBUG
#include "mcp/key_wait.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define ROM_BASE 0xFE0000u
#define ROM_SIZE 0x20000u
#define RAM_SIZE 0x2000u
#define STACK 0xF00u
#define HEAD 0xFF6368u
#define PEEK (HEAD + 0x18u)
#define LEVEL STACK

typedef struct {
    uint8_t rom[ROM_SIZE];
    uint8_t ram[RAM_SIZE];
    uint32_t pc, a7, rx;
    int supervisor, busy, mask, format;
    /* 論理番地の 1 バイトを ROM と違う値にする（別の割り当ての模擬）。0 なら無効 */
    uint32_t patched;
    /* 1 なら OS ワーク $1C08 が読めない */
    int no_dos;
} fake_t;

static fake_t f;
static key_wait_t kw;

static uint8_t rom_byte(void *ctx, uint32_t addr) {
    (void)ctx;
    return addr >= ROM_BASE && addr < ROM_BASE + ROM_SIZE ? f.rom[addr - ROM_BASE] : 0;
}
static int read_code(void *ctx, uint32_t addr, uint8_t *buf, uint32_t len) {
    for (uint32_t i = 0; i < len; i++)
        buf[i] = (uint8_t)(rom_byte(ctx, addr + i) ^ (f.patched == addr + i ? 0xFF : 0));
    return 0;
}
static int read_data(void *ctx, uint32_t addr, uint8_t *buf, uint32_t len) {
    (void)ctx;
    if (addr + len > RAM_SIZE || (f.no_dos && addr == 0x1C08))
        return -1;
    memcpy(buf, f.ram + addr, len);
    return 0;
}
static uint32_t get_pc(void *ctx) {
    (void)ctx;
    return f.pc;
}
static uint32_t get_a7(void *ctx) {
    (void)ctx;
    return f.a7;
}
static int get_supervisor(void *ctx) {
    (void)ctx;
    return f.supervisor;
}
static int irq_mask(void *ctx) {
    (void)ctx;
    return f.mask;
}
static int format_frame(void *ctx) {
    (void)ctx;
    return f.format;
}
static uint32_t rx_count(void *ctx) {
    (void)ctx;
    return f.rx;
}
static int input_busy(void *ctx) {
    (void)ctx;
    return f.busy;
}
static const key_wait_env_t env = {.rom_byte = rom_byte,
                                   .read_code = read_code,
                                   .read_data = read_data,
                                   .pc = get_pc,
                                   .a7 = get_a7,
                                   .supervisor = get_supervisor,
                                   .irq_mask = irq_mask,
                                   .format_frame = format_frame,
                                   .rx_count = rx_count,
                                   .input_busy = input_busy};

static void put(uint32_t addr, const char *bytes, size_t len) {
    memcpy(f.rom + (addr - ROM_BASE), bytes, len);
}
#define PUT(addr, s) put(addr, s, sizeof(s) - 1)

static void put_long(uint32_t addr, uint32_t value) {
    for (int i = 0; i < 4; i++)
        f.ram[addr + i] = (uint8_t)(value >> (24 - 8 * i));
}

static void setup(int word_form) {
    memset(&f, 0, sizeof(f));
    f.supervisor = 1;
    f.pc = 0x10000;
    if (word_form) {
        PUT(HEAD, "\x61\x12\x48\x40\x67\xFA\x42\x40\x21\xC8\x08\x18\x53\x78\x08\x12\x48\x40\x4E\x75");
        PUT(HEAD + 0x14, "\x42\x80\x4A\x78\x08\x12\x67\x00\x4E\x75");
    } else {
        PUT(HEAD, "\x61\x16\x48\x40\x67\xFA\x42\x40\x23\xC8\x00\x00\x08\x18\x53\x79"
                  "\x00\x00\x08\x12\x48\x40\x4E\x75");
        PUT(HEAD + 0x18, "\x42\x80\x4A\x79\x00\x00\x08\x12\x67\x00\x4E\x75");
    }
    f.a7 = LEVEL;
    put_long(STACK, HEAD + 2);
    key_wait_init(&kw, &env);
}

static void sample_at(uint32_t pc, uint32_t a7) {
    f.pc = pc;
    f.a7 = a7;
    key_wait_sample(&kw, &env);
}
/* 待ちと無関係な番地（A7 は L より下）から問い合わせる。 */
static int waiting(void) {
    f.pc = 0x10000;
    f.a7 = LEVEL - 0x40;
    return key_wait_is_waiting(&kw, &env);
}
/* L の下に、pc で中断した例外フレームを積む。 */
static void push_frame(uint32_t level, uint32_t pc) {
    put_long(level - (f.format ? 6u : 4u), pc);
}

static void test_search(void) {
    for (int word = 0; word < 2; word++) {
        setup(word);
        assert(kw.loop_head == HEAD);
        assert(kw.peek_start == HEAD + (word ? 0x14u : 0x18u));
    }
    setup(0);
    memcpy(f.rom, f.rom + (HEAD - ROM_BASE), 64); /* 2 か所一致 */
    key_wait_init(&kw, &env);
    assert(kw.loop_head == 0);
    setup(0);
    PUT(HEAD + 1, "\x00");
    key_wait_init(&kw, &env);
    assert(kw.loop_head == 0);
    setup(0);
    PUT(PEEK, "\x70\x00"); /* 覗く処理の先頭が違う */
    key_wait_init(&kw, &env);
    assert(kw.loop_head == 0);
    setup(0);
    PUT(HEAD + 0x22, "\x4E\x71"); /* rts がない */
    key_wait_init(&kw, &env);
    assert(kw.loop_head == 0);
}

static void test_wait_loop(void) {
    setup(0);
    assert(!waiting());
    /* 現在の PC がループ内。割り込みマスクは問わない */
    f.mask = 1;
    f.pc = HEAD + 4;
    assert(key_wait_is_waiting(&kw, &env));
    /* 覗く処理は、待ちループから呼ばれたときだけ */
    f.pc = PEEK;
    f.a7 = LEVEL;
    assert(key_wait_is_waiting(&kw, &env));
    put_long(STACK, 0xFF3666);
    assert(!key_wait_is_waiting(&kw, &env));
}

static void test_interrupted(void) {
    for (int format = 0; format < 2; format++) {
        /* 本体を中断 */
        setup(0);
        f.format = format;
        sample_at(HEAD, LEVEL);
        push_frame(LEVEL, HEAD + 2);
        assert(waiting());
        push_frame(LEVEL, 0x10000);
        assert(!waiting());
        /* 覗く処理を中断 */
        setup(0);
        f.format = format;
        put_long(LEVEL - 4, HEAD + 2);
        sample_at(PEEK, LEVEL - 4);
        push_frame(LEVEL - 4, PEEK + 2);
        assert(waiting());
    }
    /* 戻った後は、古いフレームが残っていても使わない */
    setup(0);
    sample_at(HEAD, LEVEL);
    push_frame(LEVEL, HEAD + 2);
    sample_at(0x10000, LEVEL);
    assert(!waiting());
    /* ユーザーモードに戻った */
    setup(0);
    sample_at(HEAD, LEVEL);
    push_frame(LEVEL, HEAD + 2);
    f.supervisor = 0;
    sample_at(0x10000, LEVEL - 8);
    f.supervisor = 1;
    assert(!waiting());
    /* 受信の後は、ループ内をもう一度観測するまで中断の判定をしない */
    setup(0);
    sample_at(HEAD, LEVEL);
    push_frame(LEVEL, HEAD + 2);
    assert(waiting());
    f.rx++;
    assert(!waiting());
    sample_at(HEAD, LEVEL);
    assert(waiting());
}

static void test_exclusions(void) {
    setup(0);
    sample_at(HEAD, LEVEL);
    push_frame(LEVEL, HEAD + 2);
    f.ram[0x813] = 1; /* キーバッファに 1 件 */
    assert(!waiting());
    f.ram[0x813] = 0;
    assert(waiting()); /* 未処理の入力がある間も、観測は保持する */
    f.busy = 1;
    assert(!waiting());
    f.busy = 0;
    put_long(0x818, 0x81E); /* 読み出し位置が進んだ */
    assert(!waiting());

    sample_at(HEAD, LEVEL);
    key_wait_discard(&kw);
    assert(!waiting());

    setup(0);
    sample_at(HEAD, LEVEL);
    push_frame(LEVEL, HEAD + 2);
    f.patched = HEAD + 8; /* 成立後に割り当てが変わった */
    assert(!waiting());
}

static void set_dos(uint32_t depth, uint32_t number) {
    f.ram[0x1C08] = (uint8_t)(depth >> 8);
    f.ram[0x1C09] = (uint8_t)depth;
    f.ram[0x1C0A] = (uint8_t)number;
}
/* 外側の DOS コールを発行し、深さ 1 で覗くところまで進める。 */
static void enter_call(uint16_t opword) {
    set_dos(0, 0);
    key_wait_linef(&kw, &env, opword);
    set_dos(1, opword & 0xFF);
}
static void peek(void) {
    sample_at(PEEK, LEVEL - 8);
}
/* 覗いた後、ループ外へ戻る（A の観測を残さない）。 */
static void leave(void) {
    sample_at(0x10000, LEVEL);
}
static int dos_waiting(void) {
    put_long(LEVEL - 8, 0xFF3666); /* 覗く処理は _B_KEYSNS からの呼び出し */
    peek();
    leave();
    return waiting();
}

static void test_dos_call(void) {
    static const uint16_t inputs[] = {0xFF01, 0xFF07, 0xFF08, 0xFF0A, 0xFF1A};
    for (size_t i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++) {
        setup(0);
        enter_call(inputs[i]);
        assert(!waiting()); /* 覗くまで不成立 */
        assert(dos_waiting());
    }
    /* 対象外の番号と、命令語の上位が違うもの */
    static const uint16_t others[] = {0xFF09, 0xFF1C, 0xFF3F, 0xFE0A};
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        setup(0);
        enter_call(others[i]);
        assert(!dos_waiting());
    }
    /* 発行を観測していない（別の OS が同じ番地を使っている） */
    setup(0);
    set_dos(1, 0x0A);
    assert(!dos_waiting());

    setup(0);
    enter_call(0xFF0A);
    set_dos(0, 0x0A); /* _KEEPPR の後は番号だけが残る */
    assert(!dos_waiting());

    /* 入れ子の呼び出しは外側の記録を消さない */
    setup(0);
    enter_call(0xFF0A);
    assert(dos_waiting());
    set_dos(1, 0x0A);
    key_wait_linef(&kw, &env, 0xFF01);
    assert(waiting());

    /* 次の要求の前の覗きは使わない */
    set_dos(0, 0);
    key_wait_linef(&kw, &env, 0xFF07);
    set_dos(1, 0x07);
    assert(!waiting());

    /* 入力の世代が変わった後は、覗くまで不成立 */
    setup(0);
    enter_call(0xFF0A);
    assert(dos_waiting());
    f.rx++;
    assert(!waiting());
    assert(dos_waiting());

    /* 割り込みハンドラの覗き（マスクが上がっている）は数えない */
    setup(0);
    enter_call(0xFF07);
    f.mask = 6;
    assert(!dos_waiting());

    /* 発行履歴の保存と復元 */
    setup(0);
    enter_call(0xFF0A);
    const uint32_t history = key_wait_history(&kw);
    key_wait_reset(&kw);
    set_dos(1, 0x0A);
    assert(!dos_waiting());
    key_wait_set_history(&kw, history);
    assert(dos_waiting());
}

/* KEY UP と次の KEY DOWN を続けて受信し、2 バイト目が FIFO に残る順序。
 * A（待ちループ）と D（DOS コール中の覗き）を別々に確かめる。 */
static void test_pending_byte_loop(void) {
    setup(0);
    f.rx += 2;
    f.busy = 1; /* 1 バイト目を読んで戻ったが、2 バイト目が未読 */
    sample_at(HEAD, LEVEL);
    push_frame(LEVEL, HEAD + 2);
    f.busy = 0; /* 2 バイト目を読んだ。キーバッファに積む前 */
    assert(!waiting());
    f.ram[0x813] = 1; /* 積んだ */
    assert(!waiting());
    f.ram[0x813] = 0; /* 取り出した */
    put_long(0x818, 0x81E);
    assert(!waiting());
    sample_at(HEAD, LEVEL);
    assert(waiting());
}
static void test_pending_byte_dos(void) {
    setup(0);
    enter_call(0xFF0A);
    f.rx += 2;
    f.busy = 1;
    put_long(LEVEL - 8, 0xFF3666); /* 覗く処理は _B_KEYSNS からの呼び出し */
    peek();
    leave();
    f.busy = 0;
    assert(!waiting());
    f.ram[0x813] = 1;
    assert(!waiting());
    f.ram[0x813] = 0;
    put_long(0x818, 0x81E);
    assert(!waiting());
    assert(dos_waiting());
}

/* 発行時に深さが読めなくても、前の要求の覗きは引き継がない。 */
static void test_depth_unreadable(void) {
    setup(0);
    enter_call(0xFF0A);
    assert(dos_waiting());
    f.no_dos = 1;
    key_wait_linef(&kw, &env, 0xFF0A);
    f.no_dos = 0;
    assert(!waiting());
}

int main(void) {
    test_pending_byte_loop();
    test_pending_byte_dos();
    test_depth_unreadable();
    test_search();
    test_wait_loop();
    test_interrupted();
    test_exclusions();
    test_dos_call();
    puts("key_wait_test: OK");
    return 0;
}
