#include "editcore.h"
#include "test_framework.h"

static void sel_listener(void *ctx, const ec_doc *doc,
                         const ec_edit_delta *delta) {
    (void)doc;
    ec_sel_apply_delta((ec_sel_set *)ctx, delta);
}

EC_TEST(selection_normalize_and_merge) {
    ec_sel_set *sel = ec_sel_create(NULL);
    ec_cursor c;

    EC_ASSERT(sel != NULL);
    EC_ASSERT_EQ_SIZE(ec_sel_count(sel), 1);

    /* Add out-of-order cursors -> sorted ascending. */
    EC_ASSERT_EQ_INT(ec_sel_set_single(sel, 20, 25), EC_OK);
    EC_ASSERT_EQ_INT(ec_sel_add(sel, 2, 5), EC_OK);
    EC_ASSERT_EQ_INT(ec_sel_add(sel, 10, 12), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_sel_count(sel), 3);

    c = ec_sel_get(sel, 0);
    EC_ASSERT_EQ_SIZE(c.anchor, 2);
    EC_ASSERT_EQ_SIZE(c.head, 5);

    c = ec_sel_get(sel, 1);
    EC_ASSERT_EQ_SIZE(c.anchor, 10);
    EC_ASSERT_EQ_SIZE(c.head, 12);

    /* Overlapping range [4, 11) merges cursors 0 and 1 into [2, 12). */
    EC_ASSERT_EQ_INT(ec_sel_add(sel, 4, 11), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_sel_count(sel), 2);
    c = ec_sel_get(sel, 0);
    EC_ASSERT_EQ_SIZE(c.anchor, 2);
    EC_ASSERT_EQ_SIZE(c.head, 12);

    /* Clear secondary collapses to primary. */
    EC_ASSERT_EQ_INT(ec_sel_set_primary(sel, 1), EC_OK);
    ec_sel_clear_secondary(sel);
    EC_ASSERT_EQ_SIZE(ec_sel_count(sel), 1);
    c = ec_sel_get(sel, 0);
    EC_ASSERT_EQ_SIZE(c.anchor, 20);
    EC_ASSERT_EQ_SIZE(c.head, 25);

    ec_sel_destroy(sel);
}

EC_TEST(selection_multi_cursor_atomic_edit_and_undo) {
    ec_doc *doc = ec_doc_create_from_bytes(NULL, "foo bar foo baz foo", 19);
    ec_sel_set *sel = ec_sel_create(NULL);
    char buf[64];
    ec_cursor c;

    EC_ASSERT(doc != NULL && sel != NULL);

    /* Select all three occurrences of "foo": [0,3), [8,11), [16,19). */
    EC_ASSERT_EQ_INT(ec_sel_set_single(sel, 0, 3), EC_OK);
    EC_ASSERT_EQ_INT(ec_sel_add(sel, 8, 11), EC_OK);
    EC_ASSERT_EQ_INT(ec_sel_add(sel, 16, 19), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_sel_count(sel), 3);

    /* Replace all three with "EDIT" in one atomic transaction. */
    EC_ASSERT_EQ_INT(ec_sel_edit_replace(doc, sel, "EDIT", 4), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_doc_copy(doc, 0, buf, sizeof(buf)), 22);
    EC_ASSERT_MEM_EQ(buf, "EDIT bar EDIT baz EDIT", 22);
    EC_ASSERT_EQ_SIZE(ec_doc_undo_depth(doc), 1);

    /* Cursors collapsed right after each "EDIT": 4, 13, 22. */
    c = ec_sel_get(sel, 0);
    EC_ASSERT_EQ_SIZE(c.head, 4);
    c = ec_sel_get(sel, 1);
    EC_ASSERT_EQ_SIZE(c.head, 13);
    c = ec_sel_get(sel, 2);
    EC_ASSERT_EQ_SIZE(c.head, 22);

    /* Single undo reverts all three replacements! */
    EC_ASSERT_EQ_INT(ec_doc_undo(doc), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_doc_copy(doc, 0, buf, sizeof(buf)), 19);
    EC_ASSERT_MEM_EQ(buf, "foo bar foo baz foo", 19);

    ec_sel_destroy(sel);
    ec_doc_destroy(doc);
}

EC_TEST(selection_tracks_doc_deltas) {
    ec_doc *doc = ec_doc_create_from_bytes(NULL, "abcdef", 6);
    ec_sel_set *sel = ec_sel_create(NULL);
    uint32_t lid = 0;
    ec_cursor c;

    EC_ASSERT(doc != NULL && sel != NULL);
    EC_ASSERT_EQ_INT(ec_sel_set_single(sel, 4, 6), EC_OK);
    EC_ASSERT_EQ_INT(ec_doc_add_change_listener(doc, sel_listener, sel, &lid),
                     EC_OK);

    /* Insert 3 bytes before cursor -> shifts [4, 6) to [7, 9). */
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 1, "XYZ", 3), EC_OK);
    c = ec_sel_get(sel, 0);
    EC_ASSERT_EQ_SIZE(c.anchor, 7);
    EC_ASSERT_EQ_SIZE(c.head, 9);

    /* Undo shifts cursor back to [4, 6). */
    EC_ASSERT_EQ_INT(ec_doc_undo(doc), EC_OK);
    c = ec_sel_get(sel, 0);
    EC_ASSERT_EQ_SIZE(c.anchor, 4);
    EC_ASSERT_EQ_SIZE(c.head, 6);

    ec_doc_remove_change_listener(doc, lid);
    ec_sel_destroy(sel);
    ec_doc_destroy(doc);
}

int main(void) {
    printf("== test_selection ==\n");
    EC_RUN_TEST(selection_normalize_and_merge);
    EC_RUN_TEST(selection_multi_cursor_atomic_edit_and_undo);
    EC_RUN_TEST(selection_tracks_doc_deltas);
    EC_TEST_SUMMARY();
}
