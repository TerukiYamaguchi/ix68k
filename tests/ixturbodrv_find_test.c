/* ixturbodrv の常駐検出の境界条件。ゲストの主記憶を配列で代用して find.c を動かす。 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FAKE_MEMORY 0x00100000u /* 主記憶 1 MB */
#define SRAM_SIZE_AT 0x00ED0008u

static uint32_t memory_size;
/* 4 バイト境界に置く。番地はゲストと同じ値を使う */
static uint32_t fake[FAKE_MEMORY / 4];

static const void *fake_at(uint32_t a) {
    if (a == SRAM_SIZE_AT)
        return &memory_size;
    return (const char *)fake + a;
}

#define IX_AT(a)      fake_at(a)
#define IX_ADDRESS(p) ((uint32_t)((const char *)(p) - (const char *)fake))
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

static const struct ix_layout LAYOUT = {IX_STRATEGY_OFFSET, IX_INTERRUPT_OFFSET, 0x600u};

static struct ix_device *at(uint32_t a) {
    return (struct ix_device *)((char *)fake + a);
}

static void put_long(uint32_t a, uint32_t v) {
    memcpy((char *)fake + a, &v, sizeof(v));
}

/* NUL を含めて count 個の連なりを作り、末尾の番地を返す */
static uint32_t make_chain(int count) {
    memset(fake, 0, sizeof(fake));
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

static enum ix_find_result find(void) {
    struct ix_device *dev, *head, *tail;
    count = 0;
    return ix_find(&LAYOUT, &dev, &head, &tail, &count);
}

static void test_memory_size(void) {
    make_chain(3);
    CHECK(find() == IX_ABSENT && count == 3);
    memory_size = 0;
    CHECK(find() == IX_UNKNOWN);
    memory_size = MEMORY_MIN - 2;
    CHECK(find() == IX_UNKNOWN);
    memory_size = MEMORY_MAX + 2;
    CHECK(find() == IX_UNKNOWN);
}

static void test_chain_length(void) {
    /* 既存 255 個: 足せて、足した後も見つかる */
    uint32_t tail = make_chain(IX_CHAIN_MAX - 1);
    CHECK(find() == IX_ABSENT && count == 255);
    CHECK(ix_chain_has_room(count));
    make_resident(RESIDENT_AT, IX_FORM_DEVICE);
    at(tail)->next = RESIDENT_AT;
    CHECK(find() == IX_FOUND && count == 256);

    /* 既存 256 個: 足せない */
    tail = make_chain(IX_CHAIN_MAX);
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

static void test_truncated_header(void) {
    for (uint32_t rest = MAGIC_SIZE; rest < IDENT_SIZE; rest += 2) {
        uint32_t tail = make_chain(3);
        uint32_t a = FAKE_MEMORY - rest;
        make_header(a);
        put_long(a + HEADER_SIZE, IX_MAGIC);
        at(tail)->next = a;
        CHECK(find() == IX_UNKNOWN);
    }
    /* 署名まで収まらないヘッダは無関係 */
    uint32_t tail = make_chain(3);
    make_header(FAKE_MEMORY - HEADER_SIZE);
    at(tail)->next = FAKE_MEMORY - HEADER_SIZE;
    CHECK(find() == IX_ABSENT);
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
}

int main(void) {
    test_memory_size();
    test_chain_length();
    test_broken_chain();
    test_truncated_header();
    test_resident();
    if (failures)
        return 1;
    puts("ixturbodrv find: OK");
    return 0;
}
