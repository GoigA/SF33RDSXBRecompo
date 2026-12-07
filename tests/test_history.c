#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "port/port.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

static int g_fail;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL %s\n", msg);
        g_fail++;
    } else {
        printf("ok %s\n", msg);
    }
}

/* ---- platform helpers ---- */

static size_t test_page_size(void)
{
    size_t n = 0;
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    n = (size_t)si.dwPageSize;
#else
    long v = sysconf(_SC_PAGESIZE);
    if (v > 0) {
        n = (size_t)v;
    }
#endif
    if (n < 4096 || (n & (n - 1)) != 0) {
        return 4096;
    }
    return n;
}

static uint8_t *vm_alloc(size_t n)
{
#ifdef _WIN32
    return VirtualAlloc(NULL, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? NULL : (uint8_t *)p;
#endif
}

static void vm_free(void *p, size_t n)
{
    if (!p) {
        return;
    }
#ifdef _WIN32
    (void)n;
    VirtualFree(p, 0, MEM_RELEASE);
#else
    munmap(p, n);
#endif
}

static int page_is_writable(void *p)
{
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(p, &mbi, sizeof mbi) == 0) {
        return 0;
    }
    return (mbi.Protect & 0xFFu) == PAGE_READWRITE;
#else
    int fds[2];
    uint8_t cur = *(volatile const uint8_t *)p;
    uint8_t drain = 0;
    ssize_t r;
    if (pipe(fds) != 0) {
        return 0;
    }
    if (write(fds[1], &cur, 1) != 1) {
        close(fds[0]);
        close(fds[1]);
        return 0;
    }
    r = read(fds[0], p, 1);
    if (r != 1 && read(fds[0], &drain, 1) < 0) {
        (void)drain;
    }
    close(fds[0]);
    close(fds[1]);
    return r == 1;
#endif
}

/* ---- stubs required by history.c ---- */

static SfStateRegion g_regions[32];
static int g_region_count;
static uint8_t *g_arena_base;
static size_t g_arena_used;

static uint32_t g_sound_value;
static int g_sound_save_calls;
static int g_sound_restore_calls;
static int g_state_restored_calls;
static int g_files_sync_calls;

size_t sf_state_size(void)
{
    size_t total = 0;
    int i;
    for (i = 0; i < g_region_count; i++) {
        total += g_regions[i].n;
    }
    return total;
}

int sf_state_regions(SfStateRegion *out, int max)
{
    int n = g_region_count < max ? g_region_count : max;
    int i;
    for (i = 0; i < n; i++) {
        out[i] = g_regions[i];
    }
    return n;
}

void sf_arena_extent(uint8_t **base, size_t *used)
{
    *base = g_arena_base;
    *used = g_arena_used;
}

void sf_files_sync(void)
{
    g_files_sync_calls++;
}

size_t sf_sound_state_size(void)
{
    return sizeof(uint32_t);
}

void sf_sound_state_save(void *buf)
{
    g_sound_save_calls++;
    memcpy(buf, &g_sound_value, sizeof(uint32_t));
}

void sf_sound_state_restore(const void *buf)
{
    g_sound_restore_calls++;
    memcpy(&g_sound_value, buf, sizeof(uint32_t));
}

void sf_state_restored(void)
{
    g_state_restored_calls++;
}

static void reset_stubs(uint8_t *arena_base, size_t arena_used)
{
    g_region_count = 0;
    g_arena_base = arena_base;
    g_arena_used = arena_used;
    g_sound_value = 0;
    g_sound_save_calls = 0;
    g_sound_restore_calls = 0;
    g_state_restored_calls = 0;
    g_files_sync_calls = 0;
}

/* ---- tests ---- */

static void test_fault_and_rollback(size_t ps)
{
    uint8_t *buf = vm_alloc(3 * ps);
    size_t partial_off = 128;
    size_t partial_len = ps - 256;
    int prev_restore;
    int prev_restored;

    expect(buf != NULL, "allocate 3 pages for fault and rollback test");
    if (!buf) {
        return;
    }

    reset_stubs(buf, ps);
    g_regions[0].p = buf;
    g_regions[0].n = 2 * ps;
    g_regions[1].p = buf + 2 * ps + partial_off;
    g_regions[1].n = partial_len;
    g_region_count = 2;

    memset(buf, 0x10, ps);
    memset(buf + ps, 0x20, ps);
    memset(buf + 2 * ps, 0xAA, partial_off);
    memset(buf + 2 * ps + partial_off, 0x30, partial_len);
    memset(buf + 2 * ps + partial_off + partial_len, 0xBB, ps - partial_off - partial_len);
    g_sound_value = 100;

    expect(sf_hist_start(10) == 0 && sf_hist_on() == 1, "start history at frame 10");
    expect(sf_hist_oldest() == 10, "oldest frame is 10 after start");
    expect(g_sound_save_calls == 1, "start saves initial sound state");
    expect(!page_is_writable(buf) && !page_is_writable(buf + ps), "full pages start read-only");
    expect(page_is_writable(buf + 2 * ps), "partial always page stays writable");

    /* Frame 10 writes page 0 and the partial page; page 1 stays untouched. */
    buf[0] = 0x11;
    buf[ps - 1] = 0x12;
    buf[2 * ps + partial_off] = 0x31;
    buf[2 * ps] = 0xCC;
    expect(page_is_writable(buf), "fault handler makes written page writable");
    expect(!page_is_writable(buf + ps), "untouched page stays read-only");

    g_sound_value = 101;
    sf_hist_save(11);
    expect(!page_is_writable(buf), "save re-protects logged page");
    expect(g_sound_save_calls == 2, "save snapshots sound state for frame 11");

    /* Frame 11 writes page 0, page 1, and partial page. */
    buf[0] = 0x15;
    buf[ps + 10] = 0x25;
    buf[2 * ps + partial_off] = 0x35;
    g_sound_value = 102;
    sf_hist_save(12);

    /* Frame 12 writes all three pages plus trailing guard byte. */
    buf[0] = 0x19;
    buf[ps + 10] = 0x29;
    buf[2 * ps + partial_off] = 0x39;
    buf[3 * ps - 1] = 0xDD;

    prev_restore = g_sound_restore_calls;
    prev_restored = g_state_restored_calls;
    expect(sf_hist_load(11) == 0, "rollback to frame 11 succeeds");
    expect(g_sound_restore_calls == prev_restore + 1, "rollback restores sound state");
    expect(g_state_restored_calls == prev_restored + 1, "rollback invokes sf_state_restored");
    expect(g_sound_value == 101, "sound value matches frame 11");
    expect(buf[0] == 0x11 && buf[ps - 1] == 0x12, "page 0 bytes match frame 11");
    expect(buf[ps + 10] == 0x20, "page 1 bytes match frame 11");
    expect(buf[2 * ps + partial_off] == 0x31, "partial region bytes match frame 11");
    expect(buf[2 * ps] == 0xCC && buf[3 * ps - 1] == 0xDD, "bytes outside partial region stay intact");
    expect(!page_is_writable(buf) && !page_is_writable(buf + ps), "full pages become read-only after load");
    expect(page_is_writable(buf + 2 * ps), "partial page stays writable after load");

    expect(sf_hist_load(10) == 0, "rollback to frame 10 succeeds");
    expect(g_sound_value == 100, "sound value matches frame 10");
    expect(buf[0] == 0x10 && buf[ps - 1] == 0x10, "page 0 bytes match frame 10");
    expect(buf[ps + 10] == 0x20, "page 1 bytes match frame 10");
    expect(buf[2 * ps + partial_off] == 0x30, "partial region bytes match frame 10");

    expect(sf_hist_load(11) == -1, "future frame 11 is dropped after rollback to 10");
    expect(sf_hist_load(999) == -1, "missing frame fails to load");

    sf_hist_stop();
    expect(sf_hist_on() == 0 && sf_hist_oldest() == -1, "stop disables history");
    expect(page_is_writable(buf) && page_is_writable(buf + ps), "stop restores write access");
    vm_free(buf, 3 * ps);
}

static void test_touch(size_t ps)
{
    uint8_t *buf = vm_alloc(3 * ps);

    expect(buf != NULL, "allocate 3 pages for touch test");
    if (!buf) {
        return;
    }

    reset_stubs(buf, ps);
    g_regions[0].p = buf;
    g_regions[0].n = 3 * ps;
    g_region_count = 1;

    memset(buf, 0x42, ps);
    memset(buf + ps, 0x43, ps);
    memset(buf + 2 * ps, 0x44, ps);

    expect(sf_hist_start(1) == 0, "start history for touch test");
    expect(!page_is_writable(buf) && !page_is_writable(buf + ps) && !page_is_writable(buf + 2 * ps),
           "all pages start read-only");

    /* Zero-byte touch should not unprotect any page. */
    sf_hist_touch(buf + 16, 0);
    expect(!page_is_writable(buf), "zero-length touch keeps page read-only");

    /* Touch across the boundary of page 0 and page 1. */
    sf_hist_touch(buf + ps - 16, 32);
    expect(page_is_writable(buf) && page_is_writable(buf + ps), "touched pages become writable before write");
    expect(!page_is_writable(buf + 2 * ps), "untouched page stays read-only");

    buf[ps - 16] = 0x99;
    buf[ps + 8] = 0x88;
    sf_hist_save(2);
    buf[ps - 16] = 0x77;
    buf[ps + 8] = 0x66;

    expect(sf_hist_load(1) == 0, "load frame 1 after touch");
    expect(buf[ps - 16] == 0x42 && buf[ps + 8] == 0x43, "pre-touch bytes are restored");

    sf_hist_stop();
    vm_free(buf, 3 * ps);
}

static void test_oldest_window(size_t ps)
{
    uint8_t *buf = vm_alloc(2 * ps);
    int f;

    expect(buf != NULL, "allocate 2 pages for oldest window test");
    if (!buf) {
        return;
    }

    reset_stubs(buf, ps);
    g_regions[0].p = buf;
    g_regions[0].n = 2 * ps;
    g_region_count = 1;
    memset(buf, 0, 2 * ps);

    expect(sf_hist_start(100) == 0, "start history at frame 100");
    for (f = 101; f <= 130; f++) {
        buf[0] = (uint8_t)f;
        sf_hist_save(f);
        if (f <= 123) {
            expect(sf_hist_oldest() == 100, "oldest stays 100 within 24-frame window");
        } else {
            expect(sf_hist_oldest() == f - 23, "oldest advances once window exceeds 24 frames");
        }
    }

    expect(sf_hist_load(106) == -1, "evicted frame 106 cannot be loaded");
    expect(sf_hist_load(107) == 0, "oldest kept frame 107 loads");
    expect(buf[0] == 107, "frame 107 restores state saved at frame 107");

    sf_hist_stop();
    vm_free(buf, 2 * ps);
}

static void test_arena_growth_reset(size_t ps)
{
    uint8_t *buf = vm_alloc(2 * ps);

    expect(buf != NULL, "allocate 2 pages for arena growth test");
    if (!buf) {
        return;
    }

    reset_stubs(buf, ps);
    g_regions[0].p = buf;
    g_regions[0].n = 2 * ps;
    g_region_count = 1;
    memset(buf, 0x51, 2 * ps);

    expect(sf_hist_start(1) == 0, "start history for arena growth test");
    buf[0] = 0x52;
    sf_hist_save(2);
    expect(sf_hist_oldest() == 1, "oldest is 1 before arena grows");

    g_arena_used = 2 * ps;
    sf_hist_save(3);
    expect(sf_hist_on() == 1, "history stays active after arena growth reset");
    expect(sf_hist_oldest() == 3, "arena growth resets history to current frame");
    expect(sf_hist_load(1) == -1 && sf_hist_load(2) == -1, "pre-reset frames are gone");
    expect(sf_hist_load(3) == 0, "new start frame 3 can be loaded");

    sf_hist_stop();
    vm_free(buf, 2 * ps);
}

static void test_pool_full_reset(size_t ps)
{
    size_t pool_pages = (size_t)(32u << 20) / ps;
    size_t total_pages = pool_pages + 4;
    uint8_t *buf = vm_alloc(total_pages * ps);
    size_t i;

    expect(buf != NULL, "allocate buffer larger than 32 MiB pool");
    if (!buf) {
        return;
    }

    reset_stubs(buf, ps);
    g_regions[0].p = buf;
    g_regions[0].n = total_pages * ps;
    g_region_count = 1;
    memset(buf, 0x11, total_pages * ps);

    expect(sf_hist_start(1) == 0, "start history for pool full test");

    /* Fill the pool via touch, then trigger faults past the pool limit. */
    if (pool_pages > 2) {
        sf_hist_touch(buf, (pool_pages - 2) * ps);
    }
    for (i = pool_pages > 2 ? pool_pages - 2 : 0; i < pool_pages + 2; i++) {
        buf[i * ps] = (uint8_t)(i & 0xFFu);
    }

    sf_hist_save(2);
    expect(sf_hist_on() == 1, "history stays active after pool full reset");
    expect(sf_hist_oldest() == 2, "pool full resets history to frame 2");
    expect(sf_hist_load(1) == -1, "frame 1 is gone after pool full reset");
    expect(sf_hist_load(2) == 0, "new start frame 2 can be loaded");

    sf_hist_stop();
    vm_free(buf, total_pages * ps);
}

int main(void)
{
    size_t ps = test_page_size();
    printf("detected OS page size: %zu\n", ps);

    test_fault_and_rollback(ps);
    test_touch(ps);
    test_oldest_window(ps);
    test_arena_growth_reset(ps);
    test_pool_full_reset(ps);

    if (g_fail) {
        fprintf(stderr, "%d checks failed\n", g_fail);
        return 1;
    }
    printf("all history tests passed\n");
    return 0;
}
