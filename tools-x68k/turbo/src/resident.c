/* 常駐部の C の処理。文字列定数や静的変数を持たないこと（常駐範囲の外に置かれる）。 */
#include "drv.h"

void ix_try_activate(const uint8_t *psp);
void ix_on_exit(const uint8_t *psp, int may_remove);

/* _GETPDB の値から実行パスとファイル名までの位置 */
#define PSP_EXE_PATH 0x70
#define PSP_EXE_NAME 0xB4

static void set_request(uint8_t v) {
    *(volatile uint8_t *)TURBO_REG_REQUEST = v;
}

void ix_try_activate(const uint8_t *psp) {
    struct ix_work *w = &ix_header.work;
    if (w->active || !ix_match(w->entries, w->count, (const char *)psp + PSP_EXE_PATH,
                               (const char *)psp + PSP_EXE_NAME))
        return;
    w->active = (uint32_t)psp;
    set_request(1);
}

struct ix_device *ix_find_prev(struct ix_device *head, const struct ix_device *dev) {
    struct ix_device *p = head;
    for (int i = 0; i < IX_CHAIN_MAX && p->next != IX_LINK_END; i++) {
        if (p->next == (uint32_t)dev)
            return p;
        p = (struct ix_device *)p->next;
    }
    return 0;
}

void ix_remove(struct ix_device *dev, struct ix_device *prev) {
    struct ix_work *w = &dev->work;
    for (int i = 0; i < IX_VEC_COUNT; i++) {
        /* ix_vector() の表は常駐範囲の外に置かれ得るので、ここでは番号を直接使う */
        uint32_t number = i == IX_VEC_EXEC ? 0x4Bu : i == IX_VEC_EXIT ? 0x00u
                        : i == IX_VEC_EXIT2 ? 0x4Cu : 0x31u;
        *(volatile uint32_t *)(DOS_VECTOR_TABLE + number * 4u) = w->old[i];
    }
    set_request(0);
    w->active = 0;
    w->owner = 0;
    if (prev)
        prev->next = dev->next;
}

void ix_on_exit(const uint8_t *psp, int may_remove) {
    struct ix_work *w = &ix_header.work;
    if (w->active == (uint32_t)psp) {
        set_request(0);
        w->active = 0;
    }
    /* _KEEPPR の前に、先に常駐した別の処理で中断された場合。解放される前に取り消す */
    if (may_remove && w->owner == (uint32_t)psp) {
        uint16_t sr = ix_irq_off();
        ix_remove(&ix_header, ix_find_prev((struct ix_device *)w->nul, &ix_header));
        ix_irq_restore(sr);
    }
}
