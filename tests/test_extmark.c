#include "editcore.h"
#include "test_framework.h"

static void marks_listener(void *ctx, const ec_doc *doc,
                           const ec_edit_delta *delta) {
    (void)doc;
    ec_marks_apply_delta((ec_mark_set *)ctx, delta);
}

EC_TEST(extmark_gravity_and_edit_tracking) {
    ec_doc *doc = ec_doc_create_from_bytes(NULL, "int main(void) {}", 17);
    ec_mark_set *marks = ec_marks_create(NULL);
    uint32_t lid = 0;
    uint64_t id_kw = 0;
    uint64_t id_fn = 0;
    ec_extmark m;

    EC_ASSERT(doc != NULL && marks != NULL);
    EC_ASSERT_EQ_INT(
        ec_doc_add_change_listener(doc, marks_listener, marks, &lid), EC_OK);

    /* Mark "int" [0..3) with right-gravity start, left-gravity end. */
    memset(&m, 0, sizeof(m));
    m.start = 0;
    m.end = 3;
    m.ns = 1;
    m.tag = 10;
    m.start_gravity = EC_GRAVITY_RIGHT;
    m.end_gravity = EC_GRAVITY_LEFT;
    EC_ASSERT_EQ_INT(ec_marks_add(marks, m, &id_kw), EC_OK);

    /* Mark "main" [4..8) with left-gravity start, right-gravity end (expands). */
    m.start = 4;
    m.end = 8;
    m.ns = 1;
    m.tag = 20;
    m.start_gravity = EC_GRAVITY_LEFT;
    m.end_gravity = EC_GRAVITY_RIGHT;
    EC_ASSERT_EQ_INT(ec_marks_add(marks, m, &id_fn), EC_OK);

    /* Insert "static " (7 bytes) at offset 0 -> both marks shift +7. */
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 0, "static ", 7), EC_OK);
    EC_ASSERT_EQ_INT(ec_marks_get(marks, id_kw, &m), EC_OK);
    EC_ASSERT_EQ_SIZE(m.start, 7);
    EC_ASSERT_EQ_SIZE(m.end, 10);

    EC_ASSERT_EQ_INT(ec_marks_get(marks, id_fn, &m), EC_OK);
    EC_ASSERT_EQ_SIZE(m.start, 11);
    EC_ASSERT_EQ_SIZE(m.end, 15);

    /* Insert "_fn" (3 bytes) right at end of "main" (offset 15) -> expands! */
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 15, "_fn", 3), EC_OK);
    EC_ASSERT_EQ_INT(ec_marks_get(marks, id_fn, &m), EC_OK);
    EC_ASSERT_EQ_SIZE(m.start, 11);
    EC_ASSERT_EQ_SIZE(m.end, 18);

    /* Insert " " at end of "int" (offset 10) -> left gravity stays [7..10). */
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 10, " ", 1), EC_OK);
    EC_ASSERT_EQ_INT(ec_marks_get(marks, id_kw, &m), EC_OK);
    EC_ASSERT_EQ_SIZE(m.start, 7);
    EC_ASSERT_EQ_SIZE(m.end, 10);

    ec_doc_remove_change_listener(doc, lid);
    ec_marks_destroy(marks);
    ec_doc_destroy(doc);
}

EC_TEST(extmark_query_and_namespaces) {
    ec_mark_set *marks = ec_marks_create(NULL);
    ec_extmark m;
    ec_extmark out[8];
    ec_range q;
    size_t n;

    EC_ASSERT(marks != NULL);

    memset(&m, 0, sizeof(m));
    m.start = 0;
    m.end = 5;
    m.ns = 1;
    m.tag = 1;
    EC_ASSERT_EQ_INT(ec_marks_add(marks, m, NULL), EC_OK);

    m.start = 10;
    m.end = 20;
    m.ns = 2;
    m.tag = 2;
    EC_ASSERT_EQ_INT(ec_marks_add(marks, m, NULL), EC_OK);

    m.start = 15;
    m.end = 25;
    m.ns = 1;
    m.tag = 3;
    EC_ASSERT_EQ_INT(ec_marks_add(marks, m, NULL), EC_OK);

    q.start = 8;
    q.end = 18;
    n = ec_marks_query(marks, q, 0, false, out, 8);
    EC_ASSERT_EQ_SIZE(n, 2);
    EC_ASSERT_EQ_INT((long long)out[0].tag, 2);
    EC_ASSERT_EQ_INT((long long)out[1].tag, 3);

    n = ec_marks_query(marks, q, 1, true, out, 8);
    EC_ASSERT_EQ_SIZE(n, 1);
    EC_ASSERT_EQ_INT((long long)out[0].tag, 3);

    ec_marks_clear_ns(marks, 1);
    EC_ASSERT_EQ_SIZE(ec_marks_count(marks), 1);

    ec_marks_destroy(marks);
}

int main(void) {
    printf("== test_extmark ==\n");
    EC_RUN_TEST(extmark_gravity_and_edit_tracking);
    EC_RUN_TEST(extmark_query_and_namespaces);
    EC_TEST_SUMMARY();
}
