/* 常駐している ixturbodrv の検出。デバイスの連なりを読むだけで、常駐部は呼ばない。 */
#ifndef IXTURBO_FIND_H
#define IXTURBO_FIND_H

#include "drv.h"

enum ix_find_result {
    IX_FOUND,
    IX_ABSENT,
    IX_UNKNOWN, /* 連なりが読めない、版が違う、複数ある */
};

/* 常駐部の形（自分の実行ファイルと同じ版の寸法）。ixturbo.x は常駐部を持たないので引数で渡す */
struct ix_layout {
    uint32_t strategy;  /* ヘッダからの位置 */
    uint32_t interrupt;
    uint32_t length;    /* 常駐の長さ */
};

#define IX_STRATEGY_OFFSET  (22u + sizeof(struct ix_work))
#define IX_INTERRUPT_OFFSET (IX_STRATEGY_OFFSET + 8u) /* strategy は 6 バイトの move.l と rts */

/* count 個の連なりに 1 個足しても、検出でたどれる数に収まるか */
static inline int ix_chain_has_room(int count) {
    return count < IX_CHAIN_MAX;
}

/* スーパーバイザで呼ぶ。*dev は IX_FOUND のとき、*tail（末尾）と *count（ヘッダの数）は
 * IX_UNKNOWN 以外で有効 */
enum ix_find_result ix_find(const struct ix_layout *layout, struct ix_device **dev,
                            struct ix_device **head, struct ix_device **tail, int *count);

#endif
