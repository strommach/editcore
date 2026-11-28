#include "editcore.h"
#include "test_framework.h"

EC_TEST(utf8_encode_decode_roundtrip) {
    const uint32_t cps[] = {0x00u,   0x41u,    0x7Fu,    0x80u,    0x00E9u,
                            0x07FFu, 0x0800u,  0x20ACu,  0xD7FFu,  0xE000u,
                            0xFFFFu, 0x10000u, 0x1F680u, 0x10FFFFu};
    size_t i;

    for (i = 0; i < sizeof(cps) / sizeof(cps[0]); i++) {
        char buf[4];
        size_t n = ec_utf8_encode(cps[i], buf);
        uint32_t decoded = 0;
        size_t m;

        EC_ASSERT(n >= 1 && n <= 4);
        m = ec_utf8_decode(buf, n, &decoded);
        EC_ASSERT_EQ_SIZE(m, n);
        EC_ASSERT_EQ_INT((long long)decoded, (long long)cps[i]);
    }

    /* Invalid codepoints (surrogates & > U+10FFFF). */
    {
        char out[4];
        EC_ASSERT_EQ_SIZE(ec_utf8_encode(0xD800u, out), 0);
        EC_ASSERT_EQ_SIZE(ec_utf8_encode(0xDFFFu, out), 0);
        EC_ASSERT_EQ_SIZE(ec_utf8_encode(0x110000u, out), 0);
    }
}

EC_TEST(utf8_validation_and_malformed) {
    const char *valid = "Hello, \xC3\xA9 \xE2\x82\xAC \xF0\x9F\x9A\x80!";
    size_t err = 999;

    EC_ASSERT(ec_utf8_validate(valid, strlen(valid), &err));
    EC_ASSERT_EQ_SIZE(err, 999);
    EC_ASSERT_EQ_SIZE(ec_utf8_count_codepoints(valid, strlen(valid)), 13);

    /* Overlong 2-byte sequence (C0 AF). */
    {
        const char bad[] = {'a', (char)0xC0, (char)0xAF, 'b'};
        uint32_t cp = 0;
        EC_ASSERT(!ec_utf8_validate(bad, sizeof(bad), &err));
        EC_ASSERT_EQ_SIZE(err, 1);
        EC_ASSERT_EQ_SIZE(ec_utf8_decode(bad + 1, sizeof(bad) - 1, &cp), 1);
        EC_ASSERT_EQ_INT((long long)cp, 0xFFFD);
    }

    /* UTF-16 surrogate in UTF-8 (ED A0 80). */
    {
        const char bad[] = {(char)0xED, (char)0xA0, (char)0x80};
        EC_ASSERT(!ec_utf8_validate(bad, sizeof(bad), &err));
        EC_ASSERT_EQ_SIZE(err, 0);
    }

    /* Truncated 4-byte sequence. */
    {
        const char bad[] = {(char)0xF0, (char)0x9F, (char)0x9A};
        EC_ASSERT(!ec_utf8_validate(bad, sizeof(bad), &err));
        EC_ASSERT_EQ_SIZE(err, 0);
    }
}

EC_TEST(utf8_boundaries) {
    /* "a" (1) + "é" (2) + "€" (3) + "🚀" (4) = 10 bytes. */
    const char *s = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x9A\x80";
    size_t len = strlen(s);
    EC_ASSERT_EQ_SIZE(len, 10);

    /* Forward steps: 0 -> 1 -> 3 -> 6 -> 10 */
    EC_ASSERT_EQ_SIZE(ec_utf8_next_boundary(s, len, 0), 1);
    EC_ASSERT_EQ_SIZE(ec_utf8_next_boundary(s, len, 1), 3);
    EC_ASSERT_EQ_SIZE(ec_utf8_next_boundary(s, len, 3), 6);
    EC_ASSERT_EQ_SIZE(ec_utf8_next_boundary(s, len, 6), 10);
    EC_ASSERT_EQ_SIZE(ec_utf8_next_boundary(s, len, 10), 10);

    /* Backward steps: 10 -> 6 -> 3 -> 1 -> 0 */
    EC_ASSERT_EQ_SIZE(ec_utf8_prev_boundary(s, 10), 6);
    EC_ASSERT_EQ_SIZE(ec_utf8_prev_boundary(s, 6), 3);
    EC_ASSERT_EQ_SIZE(ec_utf8_prev_boundary(s, 3), 1);
    EC_ASSERT_EQ_SIZE(ec_utf8_prev_boundary(s, 1), 0);
    EC_ASSERT_EQ_SIZE(ec_utf8_prev_boundary(s, 0), 0);

    /* Align down from mid-codepoint offsets */
    EC_ASSERT_EQ_SIZE(ec_utf8_align_down(s, 2), 1);
    EC_ASSERT_EQ_SIZE(ec_utf8_align_down(s, 4), 3);
    EC_ASSERT_EQ_SIZE(ec_utf8_align_down(s, 5), 3);
    EC_ASSERT_EQ_SIZE(ec_utf8_align_down(s, 9), 6);
}

typedef struct tracking_alloc_ctx {
    size_t allocs;
    size_t frees;
    size_t bytes_live;
} tracking_alloc_ctx;

static void *track_alloc(void *ctx, size_t size) {
    tracking_alloc_ctx *t = (tracking_alloc_ctx *)ctx;
    t->allocs++;
    t->bytes_live += size;
    return malloc(size);
}

static void *track_realloc(void *ctx, void *ptr, size_t old_size,
                           size_t new_size) {
    tracking_alloc_ctx *t = (tracking_alloc_ctx *)ctx;
    t->bytes_live = t->bytes_live - old_size + new_size;
    return realloc(ptr, new_size);
}

static void track_free(void *ctx, void *ptr, size_t size) {
    tracking_alloc_ctx *t = (tracking_alloc_ctx *)ctx;
    t->frees++;
    t->bytes_live -= size;
    free(ptr);
}

EC_TEST(custom_allocator_smoke) {
    tracking_alloc_ctx ctx = {0, 0, 0};
    ec_allocator a;
    void *p;

    a.alloc = track_alloc;
    a.realloc = track_realloc;
    a.free = track_free;
    a.ctx = &ctx;

    p = a.alloc(a.ctx, 64);
    EC_ASSERT(p != NULL);
    EC_ASSERT_EQ_SIZE(ctx.bytes_live, 64);

    p = a.realloc(a.ctx, p, 64, 128);
    EC_ASSERT(p != NULL);
    EC_ASSERT_EQ_SIZE(ctx.bytes_live, 128);

    a.free(a.ctx, p, 128);
    EC_ASSERT_EQ_SIZE(ctx.bytes_live, 0);
    EC_ASSERT_EQ_SIZE(ctx.allocs, 1);
    EC_ASSERT_EQ_SIZE(ctx.frees, 1);
}

int main(void) {
    printf("== test_utf8 ==\n");
    EC_RUN_TEST(utf8_encode_decode_roundtrip);
    EC_RUN_TEST(utf8_validation_and_malformed);
    EC_RUN_TEST(utf8_boundaries);
    EC_RUN_TEST(custom_allocator_smoke);
    EC_TEST_SUMMARY();
}
