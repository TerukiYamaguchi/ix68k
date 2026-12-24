/* SCSI HDS(X68SCSI1)の容量・範囲チェック・大容量アクセスの単体テスト。 */
#ifndef _WIN32
#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE   200809L
#endif
#include "bus/bus_internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include "platform/win_compat.h" /* win_get_temp_path() */
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#define BLOCK        512
#define HDR_LEN      16
#define SMALL_BLOCKS 16u

#define PHASE_DATA_OUT 0u
#define PHASE_DATA_IN  1u
#define PHASE_STATUS   3u

#define OP_READ6   0x08u
#define OP_WRITE6  0x0Au
#define OP_READ10  0x28u
#define OP_WRITE10 0x2Au

static void temp_path(char *buf, size_t n, const char *name) {
#ifdef _WIN32
    win_get_temp_path(buf, (int)n, name);
#else
    snprintf(buf, n, "/tmp/%s", name);
#endif
}

/* ヘッダとサイズを指定してイメージを作る。POSIXではスパースになる。
 * 作れない(ファイルシステムが対応しない)場合は0を返す。 */
static int make_image(const char *path, uint32_t blen, uint32_t header_blocks, uint64_t size) {
    remove(path);
    FILE *fp = fopen(path, "wb");
    assert(fp != NULL);
    uint8_t hdr[HDR_LEN] = {0};
    memcpy(hdr, "X68SCSI1", 8);
    hdr[8] = (uint8_t)(blen >> 8);
    hdr[9] = (uint8_t)blen;
    hdr[10] = (uint8_t)(header_blocks >> 24);
    hdr[11] = (uint8_t)(header_blocks >> 16);
    hdr[12] = (uint8_t)(header_blocks >> 8);
    hdr[13] = (uint8_t)header_blocks;
    assert(fwrite(hdr, 1, sizeof(hdr), fp) == sizeof(hdr));
    int ok = 1;
#ifdef _WIN32
    if (size > HDR_LEN)
        ok = fseek(fp, (long)(size - 1), SEEK_SET) == 0 && fputc(0, fp) != EOF;
#else
    assert(fflush(fp) == 0);
    ok = ftruncate(fileno(fp), (off_t)size) == 0;
#endif
    assert(fclose(fp) == 0);
    return ok;
}

static void select_target(x68k_bus_t *b) {
    x68k_bus_write8(b, 0xE96037u, 1u);    /* TEMP: ID0 */
    x68k_bus_write8(b, 0xE96025u, 0x20u); /* SCMD: Select */
}

/* CDBを送り、遷移先のフェーズを返す。 */
static unsigned send_cdb(x68k_bus_t *b, const uint8_t *cdb, int len) {
    select_target(b);
    for (int i = 0; i < len; i++) {
        x68k_bus_write8(b, 0xE96037u, cdb[i]);
        x68k_bus_write8(b, 0xE96025u, 0xE0u);
        x68k_bus_write8(b, 0xE96025u, 0xC0u);
    }
    return x68k_bus_read8(b, 0xE9602Bu) & 0x07u;
}

static uint8_t read_status(x68k_bus_t *b) {
    return x68k_bus_read8(b, 0xE96037u);
}

static void start_transfer(x68k_bus_t *b, uint32_t n, uint8_t pctl) {
    x68k_bus_write8(b, 0xE96039u, (uint8_t)(n >> 16));
    x68k_bus_write8(b, 0xE9603Bu, (uint8_t)(n >> 8));
    x68k_bus_write8(b, 0xE9603Du, (uint8_t)n);
    x68k_bus_write8(b, 0xE96031u, pctl);
    x68k_bus_write8(b, 0xE96025u, 0x80u); /* SCMD: Transfer */
}

/* イメージを接続し、UNIT ATTENTIONがあれば消費する。 */
static x68k_bus_t *open_bus(const char *path) {
    x68k_bus_t *b = x68k_bus_create();
    assert(b != NULL);
    assert(x68k_bus_scsi_insert(b, 0, path) == 0);
    const uint8_t tur[6] = {0};
    assert(send_cdb(b, tur, 6) == PHASE_STATUS);
    (void)read_status(b);
    return b;
}

static unsigned rw6(x68k_bus_t *b, uint8_t op, uint32_t lba, uint32_t n) {
    const uint8_t cdb[6] = {
        op, (uint8_t)((lba >> 16) & 0x1Fu), (uint8_t)(lba >> 8), (uint8_t)lba, (uint8_t)n, 0};
    return send_cdb(b, cdb, 6);
}

static unsigned rw10(x68k_bus_t *b, uint8_t op, uint32_t lba, uint32_t n) {
    const uint8_t cdb[10] = {
        op,           0, (uint8_t)(lba >> 24), (uint8_t)(lba >> 16), (uint8_t)(lba >> 8),
        (uint8_t)lba, 0, (uint8_t)(n >> 8),    (uint8_t)n,           0};
    return send_cdb(b, cdb, 10);
}

static uint64_t file_size(const char *path) {
#ifdef _WIN32
    FILE *fp = fopen(path, "rb");
    assert(fp != NULL && fseek(fp, 0, SEEK_END) == 0);
    long size = ftell(fp);
    assert(size >= 0 && fclose(fp) == 0);
    return (uint64_t)size;
#else
    struct stat st;
    assert(stat(path, &st) == 0);
    return (uint64_t)st.st_size;
#endif
}

static void expect_rejected(x68k_bus_t *b, uint8_t op, int cdb_len, uint32_t lba, uint32_t n) {
    unsigned phase = cdb_len == 6 ? rw6(b, op, lba, n) : rw10(b, op, lba, n);
    assert(phase == PHASE_STATUS);
    assert(read_status(b) == 0x02);
}

/* LBA+転送数が32ビットで桁あふれしても範囲外として拒否する。 */
static void test_range_check_no_overflow(void) {
    char path[300];
    temp_path(path, sizeof(path), "scsi_hds_test_range.HDS");
    const uint64_t size = (uint64_t)BLOCK * 0x1000u;
    assert(make_image(path, BLOCK, 0x1000u, size));
    x68k_bus_t *b = open_bus(path);
    const uint8_t ops10[2] = {OP_READ10, OP_WRITE10};
    const uint8_t ops6[2] = {OP_READ6, OP_WRITE6};
    for (int i = 0; i < 2; i++) {
        expect_rejected(b, ops10[i], 10, 0xFFFFFFFFu, 1);
        expect_rejected(b, ops10[i], 10, 0xFFFFFFFEu, 3);
        expect_rejected(b, ops10[i], 10, 0x0FFFu, 2);
        expect_rejected(b, ops6[i], 6, 0x1FFFFFu, 1);
        expect_rejected(b, ops6[i], 6, 0x1FFFFFu, 0); /* 0は256ブロック */
        expect_rejected(b, ops6[i], 6, 0x0FFFu, 2);
    }
    assert(file_size(path) == size);
    x68k_bus_destroy(b);
    remove(path);
    printf("test_range_check_no_overflow: OK\n");
}

/* 4GBを超える位置のREAD/WRITEが、32bitに切り詰めた位置を壊さない。 */
static void test_access_beyond_4gb(void) {
#ifdef _WIN32
    printf("test_access_beyond_4gb: SKIP (no sparse file)\n");
#else
    char path[300];
    temp_path(path, sizeof(path), "scsi_hds_test_4gb.HDS");
    const uint32_t blocks = 0x800100u; /* 4GB + 128KB */
    const uint32_t last = blocks - 1u;
    if (!make_image(path, BLOCK, blocks, (uint64_t)BLOCK * blocks)) {
        remove(path);
        printf("test_access_beyond_4gb: SKIP (cannot create)\n");
        return;
    }
    x68k_bus_t *b = open_bus(path);

    assert(rw10(b, OP_WRITE10, last, 1) == PHASE_DATA_OUT);
    start_transfer(b, BLOCK, 0x82u);
    for (int i = 0; i < BLOCK; i++)
        x68k_bus_write8(b, 0xE96035u, 0xA5u);
    assert(read_status(b) == 0x00);

    assert(rw10(b, OP_READ10, last, 1) == PHASE_DATA_IN);
    start_transfer(b, BLOCK, 0x81u);
    for (int i = 0; i < BLOCK; i++)
        assert(x68k_bus_read8(b, 0xE96035u) == 0xA5u);
    x68k_bus_destroy(b);

    FILE *fp = fopen(path, "rb");
    assert(fp != NULL);
    uint8_t got[BLOCK];
    assert(fseeko(fp, (off_t)last * BLOCK, SEEK_SET) == 0);
    assert(fread(got, 1, sizeof(got), fp) == sizeof(got));
    assert(got[0] == 0xA5u && got[BLOCK - 1] == 0xA5u);
    /* 位置が32bitに切り詰められた場合に書かれる場所。 */
    assert(fseeko(fp, (off_t)(((uint64_t)last * BLOCK) & 0xFFFFFFFFu), SEEK_SET) == 0);
    assert(fread(got, 1, sizeof(got), fp) == sizeof(got));
    assert(got[0] == 0 && got[BLOCK - 1] == 0);
    assert(fclose(fp) == 0);
    remove(path);
    printf("test_access_beyond_4gb: OK\n");
#endif
}

int main(void) {
    test_range_check_no_overflow();
    test_access_beyond_4gb();
    printf("scsi_hds_test: all tests passed\n");
    return 0;
}
