/*
 * プリンタポート ($E8C001 データ / $E8C003 ストローブ)。
 * ゲストが出力したバイト列をリングバッファに積み、ホストが取り出す。
 * プリンタ本体は再現しない。READY と割り込みは x68k_bus.c (IOI) が扱う。
 */
#ifndef IX68K_PRINTER_H
#define IX68K_PRINTER_H

#include <stdint.h>

#define PRINTER_BUF_SIZE    0x10000u
/* READY=1 を読んだ後にストローブするまでの間の切断や、割り込みとの競合で
 * 受理済みのバイトを失わないための予備枠。 */
#define PRINTER_BUF_RESERVE 16u

typedef struct {
    uint8_t data;
    uint8_t strobe;   /* $E8C003 bit0 */
    uint8_t attached; /* 1=出力先の指定あり */
    uint8_t usable;   /* 1=出力先が使える（TCP 接続中・ファイル書き込み可） */
    uint8_t overflow_logged;
    uint32_t head, count;
    uint8_t buf[PRINTER_BUF_SIZE];
} printer_t;

/* 生成時と RESET 時。出力は起こさず、出力先と未送信分は保つ。 */
void printer_reset(printer_t *p);
/* $E8C003 への書き込み。bit0 の 0→1 でデータを受け取ったら 1。 */
int printer_write_strobe(printer_t *p, uint8_t val);
int printer_ready(const printer_t *p);
/* 未送信分の先頭を最大 max バイト写す（取り除かない）。 */
int printer_peek(const printer_t *p, uint8_t *out, int max);
/* 送れた分を先頭から取り除く。 */
void printer_consume(printer_t *p, int n);

#endif
