#ifndef IX68K_PERIPHERAL_TURBO_H
#define IX68K_PERIPHERAL_TURBO_H

/*
 * ゲストから実行速度を切り替えるレジスタ（$EA2000-$EA200F、Issue #20）。
 * 仕様は docs/ix68k-internals/design/turbo_design.md。
 */

#include <stdbool.h>
#include <stdint.h>

#define TURBO_BASE 0xEA2000u
#define TURBO_END  0xEA2010u

/* TURBO_BASE からのオフセット */
#define TURBO_REG_ID      0x0u /* .l 識別値 */
#define TURBO_REG_VERSION 0x4u /* .w 仕様の版 */
#define TURBO_REG_MODE    0x6u /* .b モード */
#define TURBO_REG_REQUEST 0x7u /* .b 自動モードでの最速の要求 */
#define TURBO_REG_STATE   0x8u /* .b いま最速か */

#define TURBO_ID      0x54555242u /* 'TURB' */
#define TURBO_VERSION 1u

#define TURBO_MODE_AUTO 0u
#define TURBO_MODE_ON   1u
#define TURBO_MODE_OFF  2u

typedef struct {
    uint8_t mode;        /* ゲストの指定。リセットで AUTO */
    uint8_t request;     /* 常駐などの要求。AUTO のときだけ効く。リセットで 0 */
    uint8_t host;        /* ホスト（MCP の SPEED）の指定。リセットでは変えない */
    uint8_t boot;        /* 起動時の最速。最初の行入力かモードの有効な書き込みで 0 */
    uint8_t boot_config; /* 設定 turbo_boot。起動とリセット操作で boot へ写す */
} turbo_t;

static inline void turbo_reset_guest(turbo_t *t) {
    t->mode = TURBO_MODE_AUTO;
    t->request = 0;
}

/* 起動とリセット操作で呼ぶ。CPU の RESET 命令では呼ばない。 */
static inline void turbo_arm_boot(turbo_t *t) {
    t->boot = t->boot_config;
}

/* 起動の完了（最初の行入力）で呼ぶ。 */
static inline void turbo_end_boot(turbo_t *t) {
    t->boot = 0;
}

static inline bool turbo_active(const turbo_t *t) {
    return t->host || t->boot || t->mode == TURBO_MODE_ON ||
           (t->mode == TURBO_MODE_AUTO && t->request);
}

static inline uint8_t turbo_reg_read8(const turbo_t *t, uint32_t off) {
    if (off < TURBO_REG_VERSION)
        return (uint8_t)(TURBO_ID >> (8u * (TURBO_REG_VERSION - 1u - off)));
    if (off == TURBO_REG_VERSION)
        return (uint8_t)(TURBO_VERSION >> 8);
    if (off == TURBO_REG_VERSION + 1u)
        return (uint8_t)TURBO_VERSION;
    if (off == TURBO_REG_MODE)
        return t->mode;
    if (off == TURBO_REG_REQUEST)
        return t->request;
    if (off == TURBO_REG_STATE)
        return turbo_active(t) ? 1u : 0u;
    return 0u;
}

/* 範囲外の値と、読み出し専用の番地への書き込みは無視する。 */
static inline void turbo_reg_write8(turbo_t *t, uint32_t off, uint8_t val) {
    if (off == TURBO_REG_MODE && val <= TURBO_MODE_OFF) {
        t->mode = val;
        t->boot = 0;
    } else if (off == TURBO_REG_REQUEST && val <= 1u)
        t->request = val;
}

#endif /* IX68K_PERIPHERAL_TURBO_H */
