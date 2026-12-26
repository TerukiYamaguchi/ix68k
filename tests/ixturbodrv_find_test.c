/* ixturbodrv の常駐検出の境界条件。ゲストの主記憶を配列で代用して find.c を動かす。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FAKE_MEMORY 0x00100000u /* 主記憶 1 MB */
#define SRAM_SIZE_AT 0x00ED0008u

static uint32_t memory_size;
/* 申告する容量より先にも領域を持ち、範囲外を読んだことが結果に出るようにする。
 * 型のない領域として確保する。番地はゲストと同じ値を使う */
#define FAKE_ALLOCATED (FAKE_MEMORY + 0x1000u)
static char *fake;

static const void *fake_at(uint32_t a) {
    if (a == SRAM_SIZE_AT)
        return &memory_size;
    return fake + a;
}

/* 2 バイト境界の番地もあるので、語は写して読む */
static uint32_t fake_long(uint32_t a) {
    uint32_t v;
    memcpy(&v, fake_at(a), sizeof(v));
    return v;
}

#define IX_AT(a)      fake_at(a)
#define IX_ADDRESS(p) ((uint32_t)((const char *)(p) - fake))
#define IX_LONG(a)    fake_long(a)
#pragma pack(push, 2) /* m68k と同じく 2 バイト境界に詰める */
#include "find.c"
#pragma pack(pop)

int _dos_vernum(void) {
    return HUMAN302_VERSION;
}

static int failures;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);   \
            failures++;                                           \
        }                                                         \
    } while (0)

#define CHAIN_BASE   0x00020000u
#define CHAIN_STEP   0x40u
#define RESIDENT_AT  0x00040000u
#define BLOCK_HEADER 0x100u

static const struct ix_layout LAYOUT = {IX_STRATEGY_OFFSET, IX_INTERRUPT_OFFSET, 0x1000u};

static struct ix_device *at(uint32_t a) {
    return (struct ix_device *)(fake + a);
}

static void put_long(uint32_t a, uint32_t v) {
    memcpy(fake + a, &v, sizeof(v));
}

/* NUL を含めて count 個の連なりを作り、末尾の番地を返す */
static uint32_t make_chain(int count) {
    memset(fake, 0, FAKE_ALLOCATED);
    memory_size = FAKE_MEMORY;
    uint32_t a = HUMAN302_NUL;
    at(a)->attr = NUL_ATTR;
    /* find_nul() は名前を語で比べる。ホストのバイト順に合わせて語で書く */
    put_long(a + 14, NAME_WORD0);
    put_long(a + 18, NAME_WORD1);
    for (int i = 1; i < count; i++) {
        uint32_t next = CHAIN_BASE + (uint32_t)i * CHAIN_STEP;
        at(a)->next = next;
        a = next;
    }
    at(a)->next = IX_LINK_END;
    return a;
}

/* ヘッダだけを a に書く。連なりへはつながない */
static void make_header(uint32_t a) {
    struct ix_device *d = at(a);
    d->next = IX_LINK_END;
    d->attr = IX_DEVICE_ATTR;
    memcpy(d->name, "IXTURBO ", 8);
}

static void make_resident(uint32_t a, uint16_t form) {
    make_header(a);
    struct ix_device *d = at(a);
    d->strategy = a + LAYOUT.strategy;
    d->interrupt = a + LAYOUT.interrupt;
    d->work.magic = IX_MAGIC;
    d->work.version = IX_VERSION;
    d->work.form = form;
    if (form == IX_FORM_COMMAND) {
        put_long(a - BLOCK_HEADER + 4, 0xFF000000u);
        put_long(a - BLOCK_HEADER + 8, a + LAYOUT.length);
    }
}

static int count;
static struct ix_device *found_dev, *found_head, *found_tail;

static enum ix_find_result find_with(const struct ix_layout *layout) {
    count = 0;
    found_dev = found_head = found_tail = NULL;
    return ix_find(layout, &found_dev, &found_head, &found_tail, &count);
}

static enum ix_find_result find(void) {
    return find_with(&LAYOUT);
}

static void test_memory_size(void) {
    make_chain(3);
    CHECK(find() == IX_ABSENT && count == 3);
    memory_size = MEMORY_MAX; /* 上限ちょうどは走査する（3 個とも確保した範囲にある） */
    CHECK(find() == IX_ABSENT && count == 3);
    memory_size = 0;
    CHECK(find() == IX_UNKNOWN);
    memory_size = MEMORY_MIN - 2;
    CHECK(find() == IX_UNKNOWN);
    memory_size = MEMORY_MAX + 2;
    CHECK(find() == IX_UNKNOWN);
}

static void test_chain_length(void) {
    /* 既存 255 個: 足せて、足した後も対象と直前が分かり、外すと元に戻る。
     * 外す処理（resident.c）はゲスト専用なので、ここでは同じ付け替えをする */
    make_chain(IX_CHAIN_MAX - 1);
    CHECK(find() == IX_ABSENT && count == 255);
    CHECK(ix_chain_has_room(count));
    CHECK(found_head == at(HUMAN302_NUL));
    struct ix_device *prev = found_tail;
    make_resident(RESIDENT_AT, IX_FORM_DEVICE);
    prev->next = RESIDENT_AT;
    CHECK(find() == IX_FOUND && count == 256);
    CHECK(found_dev == at(RESIDENT_AT) && found_tail == found_dev);
    CHECK(prev->next == IX_ADDRESS(found_dev));
    prev->next = found_dev->next;
    CHECK(find() == IX_ABSENT && count == 255 && found_tail == prev);

    /* 既存 256 個: 足せない */
    make_chain(IX_CHAIN_MAX);
    CHECK(find() == IX_ABSENT && count == 256);
    CHECK(!ix_chain_has_room(count));

    /* 257 個はたどり切れない */
    make_chain(IX_CHAIN_MAX + 1);
    CHECK(find() == IX_UNKNOWN);
}

static void test_broken_chain(void) {
    uint32_t tail = make_chain(3);
    at(tail)->next = CHAIN_BASE + 1;
    CHECK(find() == IX_UNKNOWN);
    at(tail)->next = SCAN_START - 2;
    CHECK(find() == IX_UNKNOWN);
    at(tail)->next = FAKE_MEMORY - HEADER_SIZE + 2;
    CHECK(find() == IX_UNKNOWN);
    at(tail)->next = 0xFFFFFFFEu;
    CHECK(find() == IX_UNKNOWN);
}

/* 申告する容量の末尾まで rest バイトしかないヘッダ。中身は容量の外まで正しい常駐部にする。
 * 範囲の検査が抜けると、読めてしまって「常駐あり」になる */
static enum ix_find_result find_truncated(uint32_t rest) {
    /* 常駐の長さの検査では落ちないようにする */
    const struct ix_layout layout = {IX_STRATEGY_OFFSET, IX_INTERRUPT_OFFSET, MAGIC_SIZE};
    uint32_t tail = make_chain(3);
    /* 申告する容量（a + rest）は下限より上にする。ヘッダの番地は偶数 */
    uint32_t a = FAKE_MEMORY + 0x100u - rest - (rest & 1u);
    make_resident(a, IX_FORM_DEVICE);
    at(a)->strategy = a + layout.strategy;
    at(a)->interrupt = a + layout.interrupt;
    at(tail)->next = a;
    memory_size = a + rest;
    return find_with(&layout);
}

static void test_truncated_header(void) {
    /* 署名まで収まらないヘッダは無関係 */
    for (uint32_t rest = HEADER_SIZE; rest < MAGIC_SIZE; rest++)
        CHECK(find_truncated(rest) == IX_ABSENT);
    /* 署名は読めるが版と形が読めなければ判定できない */
    for (uint32_t rest = MAGIC_SIZE; rest < IDENT_SIZE; rest++)
        CHECK(find_truncated(rest) == IX_UNKNOWN);
    CHECK(find_truncated(IDENT_SIZE) == IX_FOUND);
}

static void test_resident(void) {
    uint32_t tail = make_chain(3);
    at(tail)->next = RESIDENT_AT;
    make_header(RESIDENT_AT);
    CHECK(find() == IX_ABSENT); /* 同名で署名がない */

    make_resident(RESIDENT_AT, IX_FORM_COMMAND);
    CHECK(find() == IX_FOUND);
    put_long(RESIDENT_AT - BLOCK_HEADER + 4, 0); /* 常駐ブロックではない */
    CHECK(find() == IX_UNKNOWN);

    make_resident(RESIDENT_AT, IX_FORM_DEVICE);
    at(RESIDENT_AT)->work.version = IX_VERSION + 1;
    CHECK(find() == IX_UNKNOWN);

    make_resident(RESIDENT_AT, IX_FORM_DEVICE);
    make_resident(RESIDENT_AT + 0x1000, IX_FORM_DEVICE);
    at(RESIDENT_AT)->next = RESIDENT_AT + 0x1000;
    CHECK(find() == IX_UNKNOWN); /* 2 個 */

    /* 作業域が小さかった版の strategy と interrupt の位置は、版違いとして扱う */
    at(RESIDENT_AT)->next = IX_LINK_END;
    make_resident(RESIDENT_AT, IX_FORM_DEVICE);
    at(RESIDENT_AT)->strategy = RESIDENT_AT + 0x340u;
    at(RESIDENT_AT)->interrupt = RESIDENT_AT + 0x348u;
    CHECK(find() == IX_UNKNOWN);
}

int main(void) {
    fake = malloc(FAKE_ALLOCATED);
    if (!fake)
        return 1;
    test_memory_size();
    test_chain_length();
    test_broken_chain();
    test_truncated_header();
    test_resident();
    free(fake);
    if (failures)
        return 1;
    puts("ixturbodrv find: OK");
    return 0;
}
