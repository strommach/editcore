#include "editcore.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct mem_tracker {
    size_t live_bytes;
    size_t peak_bytes;
    size_t alloc_count;
} mem_tracker;

static void *trk_alloc(void *ctx, size_t size) {
    mem_tracker *t = (mem_tracker *)ctx;
    t->live_bytes += size;
    if (t->live_bytes > t->peak_bytes) {
        t->peak_bytes = t->live_bytes;
    }
    t->alloc_count++;
    return malloc(size);
}

static void *trk_realloc(void *ctx, void *ptr, size_t old_size,
                         size_t new_size) {
    mem_tracker *t = (mem_tracker *)ctx;
    t->live_bytes = t->live_bytes - old_size + new_size;
    if (t->live_bytes > t->peak_bytes) {
        t->peak_bytes = t->live_bytes;
    }
    return realloc(ptr, new_size);
}

static void trk_free(void *ctx, void *ptr, size_t size) {
    mem_tracker *t = (mem_tracker *)ctx;
    t->live_bytes -= size;
    free(ptr);
}

static double elapsed_ms(clock_t start, clock_t end) {
    return (double)(end - start) * 1000.0 / (double)CLOCKS_PER_SEC;
}

static uint64_t bench_rng = 0xCAFEBABE12345678ULL;

static uint64_t next_u64(void) {
    uint64_t x = bench_rng;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    bench_rng = x;
    return x * 2685821657736338717ULL;
}

static void run_bench(size_t size_mb) {
    size_t total_len = size_mb * 1024u * 1024u;
    char *raw = (char *)malloc(total_len);
    mem_tracker trk = {0, 0, 0};
    ec_allocator alloc;
    ec_doc *doc;
    clock_t t0, t1;
    size_t i;
    size_t lines;

    if (raw == NULL) {
        fprintf(stderr, "Failed to allocate %zu MB test buffer\n", size_mb);
        exit(1);
    }

    /* Populate synthetic source file (~64-byte lines) with a needle near EOF. */
    memset(raw, 'a', total_len);
    for (i = 63; i < total_len; i += 64) {
        raw[i] = '\n';
    }
    memcpy(raw + total_len - 32, "EDITCORE_NEEDLE_EOF", 19);

    alloc.alloc = trk_alloc;
    alloc.realloc = trk_realloc;
    alloc.free = trk_free;
    alloc.ctx = &trk;

    printf("=== Huge-File Benchmark (%zu MB) ===\n", size_mb);

    /* 1. Zero-copy borrowed load. */
    t0 = clock();
    doc = ec_doc_create_borrowed(&alloc, raw, total_len, NULL, NULL);
    t1 = clock();
    if (doc == NULL) {
        fprintf(stderr, "ec_doc_create_borrowed failed\n");
        free(raw);
        exit(1);
    }
    lines = ec_doc_line_count(doc);
    printf("  Load (zero-copy):  %7.2f ms | lines=%zu | metadata=%.1f KB (%.4f%%)\n",
           elapsed_ms(t0, t1), lines, (double)trk.live_bytes / 1024.0,
           (double)trk.live_bytes * 100.0 / (double)total_len);

    /* 2. Random line <-> byte lookups (10,000 roundtrips). */
    t0 = clock();
    {
        size_t checksum = 0;
        for (i = 0; i < 10000; i++) {
            ec_pos p;
            size_t b = 0;
            p.line = (size_t)(next_u64() % lines);
            p.col = (size_t)(next_u64() % 40);
            ec_doc_pos_to_byte(doc, p, &b);
            ec_doc_byte_to_pos(doc, b, &p);
            checksum += b + p.line;
        }
        t1 = clock();
        printf("  10k pos<->byte:    %7.2f ms (%.3f us/roundtrip) [chk=%zu]\n",
               elapsed_ms(t0, t1), elapsed_ms(t0, t1) * 1000.0 / 10000.0,
               checksum & 0xFFu);
    }

    /* 3. Streaming literal search across entire file. */
    t0 = clock();
    {
        size_t match = 0;
        ec_status st = ec_doc_find(doc, 0, "EDITCORE_NEEDLE_EOF", 19, &match);
        t1 = clock();
        {
            double ms = elapsed_ms(t0, t1);
            double gbps =
                ms > 0.0 ? ((double)total_len / (1024.0 * 1024.0 * 1024.0)) /
                               (ms / 1000.0)
                         : 0.0;
            printf("  Full-file search:  %7.2f ms (%.2f GB/s) [st=%d match=%zu]\n",
                   ms, gbps, (int)st, match);
        }
    }

    /* 4. 5,000 random mid-file edits (insert + delete). */
    ec_doc_history_set_limit(doc, 256);
    t0 = clock();
    for (i = 0; i < 5000; i++) {
        size_t cur_len = ec_doc_byte_len(doc);
        size_t off = (size_t)(next_u64() % cur_len);
        if ((i & 1u) == 0) {
            ec_doc_insert(doc, off, "hello\nworld!", 12);
        } else {
            size_t del = 10;
            if (off + del > cur_len) {
                del = cur_len - off;
            }
            ec_doc_delete(doc, off, del);
        }
    }
    t1 = clock();
    printf("  5k random edits:   %7.2f ms (%.3f us/edit) | peak_meta=%.1f KB\n",
           elapsed_ms(t0, t1), elapsed_ms(t0, t1) * 1000.0 / 5000.0,
           (double)trk.peak_bytes / 1024.0);

    /* 5. Massive 50 MB delete + zero-copy undo + redo. */
    {
        size_t big_del = 50u * 1024u * 1024u;
        size_t before = ec_doc_byte_len(doc);
        t0 = clock();
        ec_doc_delete(doc, before / 4, big_del);
        ec_doc_undo(doc);
        ec_doc_redo(doc);
        ec_doc_undo(doc);
        t1 = clock();
        printf("  50MB del+undo/redo:%7.2f ms | live_meta=%.1f KB | intact=%s\n",
               elapsed_ms(t0, t1), (double)trk.live_bytes / 1024.0,
               ec_doc_byte_len(doc) == before ? "yes" : "NO");
    }

    ec_doc_destroy(doc);
    printf("  Post-destroy leak: %zu bytes\n\n", trk.live_bytes);
    free(raw);
}

int main(void) {
    run_bench(100);
    run_bench(500);
    return 0;
}
