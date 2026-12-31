/*
 * プリンタ出力の書き出し先（file:PATH / tcp:HOST:PORT）。
 * ホストの入出力は専用スレッドで行い、呼び出し側（フレーム処理）は待たない。
 * 出力先はプロセスに 1 つ。
 */
#ifndef IX68K_PRINTER_SINK_H
#define IX68K_PRINTER_SINK_H

#include <stddef.h>
#include <stdint.h>

/* 未送信分の持ち主。すべて呼び出し側のスレッドから呼ぶ。 */
typedef struct {
    int (*peek)(void *ctx, uint8_t *out, int max);
    void (*consume)(void *ctx, int n);
    int (*pending)(void *ctx);
    void *ctx;
} printer_source_t;

/* 出力先を開いてスレッドを始める。成功時 0。失敗時は err に理由を書く。 */
int printer_sink_open(const char *spec, char *err, size_t errsz);
int printer_sink_active(void);
/* 送れた分を source から取り除き、次の分を渡す。戻り値は出力先が使えれば 1、
 * 使えなければ 0、今回は確認できなければ -1。 */
int printer_sink_pump(const printer_source_t *source);
/* 残りを期限まで送ってから閉じる。source は NULL でもよい。 */
void printer_sink_close(const printer_source_t *source);

/* 試験用: file: の書き込みを差し替える。戻り値は書けたバイト数、失敗は負。 */
typedef int (*printer_write_fn)(const uint8_t *buf, int n);
void printer_sink_set_write_hook(printer_write_fn hook);
/* 試験用: tcp: で送るデータがあるとき、期限を確かめる直前に出力スレッドで呼ぶ。 */
void printer_sink_set_presend_hook(void (*hook)(void));
/* 試験用: tcp: の送信の直前に出力スレッドで呼び、戻り値のバイト数だけ送る。 */
void printer_sink_set_send_hook(int (*hook)(int n));

#endif
