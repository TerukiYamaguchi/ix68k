#include "app_internal.h"
#include "mcp/debugger.h"
#include "mcp/fline_trace.h"
#include "mcp/perf.h"
#include "mcp/text_event.h"
#include "peripheral/mfp.h"

#include "mc68000/cpu.h"
#include "platform/platform.h"
#include "render/renderer.h"

#include <stdio.h>
#include <time.h>
#ifdef _WIN32
#include <process.h>
#define app_getpid _getpid
#else
#include <unistd.h>
#define app_getpid getpid
#endif

/* FD0 強制起動中だけ、ROM が読む $ED0018 を一時的に $0000 に置き換える。
 * OPT.1 のキー入力そのものを再現するのではなく、ROM のブートデバイス判定が
 * 1回だけ読む値を置換する方式である。復元は時間やフレーム数ではなく、バス層が
 * 検出した ROM の実読出しイベントで行うため、CPUクロックやホスト負荷に依存しない。 */
static int s_boot_dev_override_pending;
static uint16_t s_boot_dev_saved_value;
static int s_raster_sync_enabled = 1;
static int s_render_enabled = 1;
static uint8_t s_type_bytes[256];
static int s_type_len;
static int s_type_idx;
static uint64_t s_type_start_us;
static uint64_t s_type_next_us;

void app_runtime_set_raster_sync_enabled(int enabled) {
    s_raster_sync_enabled = enabled;
}

int app_runtime_raster_sync_enabled(void) {
    return s_raster_sync_enabled;
}

void app_runtime_set_render_enabled(int enabled) {
    s_render_enabled = enabled ? 1 : 0;
}

int app_runtime_render_enabled(void) {
    return s_render_enabled;
}

void app_type_start(const char *text, int delay_sec) {
    s_type_len = 0;
    s_type_idx = 0;
    for (const char *p = text; *p && s_type_len < (int)sizeof(s_type_bytes); p++) {
        if (*p == '\\' && *(p + 1) == 'n') {
            s_type_bytes[s_type_len++] = '\n';
            p++;
        } else if (*p == '\\' && *(p + 1) == 'r') {
            s_type_bytes[s_type_len++] = '\r';
            p++;
        } else if (*p == '\\' && *(p + 1) == 't') {
            s_type_bytes[s_type_len++] = '\t';
            p++;
        } else if (*p == '\\' && *(p + 1) == 'e') {
            s_type_bytes[s_type_len++] = 0x1B;
            p++;
        } else
            s_type_bytes[s_type_len++] = (uint8_t)*p;
    }
    s_type_start_us = pal_get_ticks_us() + (uint64_t)delay_sec * 1000000ULL;
    s_type_next_us = 0;
}

void type_pump(void) {
    if (s_type_idx >= s_type_len)
        return;
    uint64_t now = pal_get_ticks_us();
    if (now < s_type_start_us || now < s_type_next_us)
        return;
    pal_key_inject_ascii(s_type_bytes[s_type_idx++]);
    s_type_next_us = now + 60000;
}

int app_type_pending(void) {
    return s_type_idx < s_type_len;
}

/* RAM 初期化のログに出す範囲（X68K_MAIN_RAM_SIZE 全体）。 */
#define RAM_INIT_RANGE_TEXT "$000000-$BFFFFF"

/* シード省略時の自動生成。同じ秒・同じプロセスで続けてリセットしても違う値になるよう、
 * 単調時計と呼び出し回数も混ぜる。 */
static uint64_t ram_init_auto_seed(void) {
    static uint64_t s_calls;
    uint64_t entropy = (uint64_t)time(NULL);
    entropy ^= (uint64_t)app_getpid() << 32;
    entropy ^= x68k_ram_init_make_seed(pal_get_ticks_us());
    entropy ^= x68k_ram_init_make_seed(++s_calls);
    return x68k_ram_init_make_seed(entropy);
}

/* ram_init に従ってメインRAMを埋め、実際に使ったモードとシードを返す。 */
static app_ram_init_result_t ram_init_apply(x68k_bus_t *bus, const x68k_ram_init_t *ram_init) {
    app_ram_init_result_t result = {.mode = ram_init->mode, .seed = 0};
    if (ram_init->mode == X68K_RAM_INIT_RANDOM)
        result.seed = ram_init->seed_specified ? ram_init->seed : ram_init_auto_seed();
    x68k_ram_init_fill(x68k_bus_main_ram(bus), X68K_MAIN_RAM_SIZE, result.mode, result.seed);
    return result;
}

/* 初期化のログ。with_limit が真なら、その時点のメインメモリの搭載容量（SRAM $ED0008 の
 * 設定値）も参考に出す。 */
static void ram_init_log(const x68k_bus_t *bus, const app_ram_init_result_t *result,
                         int with_limit) {
    char seed_text[40] = "";
    char tail[64] = "";
    if (result->mode == X68K_RAM_INIT_OFF) {
        pal_log("RAM init: mode=off\n");
        return;
    }
    if (result->mode == X68K_RAM_INIT_RANDOM)
        snprintf(seed_text, sizeof(seed_text), " seed=0x%016llX",
                 (unsigned long long)result->seed);
    if (with_limit)
        snprintf(tail, sizeof(tail), " limit=$%06lX",
                 (unsigned long)x68k_bus_main_ram_limit(bus));
    pal_log("RAM init: mode=%s%s range=" RAM_INIT_RANGE_TEXT "%s%s\n",
            x68k_ram_init_mode_name(result->mode), seed_text, tail,
            result->mode == X68K_RAM_INIT_RANDOM ? " algo=" X68K_RAM_INIT_ALGO : "");
}

void app_ram_init_startup(x68k_bus_t *bus, const x68k_ram_init_t *ram_init) {
    s_app.ram_init = *ram_init;
    app_ram_init_result_t result = ram_init_apply(bus, ram_init);
    /* SRAM を読み込む前なので搭載容量（limit）は出さない。 */
    ram_init_log(bus, &result, 0);
}

void app_reset_machine(x68k_bus_t *bus) {
    app_reset_machine_ram(bus, NULL, NULL);
}

void app_reset_machine_ram(x68k_bus_t *bus, const x68k_ram_init_t *ram_init,
                           app_ram_init_result_t *result) {
    app_ram_init_result_t applied = ram_init_apply(bus, ram_init ? ram_init : &s_app.ram_init);
    if (applied.mode != X68K_RAM_INIT_OFF)
        ram_init_log(bus, &applied, 1);
    if (result)
        *result = applied;
    /* 埋めた後に、リセットベクタ・ベクタ2〜63・RTEスタブ（$000000-$000103）を書き戻す。 */
    x68k_bus_reset_vectors(bus);
    x68k_bus_reset_peripheral(bus);
    x68k_bus_arm_turbo_boot(bus);
    /* 周辺（OPM/ADPCM）は止まってもSDLの出力キューに積んだ分は残るため、
     * 明示的に捨てないとリセット前の音が滞留分だけ鳴り続ける。 */
    pal_audio_reset();
    if (s_app.cpu)
        mc68k_reset(s_app.cpu);
    dbg_continue();
    mcp_perf_reset(); /* リセットで測定区間は意味を失う。累積は保持する */
    s_app.iocs_ring_cnt = 0;
    s_app.iocs_ring_pos = 0;
    mcp_text_events_reset();
    iocs_key_wait_reset();
    /* リセット前の白帯・ダイアログ文言が read_bitmap_text に残らないよう捨てる。 */
    x68k_bus_putmes_clear(bus);
    /* リセットで常駐ドライバの状態も失われるため、ANKフォント差し替え報告
     *もクリアしてROM固定オフセット参照に戻す。 */
    x68k_bus_clear_ank_font_override(bus);
}

/* Human68k の DOS _GETS の命令語。COMMAND.X はプロンプトで呼び、バッチの実行中は呼ばない。 */
#define DOS_GETS_OPWORD 0xFF0Au

void app_linef_hook(mc68k_state_t *cpu, uint32_t pc, uint16_t opword, void *ctx) {
    fline_trace_hook(cpu, pc, opword, NULL);
    iocs_key_wait_linef(ctx, opword);
    if (opword == DOS_GETS_OPWORD)
        x68k_bus_end_turbo_boot(ctx);
}

void app_force_fd0_boot_begin(x68k_bus_t *bus) {
    uint8_t hi = x68k_bus_peek8(bus, 0xED0018u);
    uint8_t lo = x68k_bus_peek8(bus, 0xED0019u);
    s_boot_dev_saved_value = (uint16_t)((hi << 8) | lo);
    x68k_bus_write_byte(bus, 0xED0018u, 0x00u);
    x68k_bus_write_byte(bus, 0xED0019u, 0x00u);
    x68k_bus_set_boot_dev_watch(bus, 1);
    s_boot_dev_override_pending = 1;
}

void app_force_fd0_boot_cancel(x68k_bus_t *bus) {
    if (!s_boot_dev_override_pending)
        return;
    x68k_bus_set_boot_dev_watch(bus, 0);
    x68k_bus_write_byte(bus, 0xED0018u, (uint8_t)(s_boot_dev_saved_value >> 8));
    x68k_bus_write_byte(bus, 0xED0019u, (uint8_t)(s_boot_dev_saved_value & 0xFFu));
    s_boot_dev_override_pending = 0;
}

void app_force_fd0_boot_finish_if_read(x68k_bus_t *bus) {
    if (s_boot_dev_override_pending && x68k_bus_take_boot_dev_read(bus))
        app_force_fd0_boot_cancel(bus);
}

int app_force_fd0_boot_active(void) {
    return s_boot_dev_override_pending;
}

void x68k_cycle_catchup(x68k_bus_t *bus, int ran) {
    x68k_bus_pin_spurious_vector(bus); /* 白帯回避、詳細はsram.c参照 */
    app_force_fd0_boot_finish_if_read(bus);
    /* ran == 0（STOP/HALT 中や単発ステップ）でも時間は止めない。MFP タイマを
     * 止めると、hardclock 割り込みで STOP を抜ける OS が永久に復帰できなくなる。 */
    int consumed = ran > 0 ? ran : 1;
    x68k_bus_mfp_chunk_tick(bus, consumed); /* レジスタアクセス時に同期済みの分は除く */
    int raster_lines[64];
    int n = x68k_bus_crtc_raster_advance(bus, consumed, raster_lines, 64);
    if (s_raster_sync_enabled && s_render_enabled) {
        int cap = n < 64 ? n : 64;
        for (int li = 0; li < cap; li++) {
            int row = x68k_bus_crtc_raster_display_row(bus, raster_lines[li]);
            if (row >= 0)
                x68k_compose_line(bus, s_app.framebuf, s_app.native_w, s_app.native_h, row);
        }
    }
    x68k_bus_opm_tick(bus, consumed);
    x68k_bus_adpcm_tick(bus, consumed);
    x68k_bus_dmac_chunk_tick(bus, consumed);
    /* IRQレベルの優先度判定（NMI>IOI>DMAC>SCC>MFP）自体はCPUコアのpull型
     * フック（x68k_bus_irq_level()）が命令境界ごとに行うため、
     * ここでは行わない。NMIボタンだけはbus層に状態を持たないホスト(pal)由来の
     * 入力なので、ここでbus層のstickyフラグ（nmi_pending）へ橋渡しする。 */
    if (pal_nmi_requested())
        x68k_bus_set_nmi_pending(bus);
    /* 前面電源スイッチOFF（File > Power Switch (OFF)）。
     * x68k_bus_mfp_power_switch()は変化がなければ何もしない。 */
    if (pal_power_switch_off_requested())
        x68k_bus_mfp_power_switch(bus, 0);
}
