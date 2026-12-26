#include <x68k/dos.h>

#include "find.h"

#define SCAN_START       0x6800u
#define SCAN_END         0x10000u
#define SRAM_MEMORY_SIZE 0x00ED0008u
#define HEADER_SIZE      22u /* 次、属性、strategy、interrupt、名前 */
#define MAGIC_SIZE       (HEADER_SIZE + 4u) /* 署名まで */
#define IDENT_SIZE       (HEADER_SIZE + 8u) /* 署名、版、常駐の形まで */
#define MEMORY_MIN       0x00100000u /* 主記憶の容量として扱える範囲。外れたら走査しない */
#define MEMORY_MAX       0x00C00000u
#define NUL_ATTR         0x8024u
#define HUMAN302_VERSION 0x0302
#define HUMAN302_NUL     0xFA50u
#define NAME_WORD0       0x4E554C20u /* 'NUL ' */
#define NAME_WORD1       0x20202020u

/* ゲストの番地を読むポインタ。ホストの試験では偽の主記憶に差し替える */
#ifndef IX_AT
#define IX_AT(a)      ((const void *)(a))
#define IX_ADDRESS(p) ((uint32_t)(p))
#endif

static struct ix_device *find_nul(void) {
    for (uint32_t a = SCAN_START; a < SCAN_END; a += 2) {
        const struct ix_device *d = IX_AT(a);
        if (d->attr == NUL_ATTR && *(const uint32_t *)IX_AT(a + 14) == NAME_WORD0 &&
            *(const uint32_t *)IX_AT(a + 18) == NAME_WORD1) {
            if ((_dos_vernum() & 0xFFFF) == HUMAN302_VERSION && a != HUMAN302_NUL)
                return 0;
            return (struct ix_device *)IX_AT(a);
        }
    }
    return 0;
}

static int same_name(const char *name) {
    static const char expected[8] = {'I', 'X', 'T', 'U', 'R', 'B', 'O', ' '};
    for (int i = 0; i < 8; i++) {
        if (name[i] != expected[i])
            return 0;
    }
    return 1;
}

/* コマンドで常駐した形は、ヘッダの 256 バイト前が常駐ブロックの先頭 */
static int in_kept_block(uint32_t dev, uint32_t length) {
    uint32_t block = dev - 0x100;
    uint32_t parent = *(const uint32_t *)IX_AT(block + 4);
    uint32_t end = *(const uint32_t *)IX_AT(block + 8);
    return (parent >> 24) == 0xFF && end >= dev + length;
}

/* 1: 常駐部、0: 無関係、-1: 判定できない。読む範囲を確かめながら進む */
static int check_resident(uint32_t a, const struct ix_layout *layout, uint32_t memory) {
    const struct ix_device *d = IX_AT(a);
    if (d->attr != IX_DEVICE_ATTR || !same_name(d->name))
        return 0;
    if (memory - a < MAGIC_SIZE || d->work.magic != IX_MAGIC)
        return 0;
    if (memory - a < IDENT_SIZE || d->work.version != IX_VERSION || d->work.form > IX_FORM_COMMAND)
        return -1;
    if (d->strategy != a + layout->strategy || d->interrupt != a + layout->interrupt ||
        memory - a < layout->length)
        return -1;
    if (d->work.form == IX_FORM_COMMAND && !in_kept_block(a, layout->length))
        return -1;
    return 1;
}

enum ix_find_result ix_find(const struct ix_layout *layout, struct ix_device **dev,
                            struct ix_device **head, struct ix_device **tail, int *count) {
    uint32_t memory = *(const volatile uint32_t *)IX_AT(SRAM_MEMORY_SIZE);
    if (memory < MEMORY_MIN || memory > MEMORY_MAX)
        return IX_UNKNOWN;
    struct ix_device *d = find_nul();
    int found = 0;
    if (!d)
        return IX_UNKNOWN;
    *head = d;
    uint32_t address = IX_ADDRESS(d);
    for (int i = 0; i < IX_CHAIN_MAX; i++) {
        int r = check_resident(address, layout, memory);
        if (r < 0)
            return IX_UNKNOWN;
        if (r > 0) {
            *dev = d;
            found++;
        }
        if (d->next == IX_LINK_END) {
            *tail = d;
            *count = i + 1;
            if (found > 1)
                return IX_UNKNOWN;
            return found ? IX_FOUND : IX_ABSENT;
        }
        if ((d->next & 1) || d->next < SCAN_START || d->next > memory - HEADER_SIZE)
            break;
        address = d->next;
        d = (struct ix_device *)IX_AT(address);
    }
    return IX_UNKNOWN;
}
