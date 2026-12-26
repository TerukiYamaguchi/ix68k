/* ixturbodrv の常駐部の形。head.S の定数と一致させる。 */
#ifndef IXTURBO_DRV_H
#define IXTURBO_DRV_H

#include <stddef.h>
#include <stdint.h>

#include "conf.h"

/* 改名に備え、名前はここと head.S のデバイス名で定義する */
#define DRV_NAME   "ixturbodrv"
#define DRV_CONFIG "ixturbodrv.cnf"

#define TURBO_BASE        0x00EA2000u
#define TURBO_REG_ID      (TURBO_BASE + 0x0u)
#define TURBO_REG_VERSION (TURBO_BASE + 0x4u)
#define TURBO_REG_MODE    (TURBO_BASE + 0x6u)
#define TURBO_REG_REQUEST (TURBO_BASE + 0x7u)
#define TURBO_REG_STATE   (TURBO_BASE + 0x8u)
#define TURBO_ID          0x54555242u /* 'TURB' */
#define TURBO_MIN_VERSION 1u

#define IX_MAGIC   0x49585444u /* 'IXTD' */
#define IX_VERSION 1u

#define IX_FORM_DEVICE 0u
#define IX_FORM_COMMAND 1u

/* 差し替える DOS コール。old[] の添字と対応する */
enum { IX_VEC_EXEC, IX_VEC_EXIT, IX_VEC_EXIT2, IX_VEC_KEEPPR, IX_VEC_COUNT };

#define DOS_VECTOR_TABLE 0x1800u

struct ix_work {
    uint32_t magic;
    uint16_t version;
    uint16_t form;
    uint32_t old[IX_VEC_COUNT];
    uint32_t owner;  /* コマンドで常駐させたプロセス */
    uint32_t active; /* 最速にした対象のプロセス。0 はなし */
    uint32_t nul;    /* デバイスの連なりの先頭 */
    uint32_t request_header;
    uint16_t count;
    struct ix_entry entries[IX_MAX_ENTRIES];
};

struct ix_device {
    uint32_t next;
    uint16_t attr;
    uint32_t strategy;
    uint32_t interrupt;
    char name[8];
    struct ix_work work;
} __attribute__((packed, aligned(2)));

_Static_assert(offsetof(struct ix_device, work) == 22, "work offset");
_Static_assert(sizeof(struct ix_work) == 2858, "work size (head.S WORK_SIZE)");

#define IX_DEVICE_ATTR 0x8000u
#define IX_LINK_END    0xFFFFFFFFu
#define IX_CHAIN_MAX   256

extern struct ix_device ix_header;
extern char ix_strategy[], ix_interrupt[], ix_resident_end[];
extern char ix_exec_hook[], ix_exit_hook[], ix_exit2_hook[], ix_keeppr_hook[];

#ifdef __m68k__ /* ホストの試験では使わない */
/* 現在の割り込みマスクを返して、割り込みを禁止する（スーパーバイザ専用） */
static inline uint16_t ix_irq_off(void) {
    uint16_t sr;
    __asm__ __volatile__("move.w %%sr,%0\n\tori.w #0x0700,%%sr" : "=d"(sr) : : "memory");
    return sr;
}

static inline void ix_irq_restore(uint16_t sr) {
    __asm__ __volatile__("move.w %0,%%sr" : : "d"(sr) : "memory", "cc");
}

static inline volatile uint32_t *ix_vector(int index) {
    static const uint8_t number[IX_VEC_COUNT] = {0x4B, 0x00, 0x4C, 0x31};
    return (volatile uint32_t *)(DOS_VECTOR_TABLE + number[index] * 4u);
}
#endif

/* 連なりで dev の直前にあるヘッダ。なければ 0 */
struct ix_device *ix_find_prev(struct ix_device *head, const struct ix_device *dev);

/* 4 本のベクタを戻し、prev があれば dev を連なりから外す。割り込み禁止のスーパーバイザで呼ぶ */
void ix_remove(struct ix_device *dev, struct ix_device *prev);

#endif
