#include "editcore.h"
#include "test_framework.h"

typedef struct delta_log {
    ec_edit_delta last;
    size_t count;
} delta_log;

static void on_change(void *ctx, const ec_doc *doc,
                      const ec_edit_delta *delta) {
    delta_log *log = (delta_log *)ctx;
    (void)doc;
    log->last = *delta;
    log->count++;
}

EC_TEST(history_basic_undo_redo_and_coalesce) {
    ec_doc *doc = ec_doc_create(NULL);
    char buf[64];

    EC_ASSERT(doc != NULL);
    EC_ASSERT(!ec_doc_can_undo(doc));
    EC_ASSERT(!ec_doc_can_redo(doc));
    EC_ASSERT_EQ_INT(ec_doc_undo(doc), EC_ERR_EMPTY);

    /* Sequential typing exercises coalescing fast path + piece-level undo. */
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 0, "a", 1), EC_OK);
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 1, "b", 1), EC_OK);
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 2, "c", 1), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_doc_undo_depth(doc), 3);

    EC_ASSERT_EQ_INT(ec_doc_undo(doc), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_doc_copy(doc, 0, buf, sizeof(buf)), 2);
    EC_ASSERT_MEM_EQ(buf, "ab", 2);

    EC_ASSERT_EQ_INT(ec_doc_undo(doc), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_doc_copy(doc, 0, buf, sizeof(buf)), 1);
    EC_ASSERT_MEM_EQ(buf, "a", 1);

    EC_ASSERT_EQ_INT(ec_doc_redo(doc), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_doc_copy(doc, 0, buf, sizeof(buf)), 2);
    EC_ASSERT_MEM_EQ(buf, "ab", 2);

    /* New edit clears redo stack. */
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 2, "Z", 1), EC_OK);
    EC_ASSERT(!ec_doc_can_redo(doc));
    EC_ASSERT_EQ_SIZE(ec_doc_copy(doc, 0, buf, sizeof(buf)), 3);
    EC_ASSERT_MEM_EQ(buf, "abZ", 3);
    EC_ASSERT(ec_doc_debug_validate(doc));

    ec_doc_destroy(doc);
}

EC_TEST(history_transactions_commit_and_abort) {
    ec_doc *doc = ec_doc_create_from_bytes(NULL, "hello world", 11);
    char buf[64];

    EC_ASSERT(doc != NULL);

    /* Transaction commit groups multiple edits into 1 undo step. */
    EC_ASSERT_EQ_INT(ec_doc_tx_begin(doc), EC_OK);
    EC_ASSERT(ec_doc_tx_active(doc));
    EC_ASSERT_EQ_INT(ec_doc_tx_begin(doc), EC_ERR_TX_ACTIVE);
    EC_ASSERT_EQ_INT(ec_doc_undo(doc), EC_ERR_TX_ACTIVE);

    EC_ASSERT_EQ_INT(ec_doc_replace(doc, 6, 5, "editcore", 8), EC_OK);
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 0, ">>> ", 4), EC_OK);
    EC_ASSERT_EQ_INT(ec_doc_tx_commit(doc), EC_OK);
    EC_ASSERT(!ec_doc_tx_active(doc));
    EC_ASSERT_EQ_SIZE(ec_doc_undo_depth(doc), 1);

    EC_ASSERT_EQ_SIZE(ec_doc_copy(doc, 0, buf, sizeof(buf)), 18);
    EC_ASSERT_MEM_EQ(buf, ">>> hello editcore", 18);

    /* Single undo reverts both edits in the transaction. */
    EC_ASSERT_EQ_INT(ec_doc_undo(doc), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_doc_copy(doc, 0, buf, sizeof(buf)), 11);
    EC_ASSERT_MEM_EQ(buf, "hello world", 11);

    /* Single redo reapplies both edits. */
    EC_ASSERT_EQ_INT(ec_doc_redo(doc), EC_OK);
    EC_ASSERT_EQ_SIZE(ec_doc_copy(doc, 0, buf, sizeof(buf)), 18);
    EC_ASSERT_MEM_EQ(buf, ">>> hello editcore", 18);

    /* Transaction abort rolls back all edits cleanly. */
    EC_ASSERT_EQ_INT(ec_doc_tx_begin(doc), EC_OK);
    EC_ASSERT_EQ_INT(ec_doc_delete(doc, 0, 4), EC_OK);
    EC_ASSERT_EQ_INT(ec_doc_insert(doc, 5, "!!!", 3), EC_OK);
    EC_ASSERT_EQ_INT(ec_doc_tx_abort(doc), EC_OK);
    EC_ASSERT(!ec_doc_tx_active(doc));
    EC_ASSERT_EQ_SIZE(ec_doc_copy(doc, 0, buf, sizeof(buf)), 18);
    EC_ASSERT_MEM_EQ(buf, ">>> hello editcore", 18);
    EC_ASSERT_EQ_SIZE(ec_doc_undo_depth(doc), 1);
    EC_ASSERT(ec_doc_debug_validate(doc));

    ec_doc_destroy(doc);
}

EC_TEST(history_change_deltas_and_limit) {
    ec_doc *doc = ec_doc_create_from_bytes(NULL, "line0\nline1\n", 12);
    delta_log log;
    uint32_t lid = 0;
    int i;

    memset(&log, 0, sizeof(log));
    EC_ASSERT(doc != NULL);
    EC_ASSERT_EQ_INT(ec_doc_add_change_listener(doc, on_change, &log, &lid),
                     EC_OK);
    EC_ASSERT(lid != 0);

    /* Replace "line1" [6..11) with "A\nB" (3 bytes). */
    EC_ASSERT_EQ_INT(ec_doc_replace(doc, 6, 5, "A\nB", 3), EC_OK);
    EC_ASSERT_EQ_SIZE(log.count, 1);
    EC_ASSERT_EQ_SIZE(log.last.start_byte, 6);
    EC_ASSERT_EQ_SIZE(log.last.old_end_byte, 11);
    EC_ASSERT_EQ_SIZE(log.last.new_end_byte, 9);
    EC_ASSERT_EQ_SIZE(log.last.start_pos.line, 1);
    EC_ASSERT_EQ_SIZE(log.last.start_pos.col, 0);
    EC_ASSERT_EQ_SIZE(log.last.old_end_pos.line, 1);
    EC_ASSERT_EQ_SIZE(log.last.old_end_pos.col, 5);
    EC_ASSERT_EQ_SIZE(log.last.new_end_pos.line, 2);
    EC_ASSERT_EQ_SIZE(log.last.new_end_pos.col, 1);

    /* Undo emits inverse delta. */
    EC_ASSERT_EQ_INT(ec_doc_undo(doc), EC_OK);
    EC_ASSERT_EQ_SIZE(log.count, 2);
    EC_ASSERT_EQ_SIZE(log.last.start_byte, 6);
    EC_ASSERT_EQ_SIZE(log.last.old_end_byte, 9);
    EC_ASSERT_EQ_SIZE(log.last.new_end_byte, 11);
    EC_ASSERT_EQ_SIZE(log.last.old_end_pos.line, 2);
    EC_ASSERT_EQ_SIZE(log.last.new_end_pos.line, 1);
    EC_ASSERT_EQ_SIZE(log.last.new_end_pos.col, 5);

    EC_ASSERT_EQ_INT(ec_doc_remove_change_listener(doc, lid), EC_OK);
    EC_ASSERT_EQ_INT(ec_doc_remove_change_listener(doc, lid), EC_ERR_NOT_FOUND);

    /* History limit trims oldest entries cleanly. */
    ec_doc_history_set_limit(doc, 5);
    for (i = 0; i < 20; i++) {
        EC_ASSERT_EQ_INT(ec_doc_insert(doc, 0, "x", 1), EC_OK);
    }
    EC_ASSERT_EQ_SIZE(ec_doc_undo_depth(doc), 5);
    EC_ASSERT_EQ_SIZE(log.count, 2); /* listener was removed */

    ec_doc_destroy(doc);
}

EC_TEST(history_fuzz_undo_redo_snapshots) {
    /* Verify full snapshot equivalence across 200 random edits + full undo/redo. */
    enum { N_STEPS = 200 };
    char *snaps[N_STEPS + 1];
    size_t snap_lens[N_STEPS + 1];
    ec_doc *doc = ec_doc_create(NULL);
    uint64_t seed = 0x123456789ABCDEF0ULL;
    size_t i;

    EC_ASSERT(doc != NULL);
    ec_doc_history_set_limit(doc, 0); /* unlimited */

    snaps[0] = (char *)malloc(1);
    snap_lens[0] = 0;

    for (i = 1; i <= N_STEPS; i++) {
        size_t cur_len = ec_doc_byte_len(doc);
        seed ^= seed >> 12;
        seed ^= seed << 25;
        seed ^= seed >> 27;

        if ((seed % 3) != 0 || cur_len == 0) {
            char tmp[32];
            size_t len = 1 + (size_t)(seed % 24);
            size_t off = (size_t)((seed >> 8) % (cur_len + 1));
            size_t j;
            for (j = 0; j < len; j++) {
                tmp[j] = ((j + i) % 7 == 0) ? '\n' : (char)('a' + ((i + j) % 26));
            }
            EC_ASSERT_EQ_INT(ec_doc_insert(doc, off, tmp, len), EC_OK);
        } else {
            size_t off = (size_t)((seed >> 8) % cur_len);
            size_t max_d = cur_len - off;
            size_t len = 1 + (size_t)((seed >> 16) % (max_d < 32 ? max_d : 32));
            EC_ASSERT_EQ_INT(ec_doc_delete(doc, off, len), EC_OK);
        }

        snap_lens[i] = ec_doc_byte_len(doc);
        snaps[i] = (char *)malloc(snap_lens[i] > 0 ? snap_lens[i] : 1);
        ec_doc_copy(doc, 0, snaps[i], snap_lens[i]);
    }

    /* Undo all the way to 0, verifying every single state. */
    for (i = N_STEPS; i > 0; i--) {
        char *cur;
        EC_ASSERT_EQ_INT(ec_doc_undo(doc), EC_OK);
        EC_ASSERT(ec_doc_debug_validate(doc));
        EC_ASSERT_EQ_SIZE(ec_doc_byte_len(doc), snap_lens[i - 1]);
        cur = (char *)malloc(snap_lens[i - 1] > 0 ? snap_lens[i - 1] : 1);
        ec_doc_copy(doc, 0, cur, snap_lens[i - 1]);
        EC_ASSERT_MEM_EQ(cur, snaps[i - 1], snap_lens[i - 1]);
        free(cur);
    }

    /* Redo all the way to N_STEPS, verifying every single state. */
    for (i = 1; i <= N_STEPS; i++) {
        char *cur;
        EC_ASSERT_EQ_INT(ec_doc_redo(doc), EC_OK);
        EC_ASSERT(ec_doc_debug_validate(doc));
        EC_ASSERT_EQ_SIZE(ec_doc_byte_len(doc), snap_lens[i]);
        cur = (char *)malloc(snap_lens[i] > 0 ? snap_lens[i] : 1);
        ec_doc_copy(doc, 0, cur, snap_lens[i]);
        EC_ASSERT_MEM_EQ(cur, snaps[i], snap_lens[i]);
        free(cur);
    }

    for (i = 0; i <= N_STEPS; i++) {
        free(snaps[i]);
    }
    ec_doc_destroy(doc);
}

int main(void) {
    printf("== test_history ==\n");
    EC_RUN_TEST(history_basic_undo_redo_and_coalesce);
    EC_RUN_TEST(history_transactions_commit_and_abort);
    EC_RUN_TEST(history_change_deltas_and_limit);
    EC_RUN_TEST(history_fuzz_undo_redo_snapshots);
    EC_TEST_SUMMARY();
}
