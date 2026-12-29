#pragma once
/*
 * app_internal.h — アプリ層（main.c / app/ / mcp/ / iocs.c）で共有する
 * 内部状態・関数宣言。公開 API ではなくアプリ層内部の結合専用。
 *
 * 所有権:
 *   - アプリ層をまたぐ状態は main.c が生成する s_app に集約する。
 *   - リセット・FD0強制起動・CPU後段同期・自動入力は app/runtime.c が定義。
 *   - IOCS トレース状態の更新は iocs.c、MCP サーバ関数は mcp/server.c が担当する。
 *     MCP コマンド（mcp/commands.c）も trace_iocs / whiteband_halt_on 等を設定する。
 */
#include <stdint.h>
#include <stddef.h>
#include <time.h>
#include "app/frame_timing.h"
#include "app/ram_init.h"
#include "audio/audio_mixer.h"
#include "mcp/fline_trace.h"
#include "bus/x68k_bus.h"
#include "mc68000/cpu_types.h"

/* 画面バッファ最大サイズ（s_app.framebuf の確保に使用） */
#define SCREEN_MAX_W 1024
#define SCREEN_MAX_H 1024

#define OPM_LOOKAHEAD   2
#define ADPCM_LOOKAHEAD 2

typedef struct {
    int32_t *opm_raw;
    int32_t *opm_out;
    int32_t *adpcm_out;
    int32_t *adpcm_tmp;
    int32_t *adpcm_fifo;
    int16_t *mono;
    int16_t *mixed;
    size_t frames;
    size_t fifo_frames;
} audio_frame_buffers_t;

typedef struct {
    frame_cycle_clock_t cycle_clock;
    frame_cycle_clock_t opm_clock;
    int32_t opm_carry[OPM_LOOKAHEAD * 2];
    int opm_carry_len;
    int16_t adpcm_in_carry[ADPCM_LOOKAHEAD];
    int adpcm_in_carry_len;
    int adpcm_fifo_len;
    int32_t adpcm_last_out[2];
    audio_dc_block_state_t adpcm_dc_state;
    audio_resample_state_t playback_resample_state;
    audio_resample_state_t opm_resample_state;
    audio_resample_state_t capture_resample_state;
} app_audio_state_t;

/* main.c が生成・破棄を担当する、アプリ層横断の実行状態。
 * iocs.c、MCP 実装、app/runtime.c は必要なメンバーだけを参照する。 */
typedef struct {
    mc68k_state_t *cpu;
    x68k_bus_t *bus;
    int native_w;
    int native_h;
    uint32_t framebuf[SCREEN_MAX_W * SCREEN_MAX_H];
    time_t boot_time;
    uint64_t boot_time_us; /* IOCS _ONTIME用: ゲスト単調時計基準の起動時刻(us) */
    app_audio_state_t audio;
    audio_frame_buffers_t audio_buffers;
    int trace_iocs;
    /* DIAG FLINE: 有効フラグと除外する命令語（mcp/fline_trace.h） */
    int trace_fline;
    int fline_exclude_count;
    uint16_t fline_exclude[FLINE_EXCLUDE_MAX];
    int text_auto_probe; /* MCP CONFIG GET TEXT_AUTO_PROBE が返す値（起動時設定） */
    /* リセット時のメインRAM初期化の既定（起動時設定）。MCP RESET が RAM= を省略したとき・
     * ホットキーのリセットで使い、CONFIG GET RAM_INIT / RAM_SEED が返す。 */
    x68k_ram_init_t ram_init;
    int whiteband_halt_on;
    int iocs_ring_pos;
    int iocs_ring_cnt;
    /* MCP PASTEが文字を順次注入中なら1。途中のB_KEYINPを「次のコマンドを
     * 受け付けられる待機」と誤認しないため、commands.cが管理する。 */
    volatile int key_input_paste_active;
} x68k_app_t;

extern x68k_app_t s_app;

void type_pump(void);
void app_type_start(const char *text, int delay_sec);
int app_type_pending(void);
void app_runtime_set_raster_sync_enabled(int enabled);
int app_runtime_raster_sync_enabled(void);
/* 自動フレームスキップ中は0。CPU/周辺の進行は止めず、描画だけを省略する。
 * デバッガの単独ステップではmain.cが必ず1へ戻してから使う。 */
void app_runtime_set_render_enabled(int enabled);
int app_runtime_render_enabled(void);

/* CPU 実行後に周辺機器を同期し、割り込みを再評価する。
 * ran <= 0 でも CRTC は 1 サイクル進め、停止中に走査が凍結するのを防ぐ。 */
void x68k_cycle_catchup(x68k_bus_t *bus, int ran);

/* 実際に行ったメインRAMの初期化。seed は mode が random のときだけ意味を持つ。 */
typedef struct {
    x68k_ram_init_mode_t mode;
    uint64_t seed;
} app_ram_init_result_t;

/* ROM ベクタ、周辺機器、CPU、デバッグ状態の順にマシン全体をリセットする。
 * メインRAMの初期化は起動時設定（s_app.ram_init）に従う。 */
void app_reset_machine(x68k_bus_t *bus);
/* mc68k_set_linef_hook() に登録する（ctx はバス）。DIAG FLINE の記録と、起動時の最速の解除。
 * 最初の行入力（DOS _GETS）で起動は完了したので turbo_boot の最速を終える。キーの確認だけの
 * ポーリングでは終えない。 */
void app_linef_hook(mc68k_state_t *cpu, uint32_t pc, uint16_t opword, void *ctx);

/* app_reset_machine() と同じだが、メインRAMの初期化を ram_init で指定する（NULL なら
 * 起動時設定）。埋めるのはリセットベクタを書き戻す前。result（NULL 可）に実際に行った
 * 初期化を返す。 */
void app_reset_machine_ram(x68k_bus_t *bus, const x68k_ram_init_t *ram_init,
                           app_ram_init_result_t *result);

/* 起動時のメインRAM初期化。s_app.ram_init に設定を記録し、ROM を読み込む前に埋めて
 * ログを出す（off でもモードを出す）。ベクタとスタブは後の ROM 読み込みが書く。 */
void app_ram_init_startup(x68k_bus_t *bus, const x68k_ram_init_t *ram_init);

/* $ED0018 を標準の探索順へ一時変更し、FD0 からの起動を要求する。
 * 呼び出し前に app_reset_machine() でリセットしておく。 */
void app_force_fd0_boot_begin(x68k_bus_t *bus);

/* FD0 強制起動を打ち切り、保存していた $ED0018 の値を復元する。 */
void app_force_fd0_boot_cancel(x68k_bus_t *bus);

/* ROM による $ED0018 の読み出しを検出したら、一時上書きを復元する。 */
void app_force_fd0_boot_finish_if_read(x68k_bus_t *bus);
int app_force_fd0_boot_active(void);

/* s_app の iocs_ring_* は iocs.c が更新する。
 * trace_iocs / whiteband_halt_on は mcp/commands.c（DIAG IOCS / WHITEBAND）と
 * main.c（起動時設定）が設定し、iocs.c が参照する（trace_iocs は _ABORTRST で iocs.c が解除）。
 * trace_fline / fline_exclude* は mcp/commands.c（DIAG FLINE）が設定し、
 * mcp/fline_trace.c（main.c が登録する Line-F フック）が参照する。
 */

/* main.c が TRAP #15 ハンドラとして登録する。 */
int iocs_handler(mc68k_state_t *cpu, int trap_num, void *ctx);

/* KEY CHECK / KEY WAIT の入力待ち判定（mcp/key_wait.c へ橋渡しする）。
 * init は ROM の読み込みと CPU の生成の後に 1 回呼ぶ。 */
void iocs_key_wait_init(x68k_bus_t *bus);

/* CPU 実行のチャンクごとに呼ぶ。 */
void iocs_key_wait_sample(x68k_bus_t *bus);

/* Line-F 例外の命令語を渡す（入力系 DOS コールの発行を覚える）。 */
void iocs_key_wait_linef(x68k_bus_t *bus, uint16_t opword);

/* スナップショットに保存・復元する DOS コールの発行履歴。 */
uint32_t iocs_key_wait_history(void);
void iocs_key_wait_set_history(uint32_t history);

/* いまゲストがキー入力を待っていれば 1。 */
int iocs_key_wait_is_waiting(x68k_bus_t *bus);

/* RESET・スナップショット復元で、観測・入力の世代・発行履歴を捨てる。 */
void iocs_key_wait_reset(void);

/* MCP の入力投入・メモリ書き込み・ステップ実行で、それまでの観測を捨てる。 */
void iocs_key_wait_discard(void);

/* ---- mcp/server.c 定義 ---- */
void mcp_init(void);
void mcp_cleanup(void);
void mcp_tick(x68k_bus_t *bus);
void mcp_output_append(uint8_t ch); /* B_PUTC / B_PRINT の出力キャプチャ */
