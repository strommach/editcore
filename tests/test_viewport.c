#include "editcore.h"
#include "test_framework.h"

EC_TEST(viewport_damage_and_scrolling) {
    /* 20 lines: "line00\nline01\n..." (7 bytes each). */
    char text[20 * 7];
    ec_doc *doc;
    ec_view *view;
    ec_damage d;
    ec_range vis;
    int i;

    for (i = 0; i < 20; i++) {
        memcpy(text + i * 7, "line00\n", 7);
        text[i * 7 + 4] = (char)('0' + (i / 10));
        text[i * 7 + 5] = (char)('0' + (i % 10));
    }

    doc = ec_doc_create_from_bytes(NULL, text, sizeof(text));
    EC_ASSERT(doc != NULL);

    view = ec_view_create(doc, 80, 5);
    EC_ASSERT(view != NULL);

    /* Initial state requires full redraw. */
    d = ec_view_take_damage(view);
    EC_ASSERT(d.dirty);
    EC_ASSERT(d.full_redraw);

    /* Clean after taking damage. */
    d = ec_view_peek_damage(view);
    EC_ASSERT(!d.dirty);

    /* Scroll to lines [5..10). */
    ec_view_scroll_to(view, 5, 0);
    vis = ec_view_visible_lines(view);
    EC_ASSERT_EQ_SIZE(vis.start, 5);
    EC_ASSERT_EQ_SIZE(vis.end, 10);
    d = ec_view_take_damage(view);
    EC_ASSERT(d.dirty && d.full_redraw);

    /* Edit on line 15 (below viewport, no line-count change) -> viewport stays clean! */
    EC_ASSERT_EQ_INT(ec_doc_replace(doc, 15 * 7, 4, "LINE", 4), EC_OK);
    d = ec_view_peek_damage(view);
    EC_ASSERT(!d.dirty);

    /* Edit on line 7 (inside viewport, same line count) -> only line 7 dirty! */
    EC_ASSERT_EQ_INT(ec_doc_replace(doc, 7 * 7, 4, "EDIT", 4), EC_OK);
    d = ec_view_take_damage(view);
    EC_ASSERT(d.dirty && !d.full_redraw);
    EC_ASSERT_EQ_SIZE(d.first_dirty_line, 7);
    EC_ASSERT_EQ_SIZE(d.last_dirty_line, 7);

    /* Insert newline on line 7 -> lines [7..9] dirty (not full_redraw). */
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 7 * 7, "new\n", 4), EC_OK);
    d = ec_view_take_damage(view);
    EC_ASSERT(d.dirty && !d.full_redraw);
    EC_ASSERT_EQ_SIZE(d.first_dirty_line, 7);
    EC_ASSERT_EQ_SIZE(d.last_dirty_line, 9);

    /* Insert newline on line 2 (above viewport) -> full_redraw! */
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 2 * 7, "shifted\n", 8), EC_OK);
    d = ec_view_take_damage(view);
    EC_ASSERT(d.dirty && d.full_redraw);

    /* Ensure visible scrolls smoothly with margin. */
    {
        ec_pos target = {18, 0};
        ec_view_ensure_visible(view, target, 1, 0);
        EC_ASSERT_EQ_SIZE(ec_view_top_line(view), 15);
    }

    ec_view_destroy(view);
    ec_doc_destroy(doc);
}

EC_TEST(streaming_search_across_piece_boundaries) {
    ec_doc *doc = ec_doc_create_from_bytes(NULL, "hello wor", 9);
    size_t pos = 0;

    EC_ASSERT(doc != NULL);
    /* Split "world" across two pieces: "wor" + "ld! editcore rocks!" */
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 9, "ld! editcore rocks!", 19), EC_OK);
    /* Insert a piece right in the middle of "editcore" to break it up too. */
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 17, "", 0), EC_OK);
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 0, "PREFIX ", 7), EC_OK);

    /* Search across boundary ("world"). */
    EC_ASSERT_EQ_INT(ec_doc_find(doc, 0, "world", 5, &pos), EC_OK);
    EC_ASSERT_EQ_SIZE(pos, 13);

    /* Search near end ("rocks!"). */
    EC_ASSERT_EQ_INT(ec_doc_find(doc, 0, "rocks!", 6, &pos), EC_OK);
    EC_ASSERT_EQ_SIZE(pos, 29);

    /* Search starting past match returns EC_ERR_NOT_FOUND. */
    EC_ASSERT_EQ_INT(ec_doc_find(doc, 14, "world", 5, &pos), EC_ERR_NOT_FOUND);

    /* Missing needle returns EC_ERR_NOT_FOUND. */
    EC_ASSERT_EQ_INT(ec_doc_find(doc, 0, "nonexistent", 11, &pos),
                     EC_ERR_NOT_FOUND);

    ec_doc_destroy(doc);
}

int main(void) {
    printf("== test_viewport ==\n");
    EC_RUN_TEST(viewport_damage_and_scrolling);
    EC_RUN_TEST(streaming_search_across_piece_boundaries);
    EC_TEST_SUMMARY();
}
