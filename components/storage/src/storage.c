#include "storage.h"
#include "airdrop_fast_copy.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef AIRDROP_ASYNC_SD
#include <rtthread.h>
#endif
#ifdef __linux__
#include <sys/statvfs.h>
#endif
#ifdef AIRDROP_STORAGE_TIMING
#include <ktimer.h>
extern uint64_t fsys_pwrite_calls, fsys_pwrite_sectors;
#endif

#define STORAGE_PATH_MAX 512
#define STORAGE_BUFFER_SIZE (256u * 1024u)

#ifdef AIRDROP_ASYNC_SD
/* Keep a deeper ring (16 MiB) so AWDL open-window bursts can be handed off
 * without stalling the TLS/HTTP thread while the lower-priority SD worker
 * drains.  The previous 3 MiB pool (12 x 256 KiB) still filled during the
 * 15-slot RX bursts (feed_ms ~2.7 s, alternating high/low 500 ms samples);
 * 64 x 256 KiB covers an entire ~5 s 15-slot burst (supply ~11.5 MB/s vs SD
 * ~9.3 MB/s) so the sender is not flow-controlled while SD catches up in the
 * later 9-slot phase.  wait_ms/copy_ms diagnostics split ring backpressure
 * from host memcpy time. */
#define SD_BLOCKS 64
struct sd_block {
    /* Align payload to cache line so the SD IDMA path can read/write the
     * storage block directly instead of copying through host->align_dma_buf
     * (hal_sdhost bounce buffer). */
    uint8_t data[STORAGE_BUFFER_SIZE] __attribute__((aligned(64)));
    storage_writer *owner;
    size_t len;
} __attribute__((aligned(64)));
static rt_mailbox_t pending;
static rt_sem_t completed;
static unsigned sd_idle, staging_id;
static struct sd_block *pool;
static void *pool_alloc;
static void sd_worker(void *arg);
#endif

struct storage_writer {
    int fd;
    char final_path[STORAGE_PATH_MAX];
    char temp_path[STORAGE_PATH_MAX];
    bool append;
    bool failed;
    bool ram_mount;
    bool ram_sink;
    uint64_t rx_bytes;
    uint64_t kept_bytes;
    uint64_t fnv1a;
#ifdef AIRDROP_ASYNC_SD
    struct sd_block *partial;
    bool async;
    unsigned next, outstanding, io_failed;
#endif
#ifdef AIRDROP_STORAGE_TIMING
    uint64_t bytes, write_us, max_write_us;
    uint64_t wait_us, copy_us;
    unsigned calls;
    uint64_t fat_w0, fat_s0;
#endif
};

static struct {
    char mount[STORAGE_PATH_MAX];
    uint32_t reserve_mb;
    bool inited;
} g_storage;

static void make_dirs(const char *path)
{
    char tmp[STORAGE_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = 0;
        (void)mkdir(tmp, 0755);
        *p = '/';
    }
    (void)mkdir(tmp, 0755);
}

int storage_sanitize_name(const char *in, char *out, size_t cap)
{
    if (!in || !out || cap < 2)
        return -1;
    while (*in == '/')
        in++;
    const char *base = strrchr(in, '/');
    if (base)
        in = base + 1;
    if (!*in || strcmp(in, ".") == 0 || strcmp(in, "..") == 0)
        return -1;
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 1 < cap; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c < 0x20 || c == '/' || c == '\\')
            out[o++] = '_';
        else
            out[o++] = (char)c;
    }
    out[o] = 0;
    return o ? 0 : -1;
}

static int build_path(const char *name, char *out, size_t cap)
{
    char clean[256];
    if (storage_sanitize_name(name, clean, sizeof(clean)) != 0)
        return -1;
    int n = snprintf(out, cap, "%s/%s", g_storage.mount, clean);
    if (n < 0 || (size_t)n >= cap)
        return -1;
    return 0;
}

int storage_init(const struct storage_config *cfg)
{
    if (!cfg || !cfg->mount_point)
        return -1;
    snprintf(g_storage.mount, sizeof(g_storage.mount), "%s", cfg->mount_point);
    g_storage.reserve_mb = cfg->reserve_mb;
#ifdef AIRDROP_ASYNC_SD
    if (strncmp(g_storage.mount, "/ram", 4) != 0 && !pool) {
        pool_alloc = malloc(SD_BLOCKS * sizeof(*pool) + 63u);
        if (pool_alloc)
            pool = (struct sd_block *)(((uintptr_t)pool_alloc + 63u) &
                                       ~(uintptr_t)63u);
        completed = rt_sem_create("sddone", 0, RT_IPC_FLAG_FIFO);
        pending = rt_mb_create("sdwrite", SD_BLOCKS, RT_IPC_FLAG_FIFO);
        /* Priority 20 (above the RX/server pthreads at 22, below main 15 and
         * tcpip 12): after each SD DMA completion the worker immediately
         * submits the next 256 KiB block instead of being preempted by RX/TLS
         * during open-window bursts.  With 24% idle CPU there is headroom, and
         * exp299's wait_ms=1963/drain_us=680 showed the ring was still
         * starved by slow block turnover. */
        rt_thread_t task = pool && completed && pending ?
            rt_thread_create("drop_sd", sd_worker, NULL, 32768, 20, 5) : NULL;
        if (!task || rt_thread_startup(task) != RT_EOK) {
            if (task) rt_thread_delete(task);
            if (completed) rt_sem_delete(completed);
            if (pending) rt_mb_delete(pending);
            free(pool_alloc);
            pool_alloc = NULL;
            pool = NULL;
            printf("[storage] using synchronous writes\n");
        }
    }
#endif
    g_storage.inited = true;
    return 0;
}

int storage_open(const char *name, bool append, storage_writer **out)
{
    if (!out || !g_storage.inited)
        return -1;
    *out = NULL;
    /* The SD card is mounted after airdropd starts on NOR boot, so create
     * the destination directory when the first file actually arrives. */
    make_dirs(g_storage.mount);
    struct storage_writer *w = calloc(1, sizeof(*w));
    if (!w)
        return -1;
    if (build_path(name, w->final_path, sizeof(w->final_path)) != 0) {
        free(w);
        return -1;
    }
    w->append = append;
    w->ram_mount = strncmp(g_storage.mount, "/ram", 4) == 0;
    w->fnv1a = 14695981039346656037ULL;
    w->fd = -1;
    if (append) {
        snprintf(w->temp_path, sizeof(w->temp_path), "%s", w->final_path);
        w->fd = open(w->final_path, O_WRONLY | O_APPEND | O_CREAT, 0666);
    } else {
        /* Concurrent uploads of the same name must not share a staging file. */
#ifdef AIRDROP_ASYNC_SD
        unsigned id = __atomic_add_fetch(&staging_id, 1, __ATOMIC_RELAXED);
        int n = snprintf(w->temp_path, sizeof(w->temp_path), "%s.%u.part",
                         w->final_path, id);
#else
        int n = snprintf(w->temp_path, sizeof(w->temp_path), "%s.part", w->final_path);
#endif
        if (n < 0 || (size_t)n >= sizeof(w->temp_path)) {
            free(w);
            return -1;
        }
        w->fd = open(w->temp_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    }
    if (w->fd < 0) {
        free(w);
        return -1;
    }
    if (!append) {
#ifdef AIRDROP_ASYNC_SD
        /* One producer owns the ring until close. Other files write directly,
         * so an idle partial writer cannot block another open. */
        w->async = __atomic_exchange_n(&sd_idle, 0, __ATOMIC_ACQUIRE);
#endif
    }
#ifdef AIRDROP_STORAGE_TIMING
    w->fat_w0 = fsys_pwrite_calls;
    w->fat_s0 = fsys_pwrite_sectors;
#endif
    *out = w;
    return 0;
}

static int write_block(storage_writer *w, const void *data, size_t len)
{
#ifdef AIRDROP_STORAGE_TIMING
    uint64_t start = ktime_get_ns();
#endif
    size_t written = 0;
    const uint8_t *p = (const uint8_t *)data;
    while (written < len) {
        ssize_t n = write(w->fd, p + written, len - written);
        if (n <= 0)
            break;
        written += (size_t)n;
    }
#ifdef AIRDROP_STORAGE_TIMING
    uint64_t us = (ktime_get_ns() - start) / 1000;
    w->write_us += us;
    if (us > w->max_write_us)
        w->max_write_us = us;
    w->bytes += written;
    w->calls++;
#endif
    return written == len ? 0 : -1;
}

#ifdef AIRDROP_ASYNC_SD
static void sd_worker(void *arg)
{
    (void)arg;
    printf("[storage] async SD: %u x %u KiB\n", SD_BLOCKS,
           (unsigned)(STORAGE_BUFFER_SIZE / 1024u));
    __atomic_store_n(&sd_idle, 1, __ATOMIC_RELEASE);
    for (;;) {
        rt_ubase_t value;
        if (rt_mb_recv(pending, &value, RT_WAITING_FOREVER) != RT_EOK) {
            rt_thread_delay(1);
            continue;
        }
        struct sd_block *block = (struct sd_block *)value;
        storage_writer *w = block->owner;
        if (!__atomic_load_n(&w->io_failed, __ATOMIC_RELAXED) &&
            write_block(w, block->data, block->len))
            __atomic_store_n(&w->io_failed, 1, __ATOMIC_RELEASE);
        /* Last access to the writer and block precedes this acknowledgement. */
        rt_sem_release(completed);
    }
}

static void wait_block(storage_writer *w)
{
    /* An interrupted wait does not transfer ownership back to the caller. */
    while (rt_sem_take(completed, RT_WAITING_FOREVER) != RT_EOK) {
        w->failed = true;
        rt_thread_delay(1);
    }
    --w->outstanding;
    if (__atomic_load_n(&w->io_failed, __ATOMIC_ACQUIRE))
        w->failed = true;
}

static void submit_block(storage_writer *w)
{
    if (rt_mb_send(pending, (rt_ubase_t)w->partial) == RT_EOK)
        ++w->outstanding;
    else
        w->failed = true;
    w->partial = NULL;
}
#endif

int storage_write(storage_writer *w, const void *data, size_t len)
{
    if (!w || w->failed)
        return -1;
    if (!w->ram_sink && w->fd < 0)
        return -1;
    if (!len)
        return 0;
    if (!data) {
        w->failed = true;
        return -1;
    }
    if (w->ram_mount) {
        const uint8_t *p = (const uint8_t *)data;
        size_t i, off = 0;
        for (i = 0; i < len; i++)
            w->fnv1a = (w->fnv1a ^ p[i]) * 1099511628211ULL;
        w->rx_bytes += len;
        if (w->ram_sink)
            return 0;
        while (off < len) {
            ssize_t n = write(w->fd, p + off, len - off);
            if (n > 0) {
                off += (size_t)n;
                continue;
            }
            /* RT-DFS ramfs returns 0 (not -1) when a 4 KiB slice cannot
             * be allocated, so any failed write during the RAM test switches
             * this file to a streaming sink instead of aborting AirDrop. */
            w->kept_bytes += off;
            w->ram_sink = true;
            if (w->fd >= 0) {
                close(w->fd);
                w->fd = -1;
            }
            (void)remove(w->temp_path);
            fprintf(stderr,
                    "[storage] RAM full: %llu bytes kept, streaming rest of %s (errno=%d)\n",
                    (unsigned long long)w->kept_bytes, w->final_path, errno);
            return 0;
        }
        w->kept_bytes += len;
        return 0;
    }
#ifdef AIRDROP_ASYNC_SD
    if (w->async) {
        const uint8_t *src = data;
        while (len) {
            if (w->outstanding == SD_BLOCKS) {
#ifdef AIRDROP_STORAGE_TIMING
                uint64_t wait_t0 = ktime_get_ns();
#endif
                wait_block(w);
#ifdef AIRDROP_STORAGE_TIMING
                w->wait_us += (ktime_get_ns() - wait_t0) / 1000;
#endif
            }
            if (w->failed || __atomic_load_n(&w->io_failed, __ATOMIC_ACQUIRE)) {
                w->failed = true;
                return -1;
            }
            if (!w->partial) {
                w->partial = &pool[w->next];
                w->next = (w->next + 1) % SD_BLOCKS;
                w->partial->owner = w;
                w->partial->len = 0;
            }
            struct sd_block *block = w->partial;
            size_t n = sizeof(block->data) - block->len;
            if (n > len) n = len;
#ifdef AIRDROP_STORAGE_TIMING
            uint64_t copy_t0 = ktime_get_ns();
#endif
            airdrop_fast_copy(block->data + block->len, src, n);
#ifdef AIRDROP_STORAGE_TIMING
            w->copy_us += (ktime_get_ns() - copy_t0) / 1000;
#endif
            block->len += n;
            src += n;
            len -= n;
            if (block->len == sizeof(block->data)) {
                submit_block(w);
                if (w->failed)
                    return -1;
            }
        }
        return 0;
    }
#endif
    if (write_block(w, data, len)) {
        w->failed = true;
        return -1;
    }
    return 0;
}

int storage_close(storage_writer *w, bool commit)
{
    if (!w)
        return -1;
#ifdef AIRDROP_ASYNC_SD
    if (w->async) {
#ifdef AIRDROP_STORAGE_TIMING
        uint64_t drain_start = ktime_get_ns();
#endif
        if (commit && !w->failed && w->partial)
            submit_block(w);
        while (w->outstanding)
            wait_block(w);
        __atomic_store_n(&sd_idle, 1, __ATOMIC_RELEASE);
#ifdef AIRDROP_STORAGE_TIMING
        fprintf(stderr, "[storage] drain_us=%llu\n",
                (unsigned long long)((ktime_get_ns() - drain_start) / 1000));
#endif
    }
#endif
    if (w->ram_sink) {
        char meta_path[STORAGE_PATH_MAX + 8];
        char meta[256];
        int n;
        if (w->fd >= 0) {
            close(w->fd);
            w->fd = -1;
        }
        (void)remove(w->temp_path);
        snprintf(meta_path, sizeof(meta_path), "%s.meta", w->final_path);
        n = snprintf(meta, sizeof(meta),
                     "received=%llu\nkept=%llu\nfnv1a=%016llx\n",
                     (unsigned long long)w->rx_bytes,
                     (unsigned long long)w->kept_bytes,
                     (unsigned long long)w->fnv1a);
        if (commit && n > 0) {
            int mfd = open(meta_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (mfd >= 0) {
                (void)write(mfd, meta, (size_t)n);
                close(mfd);
            }
        }
        fprintf(stderr,
                "[storage] RAM sink done: file=%s received=%llu kept=%llu fnv1a=%016llx commit=%d\n",
                w->final_path, (unsigned long long)w->rx_bytes,
                (unsigned long long)w->kept_bytes,
                (unsigned long long)w->fnv1a, commit);
        free(w);
        return 0;
    }
    int rc = w->failed ? -1 : 0;
#ifdef AIRDROP_STORAGE_TIMING
    uint64_t start = ktime_get_ns();
#endif
    if (w->fd >= 0 && close(w->fd) != 0)
        rc = -1;
    w->fd = -1;
    if (!w->append) {
        if (commit && rc == 0 && rename(w->temp_path, w->final_path) != 0)
            rc = -1;
        if ((!commit || rc != 0) && remove(w->temp_path) != 0 && errno != ENOENT) {
            fprintf(stderr, "[storage] cleanup failed: %s errno=%d\n", w->temp_path, errno);
            rc = -1;
        }
    }
#ifdef AIRDROP_STORAGE_TIMING
    fprintf(stderr, "[storage] bytes=%llu calls=%u fwrite_us=%llu max_us=%llu "
            "close_rename_us=%llu fat_writes=%llu fat_sectors=%llu commit=%d rc=%d "
            "wait_ms=%llu copy_ms=%llu\n",
            (unsigned long long)w->bytes, w->calls, (unsigned long long)w->write_us,
            (unsigned long long)w->max_write_us,
            (unsigned long long)((ktime_get_ns() - start) / 1000),
            (unsigned long long)(fsys_pwrite_calls - w->fat_w0),
            (unsigned long long)(fsys_pwrite_sectors - w->fat_s0),
            commit, rc,
            (unsigned long long)(w->wait_us / 1000),
            (unsigned long long)(w->copy_us / 1000));
#endif
    free(w);
    return rc;
}

int storage_write_file(const char *name, const void *data, size_t len)
{
    storage_writer *w = NULL;
    if (storage_open(name, false, &w) != 0)
        return -1;
    if (storage_write(w, data, len) != 0) {
        (void)storage_close(w, false);
        return -1;
    }
    return storage_close(w, true);
}

int storage_append_file(const char *name, const void *data, size_t len)
{
    storage_writer *w = NULL;
    if (storage_open(name, true, &w) != 0)
        return -1;
    if (storage_write(w, data, len) != 0) {
        (void)storage_close(w, false);
        return -1;
    }
    return storage_close(w, true);
}

uint64_t storage_free_bytes(void)
{
#ifdef __linux__
    struct statvfs st;
    if (statvfs(g_storage.mount, &st) != 0)
        return 0;
    uint64_t total = (uint64_t)st.f_bavail * st.f_frsize;
    uint64_t reserve = (uint64_t)g_storage.reserve_mb * 1024u * 1024u;
    return total > reserve ? total - reserve : 0;
#else
    return 0;
#endif
}

const char *storage_mount_point(void)
{
    return g_storage.mount;
}
