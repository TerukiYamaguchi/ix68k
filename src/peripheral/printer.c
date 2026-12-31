#include "peripheral/printer.h"

#include <stdio.h>

void printer_reset(printer_t *p) {
    p->data = 0;
    p->strobe = 1;
}

int printer_write_strobe(printer_t *p, uint8_t val) {
    const uint8_t strobe = val & 1u;
    const int rose = strobe && !p->strobe;
    p->strobe = strobe;
    if (!rose || !p->attached)
        return 0;
    if (p->count == PRINTER_BUF_SIZE) {
        if (!p->overflow_logged) {
            fprintf(stderr, "printer: バッファが満杯のため出力を捨てます\n");
            p->overflow_logged = 1;
        }
        return 0;
    }
    p->buf[(p->head + p->count) % PRINTER_BUF_SIZE] = p->data;
    p->count++;
    return 1;
}

int printer_ready(const printer_t *p) {
    return p->attached && p->usable && PRINTER_BUF_SIZE - p->count > PRINTER_BUF_RESERVE;
}

int printer_peek(const printer_t *p, uint8_t *out, int max) {
    int n = 0;
    for (; n < max && (uint32_t)n < p->count; n++)
        out[n] = p->buf[(p->head + (uint32_t)n) % PRINTER_BUF_SIZE];
    return n;
}

void printer_consume(printer_t *p, int n) {
    if (n <= 0)
        return;
    const uint32_t done = (uint32_t)n < p->count ? (uint32_t)n : p->count;
    p->head = (p->head + done) % PRINTER_BUF_SIZE;
    p->count -= done;
}
