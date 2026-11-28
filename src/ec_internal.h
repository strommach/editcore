#ifndef EDITCORE_INTERNAL_H
#define EDITCORE_INTERNAL_H

#include "editcore.h"

#include <stdlib.h>
#include <string.h>

/* --------------------------------------------------------------------------
 * Allocator helpers
 * -------------------------------------------------------------------------- */

ec_allocator ec_alloc_resolve(const ec_allocator *alloc);
void *ec_alloc_mem(const ec_allocator *alloc, size_t size);
void *ec_realloc_mem(const ec_allocator *alloc, void *ptr, size_t old_size,
                     size_t new_size);
void ec_free_mem(const ec_allocator *alloc, void *ptr, size_t size);

static inline size_t ec_min_size(size_t a, size_t b) {
    return a < b ? a : b;
}

static inline size_t ec_max_size(size_t a, size_t b) {
    return a > b ? a : b;
}

/* --------------------------------------------------------------------------
 * B+ Tree Piece Table internals
 * -------------------------------------------------------------------------- */

#define EC_MAX_PIECE_BYTES 32768u
#define EC_ADD_PAGE_SIZE   65536u
#define EC_LEAF_MAX        32u
#define EC_LEAF_BULK       24u
#define EC_NODE_MAX        32u
#define EC_NODE_BULK       24u

typedef struct ec_piece {
    size_t offset;
    size_t len;
    uint32_t buf_id;   /* 0 = original buffer, >= 1 = add page (buf_id - 1) */
    uint32_t lf_count; /* number of '\n' bytes in this piece (<= 65536) */
} ec_piece;

typedef struct ec_piece_vec {
    ec_piece *items;
    size_t len;
    size_t cap;
} ec_piece_vec;

typedef struct ec_add_page {
    char *data;
    size_t used;
    size_t cap;
} ec_add_page;

typedef struct ec_node ec_node;

struct ec_node {
    bool is_leaf;
    uint16_t count;
    ec_node *parent;
    union {
        struct {
            ec_piece pieces[EC_LEAF_MAX];
            ec_node *prev;
            ec_node *next;
        } leaf;
        struct {
            ec_node *children[EC_NODE_MAX];
            size_t child_bytes[EC_NODE_MAX];
            size_t child_lines[EC_NODE_MAX];
        } inner;
    } u;
};

typedef struct ec_edit_op {
    size_t byte_offset;
    ec_piece_vec removed;
    ec_piece_vec inserted;
    size_t removed_bytes;
    size_t inserted_bytes;
} ec_edit_op;

typedef struct ec_tx_entry {
    ec_edit_op *ops;
    size_t len;
    size_t cap;
} ec_tx_entry;

typedef struct ec_tx_stack {
    ec_tx_entry *entries;
    size_t len;
    size_t cap;
} ec_tx_stack;

typedef struct ec_change_listener {
    uint32_t id;
    ec_change_fn fn;
    void *ctx;
} ec_change_listener;

struct ec_doc {
    ec_allocator alloc;

    /* Original buffer (buf_id == 0). */
    const char *orig_data;
    size_t orig_len;
    bool orig_owned;
    ec_release_fn orig_release;
    void *orig_release_ctx;

    /* Segmented append-only add buffer pool (buf_id >= 1). */
    ec_add_page *add_pages;
    size_t add_page_count;
    size_t add_page_cap;

    /* B+ tree of pieces. */
    ec_node *root;
    ec_node *first_leaf;
    ec_node *last_leaf;
    size_t total_bytes;
    size_t total_lfs;
    uint64_t revision;

    /* Transactions & linear undo/redo history. */
    ec_tx_stack undo_stack;
    ec_tx_stack redo_stack;
    ec_tx_entry active_tx;
    bool tx_active;
    size_t history_limit;

    /* Change delta listeners. */
    ec_change_listener *listeners;
    size_t listener_count;
    size_t listener_cap;
    uint32_t next_listener_id;
};

/* Counts '\n' bytes in data[0..len) using memchr. */
size_t ec_count_lfs(const char *data, size_t len);

/* Returns pointer to the backing bytes for a piece. */
const char *ec_pt_piece_data(const ec_doc *doc, const ec_piece *p);

/* Piece vector helpers. */
void ec_piece_vec_init(ec_piece_vec *v);
void ec_piece_vec_free(const ec_allocator *alloc, ec_piece_vec *v);
ec_status ec_piece_vec_push(const ec_allocator *alloc, ec_piece_vec *v,
                            ec_piece p);

/* Piece tree lifecycle & core operations. */
ec_status ec_pt_init_empty(ec_doc *doc);
ec_status ec_pt_bulk_load_orig(ec_doc *doc);
void ec_pt_destroy(ec_doc *doc);

/* Appends bytes to add-buffer pool and produces <= 64KB pieces. */
ec_status ec_pt_append_bytes(ec_doc *doc, const char *data, size_t len,
                             ec_piece_vec *out_pieces);

/* Inserts raw bytes (with in-place sequential typing coalescing).
 * If out_inserted != NULL, appends the inserted piece descriptors. */
ec_status ec_pt_insert_bytes(ec_doc *doc, size_t byte_offset, const char *data,
                             size_t len, ec_piece_vec *out_inserted);

/* Inserts an array of existing pieces at byte_offset (zero-copy for undo/redo). */
ec_status ec_pt_insert_pieces(ec_doc *doc, size_t byte_offset,
                              const ec_piece *pieces, size_t count);

/* Deletes [byte_offset, byte_offset + len). If out_removed != NULL, appends
 * the exact deleted piece descriptors (zero-copy for undo/redo). */
ec_status ec_pt_delete_range(ec_doc *doc, size_t byte_offset, size_t len,
                             ec_piece_vec *out_removed);

/* History & delta notification internals. */
void ec_history_init(ec_doc *doc);
void ec_history_destroy(ec_doc *doc);
ec_status ec_doc_apply_edit(ec_doc *doc, size_t byte_offset, size_t del_len,
                            const char *data, size_t ins_len);
void ec_doc_notify_delta(const ec_doc *doc, const ec_edit_delta *delta);

/* Tree lookup helpers. */
typedef struct ec_leaf_loc {
    ec_node *leaf;
    size_t piece_idx;
    size_t piece_off;
    size_t lines_before_piece;
    size_t bytes_before_piece;
} ec_leaf_loc;

void ec_pt_find_byte(const ec_doc *doc, size_t byte_offset,
                     ec_leaf_loc *out_loc);
size_t ec_pt_line_start_byte(const ec_doc *doc, size_t line);
void ec_pt_line_range(const ec_doc *doc, size_t line, bool include_newline,
                      ec_range *out_range);
bool ec_pt_validate(const ec_doc *doc);

#endif /* EDITCORE_INTERNAL_H */
