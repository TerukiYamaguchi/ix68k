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

#ifndef _WIN32
static int s_fail_ftello;

/* サイズ取得の失敗を再現するためにlibcのftello()を差し替える。 */
off_t ftello(FILE *fp) {
    return s_fail_ftello ? (off_t)-1 : (off_t)ftell(fp);
}
#endif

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

static uint32_t read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* READ CAPACITYから総ブロック数を返す。 */
static uint64_t capacity(x68k_bus_t *b) {
    const uint8_t cdb[10] = {0x25u};
    uint8_t d[8];
    assert(send_cdb(b, cdb, 10) == PHASE_DATA_IN);
    start_transfer(b, sizeof(d), 0x81u);
    for (size_t i = 0; i < sizeof(d); i++)
        d[i] = x68k_bus_read8(b, 0xE96035u);
    (void)read_status(b);
    return (uint64_t)read_be32(d) + 1u;
}

/* stderrへの出力をlogへ取り込みながら接続し、scsi insertの戻り値を返す。 */
static int insert_captured(x68k_bus_t *b, const char *path, char *log, size_t log_size) {
    log[0] = '\0';
#ifdef _WIN32
    (void)log_size;
    return x68k_bus_scsi_insert(b, 0, path);
#else
    char log_path[300];
    temp_path(log_path, sizeof(log_path), "scsi_hds_test.log");
    fflush(stderr);
    int saved = dup(STDERR_FILENO);
    int fd = open(log_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    assert(saved >= 0 && fd >= 0 && dup2(fd, STDERR_FILENO) >= 0);
    int rc = x68k_bus_scsi_insert(b, 0, path);
    fflush(stderr);
    assert(dup2(saved, STDERR_FILENO) >= 0);
    assert(lseek(fd, 0, SEEK_SET) == 0);
    ssize_t n = read(fd, log, log_size - 1);
    assert(n >= 0);
    log[n] = '\0';
    close(fd);
    close(saved);
    remove(log_path);
    return rc;
#endif
}

static int count_of(const char *s, const char *needle) {
    int n = 0;
    for (const char *p = strstr(s, needle); p; p = strstr(p + 1, needle))
        n++;
    return n;
}

typedef struct {
    const char *name;
    uint32_t blen, header_blocks;
    uint64_t size;
    uint64_t expected; /* 0=接続失敗 */
    int warn_remainder, warn_truncated;
} size_case_t;

static void test_capacity_from_file_size(void) {
    static const size_case_t cases[] = {
        {"sharp", 512, 99, 512 * 100, 100, 0, 0},
        {"sxsi", 512, 49, 512 * 100, 100, 0, 0},
        {"header_zero", 512, 0, 512 * 100, 100, 0, 0},
        {"header_huge", 512, 0xFFFFFFFFu, 512 * 100, 100, 0, 1},
        {"truncated", 512, 200, 512 * 100, 100, 0, 1},
        {"remainder", 512, 99, 512 * 100 + 16, 100, 1, 0},
        {"blen0", 0, 16, 8192, 0, 0, 0},
        {"blen255", 255, 16, 8192, 0, 0, 0},
        {"blen256", 256, 31, 8192, 32, 0, 0},
        {"blen2048", 2048, 3, 8192, 4, 0, 0},
        {"header_only", 512, 16, HDR_LEN, 0, 0, 0},
    };
    char path[300];
    temp_path(path, sizeof(path), "scsi_hds_test_size.HDS");
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const size_case_t *c = &cases[i];
        assert(make_image(path, c->blen, c->header_blocks, c->size));
        x68k_bus_t *b = x68k_bus_create();
        assert(b != NULL);
        char log[1024];
        int rc = insert_captured(b, path, log, sizeof(log));
        assert((rc == 0) == (c->expected != 0));
#ifndef _WIN32
        assert(count_of(log, "倍数ではありません") == c->warn_remainder);
        assert(count_of(log, "ファイルのサイズを使います") == c->warn_truncated);
#endif
        x68k_bus_destroy(b);
        if (c->expected) {
            b = open_bus(path);
            assert(capacity(b) == c->expected);
            x68k_bus_destroy(b);
        }
        printf("test_capacity_from_file_size[%s]: OK\n", c->name);
    }

    /* 16バイト未満と、署名の違うファイル。 */
    FILE *fp = fopen(path, "wb");
    assert(fp != NULL && fputs("X68SCSI1", fp) >= 0 && fclose(fp) == 0);
    x68k_bus_t *b = x68k_bus_create();
    assert(b != NULL);
    assert(x68k_bus_scsi_insert(b, 0, path) != 0);
    fp = fopen(path, "wb");
    assert(fp != NULL && fputs("68SCSI1 ........", fp) >= 0 && fclose(fp) == 0);
    assert(x68k_bus_scsi_insert(b, 0, path) != 0);
    x68k_bus_destroy(b);
    remove(path);
}

/* 容量の末尾は読み書きでき、超える要求は拒否されてファイルが伸びない。 */
static void test_capacity_boundary(void) {
    char path[300];
    temp_path(path, sizeof(path), "scsi_hds_test_edge.HDS");
    const uint64_t size = (uint64_t)BLOCK * SMALL_BLOCKS;
    assert(make_image(path, BLOCK, 0x1000u, size));
    x68k_bus_t *b = open_bus(path);
    assert(rw10(b, OP_WRITE10, SMALL_BLOCKS - 1u, 1) == PHASE_DATA_OUT);
    start_transfer(b, BLOCK, 0x82u);
    for (int i = 0; i < BLOCK; i++)
        x68k_bus_write8(b, 0xE96035u, 0x5Au);
    assert(read_status(b) == 0x00);
    assert(rw10(b, OP_READ10, SMALL_BLOCKS - 1u, 1) == PHASE_DATA_IN);
    x68k_bus_destroy(b);
    b = open_bus(path);
    expect_rejected(b, OP_WRITE10, 10, SMALL_BLOCKS, 1);
    expect_rejected(b, OP_WRITE10, 10, SMALL_BLOCKS - 1u, 2);
    expect_rejected(b, OP_READ10, 10, SMALL_BLOCKS, 1);
    assert(file_size(path) == size);
    x68k_bus_destroy(b);
    remove(path);
    printf("test_capacity_boundary: OK\n");
}

/* READ(6)の21ビットLBAの上端を超える容量では、上端をまたぐ転送は成功する。 */
static void test_read6_top_of_lba_range(void) {
#ifndef _WIN32
    char path[300];
    temp_path(path, sizeof(path), "scsi_hds_test_read6.HDS");
    if (make_image(path, BLOCK, 0, (uint64_t)BLOCK * 0x200000u)) {
        x68k_bus_t *b = open_bus(path);
        assert(rw6(b, OP_READ6, 0x1FFFFFu, 1) == PHASE_DATA_IN);
        x68k_bus_destroy(b);
        b = open_bus(path);
        expect_rejected(b, OP_READ6, 6, 0x1FFFFFu, 2);
        x68k_bus_destroy(b);
        printf("test_read6_top_of_lba_range: OK\n");
    } else {
        printf("test_read6_top_of_lba_range: SKIP (cannot create)\n");
    }
    remove(path);
#endif
}

/* 総ブロック数が32ビットに収まらないイメージは接続しない。 */
static void test_too_many_blocks(void) {
#ifndef _WIN32
    char path[300];
    temp_path(path, sizeof(path), "scsi_hds_test_2tb.HDS");
    if (make_image(path, BLOCK, 0, (uint64_t)BLOCK << 32)) {
        x68k_bus_t *b = x68k_bus_create();
        assert(b != NULL);
        assert(x68k_bus_scsi_insert(b, 0, path) != 0);
        x68k_bus_destroy(b);
        printf("test_too_many_blocks: OK\n");
    } else {
        printf("test_too_many_blocks: SKIP (cannot create)\n");
    }
    remove(path);
#endif
}

/* サイズを取得できないとき(ftello()の差し替えで再現)は接続に失敗し、
 * 接続済みのメディアは残る。別のイメージへの接続し直しでは容量が切り替わる。 */
static void test_size_failure_and_reattach(void) {
    char first[300], second[300];
    temp_path(first, sizeof(first), "scsi_hds_test_first.HDS");
    temp_path(second, sizeof(second), "scsi_hds_test_second.HDS");
    assert(make_image(first, BLOCK, 0, (uint64_t)BLOCK * 8u));
    assert(make_image(second, BLOCK, 0, (uint64_t)BLOCK * 24u));
    x68k_bus_t *b = open_bus(first);
#ifndef _WIN32
    char log[1024];
    s_fail_ftello = 1;
    assert(insert_captured(b, second, log, sizeof(log)) != 0);
    s_fail_ftello = 0;
    assert(count_of(log, "サイズを取得できません") == 1);
    assert(capacity(b) == 8u);
#endif
    assert(x68k_bus_scsi_insert(b, 0, second) == 0);
    const uint8_t tur[6] = {0};
    (void)send_cdb(b, tur, 6);
    (void)read_status(b);
    assert(capacity(b) == 24u);
    x68k_bus_destroy(b);
    remove(first);
    remove(second);
    printf("test_size_failure_and_reattach: OK\n");
}

int main(void) {
    test_range_check_no_overflow();
    test_access_beyond_4gb();
    test_capacity_from_file_size();
    test_capacity_boundary();
    test_read6_top_of_lba_range();
    test_too_many_blocks();
    test_size_failure_and_reattach();
    printf("scsi_hds_test: all tests passed\n");
    return 0;
}
