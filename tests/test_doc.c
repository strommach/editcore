#include "editcore.h"
#include "test_framework.h"

static int release_called = 0;
static size_t release_len = 0;

static void test_release_cb(void *ctx, const char *data, size_t len) {
    int *flag = (int *)ctx;
    (void)data;
    *flag = 1;
    release_called++;
    release_len = len;
}

EC_TEST(doc_empty_and_basic_edits) {
    ec_doc *doc = ec_doc_create(NULL);
    char buf[64];
    ec_pos pos;
    size_t b = 99;

    EC_ASSERT(doc != NULL);
    EC_ASSERT(ec_doc_debug_validate(doc));
    EC_ASSERT_EQ_SIZE(ec_doc_byte_len(doc), 0);
    EC_ASSERT_EQ_SIZE(ec_doc_line_count(doc), 1);
    EC_ASSERT_EQ_INT((long long)ec_doc_revision(doc), 0);

    EC_ASSERT_EQ_INT(ec_doc_byte_to_pos(doc, 0, &pos), EC_OK);
    EC_ASSERT_EQ_SIZE(pos.line, 0);
    EC_ASSERT_EQ_SIZE(pos.col, 0);
    EC_ASSERT_EQ_INT(ec_doc_pos_to_byte(doc, pos, &b), EC_OK);
    EC_ASSERT_EQ_SIZE(b, 0);

    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 0, "hello world", 11), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_doc_byte_len(doc), 11);
    EC_ASSERT_EQ_INT((long long)ec_doc_revision(doc), 1);
    EC_ASSERT(ec_doc_debug_validate(doc));

    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 5, "\nbeautiful", 10), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_doc_byte_len(doc), 21);
    EC_ASSERT_EQ_SIZE(ec_doc_line_count(doc), 2);
    EC_ASSERT_EQ_SIZE(ec_doc_copy(doc, 0, buf, sizeof(buf)), 21);
    EC_ASSERT_MEM_EQ(buf, "hello\nbeautiful world", 21);
    EC_ASSERT(ec_doc_debug_validate(doc));

    EC_ASSERT_EQ_INT(ec_doc_delete(doc, 5, 10), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_doc_byte_len(doc), 11);
    EC_ASSERT_EQ_SIZE(ec_doc_line_count(doc), 1);
    EC_ASSERT_EQ_SIZE(ec_doc_copy(doc, 0, buf, sizeof(buf)), 11);
    EC_ASSERT_MEM_EQ(buf, "hello world", 11);
    EC_ASSERT(ec_doc_debug_validate(doc));

    EC_ASSERT_EQ_INT(ec_doc_replace(doc, 6, 5, "editcore!", 9), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_doc_copy(doc, 0, buf, sizeof(buf)), 15);
    EC_ASSERT_MEM_EQ(buf, "hello editcore!", 15);
    EC_ASSERT(ec_doc_debug_validate(doc));

    ec_doc_destroy(doc);
}

EC_TEST(doc_borrowed_zero_copy_and_release) {
    static const char orig[] = "line0\nline1\nline2\n";
    int flag = 0;
    ec_doc *doc;
    ec_chunk_iter it;
    ec_slice s;
    ec_range r;

    release_called = 0;
    release_len = 0;

    doc = ec_doc_create_borrowed(NULL, orig, sizeof(orig) - 1, test_release_cb,
                                 &flag);
    EC_ASSERT(doc != NULL);
    EC_ASSERT(ec_doc_debug_validate(doc));
    EC_ASSERT_EQ_SIZE(ec_doc_line_count(doc), 4);

    /* Verify zero-copy pointer identity before edits. */
    EC_ASSERT_EQ_INT(ec_doc_iter_init(doc, 0, sizeof(orig) - 1, &it), EC_OK);
    EC_ASSERT(ec_doc_iter_next(&it, &s));
    EC_ASSERT(s.ptr == orig);
    EC_ASSERT_EQ_SIZE(s.len, sizeof(orig) - 1);
    EC_ASSERT(!ec_doc_iter_next(&it, &s));

    EC_ASSERT_EQ_INT(ec_doc_line_range(doc, 1, false, &r), EC_OK);
    EC_ASSERT_EQ_SIZE(r.start, 6);
    EC_ASSERT_EQ_SIZE(r.end, 11);

    EC_ASSERT_EQ_INT(ec_doc_line_range(doc, 1, true, &r), EC_OK);
    EC_ASSERT_EQ_SIZE(r.start, 6);
    EC_ASSERT_EQ_SIZE(r.end, 12);

    /* Last empty line after trailing '\n'. */
    EC_ASSERT_EQ_INT(ec_doc_line_range(doc, 3, false, &r), EC_OK);
    EC_ASSERT_EQ_SIZE(r.start, 18);
    EC_ASSERT_EQ_SIZE(r.end, 18);

    ec_doc_destroy(doc);
    EC_ASSERT_EQ_INT(flag, 1);
    EC_ASSERT_EQ_INT(release_called, 1);
    EC_ASSERT_EQ_SIZE(release_len, sizeof(orig) - 1);
}

EC_TEST(doc_bulk_load_multi_level_btree) {
    /* 3 MB buffer -> ~48 pieces -> multi-level B+ tree on bulk load. */
    size_t len = 3u * 1024u * 1024u;
    char *big = (char *)malloc(len);
    ec_doc *doc;
    size_t i;
    ec_pos pos;
    size_t b = 0;

    EC_ASSERT(big != NULL);
    for (i = 0; i < len; i++) {
        big[i] = (i % 64 == 63) ? '\n' : (char)('a' + (i % 26));
    }

    doc = ec_doc_create_borrowed(NULL, big, len, NULL, NULL);
    EC_ASSERT(doc != NULL);
    EC_ASSERT(ec_doc_debug_validate(doc));
    EC_ASSERT_EQ_SIZE(ec_doc_byte_len(doc), len);
    EC_ASSERT_EQ_SIZE(ec_doc_line_count(doc), len / 64 + 1);

    /* Check line jump deep in the file. */
    pos.line = 40000;
    pos.col = 10;
    EC_ASSERT_EQ_INT(ec_doc_pos_to_byte(doc, pos, &b), EC_OK);
    EC_ASSERT_EQ_SIZE(b, 40000u * 64u + 10u);

    EC_ASSERT_EQ_INT(ec_doc_byte_to_pos(doc, b, &pos), EC_OK);
    EC_ASSERT_EQ_SIZE(pos.line, 40000);
    EC_ASSERT_EQ_SIZE(pos.col, 10);

    /* Edit in the middle and delete across multiple leaves. */
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 1000000, "INSERTED\nLINE\n", 14), EC_OK);
    EC_ASSERT(ec_doc_debug_validate(doc));
    EC_ASSERT_EQ_INT(ec_doc_delete(doc, 500000, 1500000), EC_OK);
    EC_ASSERT(ec_doc_debug_validate(doc));

    ec_doc_destroy(doc);
    free(big);
}

EC_TEST(doc_utf8_across_piece_boundaries) {
    /* Split a 4-byte emoji across two separate piece insertions. */
    const char part1[] = {'a', (char)0xF0, (char)0x9F};
    const char part2[] = {(char)0x9A, (char)0x80, 'z'};
    ec_doc *doc = ec_doc_create_from_bytes(NULL, part1, sizeof(part1));

    EC_ASSERT(doc != NULL);
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 3, part2, sizeof(part2)), EC_OK);
    EC_ASSERT(ec_doc_debug_validate(doc));

    /* Layout: 'a' [0..1), '🚀' [1..5), 'z' [5..6) */
    EC_ASSERT_EQ_SIZE(ec_doc_next_char(doc, 0), 1);
    EC_ASSERT_EQ_SIZE(ec_doc_next_char(doc, 1), 5);
    EC_ASSERT_EQ_SIZE(ec_doc_next_char(doc, 5), 6);

    EC_ASSERT_EQ_SIZE(ec_doc_prev_char(doc, 6), 5);
    EC_ASSERT_EQ_SIZE(ec_doc_prev_char(doc, 5), 1);
    EC_ASSERT_EQ_SIZE(ec_doc_prev_char(doc, 1), 0);

    EC_ASSERT_EQ_SIZE(ec_doc_align_char(doc, 3), 1);
    EC_ASSERT_EQ_SIZE(ec_doc_align_char(doc, 4), 1);

    ec_doc_destroy(doc);
}

EC_TEST(doc_sequential_typing_coalescing) {
    ec_doc *doc = ec_doc_create(NULL);
    size_t i;
    char out[2048];

    EC_ASSERT(doc != NULL);
    for (i = 0; i < 2000; i++) {
        char c = (i % 50 == 49) ? '\n' : 'x';
        EC_ASSERT_EQ_INT(ec_doc_insert(doc, i, &c, 1), EC_OK);
    }
    EC_ASSERT(ec_doc_debug_validate(doc));
    EC_ASSERT_EQ_SIZE(ec_doc_byte_len(doc), 2000);
    EC_ASSERT_EQ_SIZE(ec_doc_line_count(doc), 41);
    EC_ASSERT_EQ_SIZE(ec_doc_copy(doc, 0, out, sizeof(out)), 2000);
    EC_ASSERT_EQ_INT(out[49], '\n');
    EC_ASSERT_EQ_INT(out[50], 'x');

    ec_doc_destroy(doc);
}

int main(void) {
    printf("== test_doc ==\n");
    EC_RUN_TEST(doc_empty_and_basic_edits);
    EC_RUN_TEST(doc_borrowed_zero_copy_and_release);
    EC_RUN_TEST(doc_bulk_load_multi_level_btree);
    EC_RUN_TEST(doc_utf8_across_piece_boundaries);
    EC_RUN_TEST(doc_sequential_typing_coalescing);
    EC_TEST_SUMMARY();
}
