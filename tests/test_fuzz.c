#include "editcore.h"
#include "helper_oracle.h"
#include "test_framework.h"

/* Deterministic xorshift64* PRNG for reproducible fuzzing. */
static uint64_t rng_state = 0x9E3779B97F4A7C15ULL;

static uint64_t rng_next(void) {
    uint64_t x = rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rng_state = x;
    return x * 2685821657736338717ULL;
}

static size_t rng_range(size_t max_exclusive) {
    if (max_exclusive == 0) {
        return 0;
    }
    return (size_t)(rng_next() % max_exclusive);
}

static void fill_random_text(char *buf, size_t len) {
    static const char alphabet[] = "abcdefghij0123456789 \n\n\n";
    size_t i;
    for (i = 0; i < len; i++) {
        buf[i] = alphabet[rng_range(sizeof(alphabet) - 1)];
    }
}

static int verify_equal(const ec_doc *doc, const ec_oracle *o) {
    size_t doc_len = ec_doc_byte_len(doc);
    size_t doc_lines = ec_doc_line_count(doc);
    size_t i;

    if (!ec_doc_debug_validate(doc)) {
        fprintf(stderr, "    invariant validation failed!\n");
        return 0;
    }
    if (doc_len != o->len) {
        fprintf(stderr, "    byte_len mismatch: doc=%zu oracle=%zu\n", doc_len,
                o->len);
        return 0;
    }
    if (doc_lines != ec_oracle_line_count(o)) {
        fprintf(stderr, "    line_count mismatch: doc=%zu oracle=%zu\n",
                doc_lines, ec_oracle_line_count(o));
        return 0;
    }

    /* Stream-compare full document content. */
    {
        ec_chunk_iter it;
        ec_slice s;
        size_t pos = 0;

        if (ec_doc_iter_init(doc, 0, doc_len, &it) != EC_OK) {
            return 0;
        }
        while (ec_doc_iter_next(&it, &s)) {
            if (pos + s.len > o->len || memcmp(o->data + pos, s.ptr, s.len) != 0) {
                fprintf(stderr, "    content mismatch at byte %zu\n", pos);
                return 0;
            }
            pos += s.len;
        }
        if (pos != o->len) {
            fprintf(stderr, "    iter len mismatch: %zu vs %zu\n", pos, o->len);
            return 0;
        }
    }

    /* Spot-check byte_to_pos, pos_to_byte, and line_range. */
    for (i = 0; i < 8; i++) {
        size_t off = rng_range(o->len + 1);
        ec_pos dp, op;
        size_t back = 0;

        if (ec_doc_byte_to_pos(doc, off, &dp) != EC_OK) {
            return 0;
        }
        op = ec_oracle_byte_to_pos(o, off);
        if (dp.line != op.line || dp.col != op.col) {
            fprintf(stderr,
                    "    byte_to_pos(%zu) mismatch: doc=(%zu,%zu) oracle=(%zu,%zu)\n",
                    off, dp.line, dp.col, op.line, op.col);
            return 0;
        }
        if (ec_doc_pos_to_byte(doc, dp, &back) != EC_OK || back != off) {
            fprintf(stderr, "    pos_to_byte roundtrip failed at %zu -> %zu\n",
                    off, back);
            return 0;
        }
    }

    for (i = 0; i < 4; i++) {
        size_t line = rng_range(doc_lines);
        ec_range dr, or_r;
        bool inc = (i % 2) == 0;

        if (ec_doc_line_range(doc, line, inc, &dr) != EC_OK) {
            return 0;
        }
        or_r = ec_oracle_line_range(o, line, inc);
        if (dr.start != or_r.start || dr.end != or_r.end) {
            fprintf(stderr,
                    "    line_range(%zu, %d) mismatch: doc=[%zu,%zu) oracle=[%zu,%zu)\n",
                    line, (int)inc, dr.start, dr.end, or_r.start, or_r.end);
            return 0;
        }
    }

    return 1;
}

EC_TEST(fuzz_random_edits_from_empty) {
    ec_doc *doc = ec_doc_create(NULL);
    ec_oracle o;
    char tmp[512];
    int step;

    EC_ASSERT(doc != NULL);
    ec_oracle_init(&o);

    for (step = 0; step < 3000; step++) {
        size_t op = rng_range(100);
        if (op < 55 || o.len == 0) {
            /* Insert (mix of 1-byte typing and multi-byte bursts). */
            size_t off = rng_range(o.len + 1);
            size_t len = (rng_range(4) == 0) ? 1 : (1 + rng_range(128));
            fill_random_text(tmp, len);
            EC_ASSERT_EQ_INT(ec_doc_insert(doc, off, tmp, len), EC_OK);
            ec_oracle_insert(&o, off, tmp, len);
        } else if (op < 92) {
            /* Delete (small and large ranges). */
            size_t off = rng_range(o.len);
            size_t max_del = o.len - off;
            size_t len = (rng_range(8) == 0)
                             ? (1 + rng_range(max_del))
                             : (1 + rng_range(max_del < 64 ? max_del : 64));
            EC_ASSERT_EQ_INT(ec_doc_delete(doc, off, len), EC_OK);
            ec_oracle_delete(&o, off, len);
        } else {
            /* Replace. */
            size_t off = rng_range(o.len + 1);
            size_t max_del = o.len - off;
            size_t del_len = max_del > 0 ? rng_range(max_del < 64 ? max_del : 64) : 0;
            size_t ins_len = rng_range(96);
            fill_random_text(tmp, ins_len);
            EC_ASSERT_EQ_INT(ec_doc_replace(doc, off, del_len, tmp, ins_len),
                             EC_OK);
            ec_oracle_delete(&o, off, del_len);
            ec_oracle_insert(&o, off, tmp, ins_len);
        }

        if (step % 25 == 0 || step == 2999) {
            EC_ASSERT(verify_equal(doc, &o));
        }
    }

    /* Delete everything down to empty, then re-insert. */
    EC_ASSERT_EQ_INT(ec_doc_delete(doc, 0, o.len), EC_OK);
    ec_oracle_delete(&o, 0, o.len);
    EC_ASSERT(verify_equal(doc, &o));

    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 0, "fresh\nstart", 11), EC_OK);
    ec_oracle_insert(&o, 0, "fresh\nstart", 11);
    EC_ASSERT(verify_equal(doc, &o));

    ec_oracle_free(&o);
    ec_doc_destroy(doc);
}

EC_TEST(fuzz_random_edits_on_large_initial_buffer) {
    /* 300 KB initial buffer forces multi-piece bulk load + splits + merges. */
    size_t init_len = 300000;
    char *init_buf = (char *)malloc(init_len);
    char tmp[4096];
    ec_doc *doc;
    ec_oracle o;
    int step;

    EC_ASSERT(init_buf != NULL);
    fill_random_text(init_buf, init_len);

    doc = ec_doc_create_from_bytes(NULL, init_buf, init_len);
    EC_ASSERT(doc != NULL);
    ec_oracle_init(&o);
    ec_oracle_set(&o, init_buf, init_len);
    free(init_buf);

    EC_ASSERT(verify_equal(doc, &o));

    for (step = 0; step < 800; step++) {
        size_t op = rng_range(100);
        if (op < 50 || o.len == 0) {
            size_t off = rng_range(o.len + 1);
            size_t len = 1 + rng_range(2048);
            fill_random_text(tmp, len);
            EC_ASSERT_EQ_INT(ec_doc_insert(doc, off, tmp, len), EC_OK);
            ec_oracle_insert(&o, off, tmp, len);
        } else {
            size_t off = rng_range(o.len);
            size_t max_del = o.len - off;
            size_t len = 1 + rng_range(max_del < 4096 ? max_del : 4096);
            EC_ASSERT_EQ_INT(ec_doc_delete(doc, off, len), EC_OK);
            ec_oracle_delete(&o, off, len);
        }

        if (step % 40 == 0 || step == 799) {
            EC_ASSERT(verify_equal(doc, &o));
        }
    }

    ec_oracle_free(&o);
    ec_doc_destroy(doc);
}

int main(void) {
    printf("== test_fuzz ==\n");
    EC_RUN_TEST(fuzz_random_edits_from_empty);
    EC_RUN_TEST(fuzz_random_edits_on_large_initial_buffer);
    EC_TEST_SUMMARY();
}
