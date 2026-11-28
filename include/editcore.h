#ifndef EDITCORE_H
#define EDITCORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EC_VERSION_MAJOR 0
#define EC_VERSION_MINOR 1
#define EC_VERSION_PATCH 0

/* --------------------------------------------------------------------------
 * Status codes & core value types
 * -------------------------------------------------------------------------- */

typedef enum ec_status {
    EC_OK = 0,
    EC_ERR_NOMEM = 1,
    EC_ERR_INVALID_ARG = 2,
    EC_ERR_OUT_OF_RANGE = 3,
    EC_ERR_TX_ACTIVE = 4,
    EC_ERR_NO_TX = 5,
    EC_ERR_EMPTY = 6,
    EC_ERR_NOT_FOUND = 7
} ec_status;

typedef struct ec_allocator {
    void *(*alloc)(void *ctx, size_t size);
    void *(*realloc)(void *ctx, void *ptr, size_t old_size, size_t new_size);
    void (*free)(void *ctx, void *ptr, size_t size);
    void *ctx;
} ec_allocator;

typedef struct ec_slice {
    const char *ptr;
    size_t len;
} ec_slice;

/* Half-open byte range [start, end). */
typedef struct ec_range {
    size_t start;
    size_t end;
} ec_range;

/* 0-based line index and 0-based byte offset within that line. */
typedef struct ec_pos {
    size_t line;
    size_t col;
} ec_pos;

/* Returns the default libc-backed allocator. */
ec_allocator ec_default_allocator(void);

/* --------------------------------------------------------------------------
 * UTF-8 utilities (stateless, zero-allocation)
 * -------------------------------------------------------------------------- */

/* Returns true if byte is a UTF-8 continuation byte (10xxxxxx). */
bool ec_utf8_is_cont(unsigned char byte);

/* Returns expected byte length (1..4) for lead_byte, or 0 if invalid. */
size_t ec_utf8_char_len(unsigned char lead_byte);

/* Decodes one UTF-8 codepoint at buf[0..len). Returns bytes consumed (1..4),
 * or 0 if len == 0. On malformed bytes, consumes 1 byte and writes U+FFFD. */
size_t ec_utf8_decode(const char *buf, size_t len, uint32_t *out_cp);

/* Encodes Unicode scalar value cp into out[4]. Returns bytes written (1..4),
 * or 0 if cp is out of range or a UTF-16 surrogate. */
size_t ec_utf8_encode(uint32_t cp, char out[4]);

/* Validates UTF-8 across buf[0..len). If invalid and out_err_offset != NULL,
 * stores the byte offset of the first invalid sequence. */
bool ec_utf8_validate(const char *buf, size_t len, size_t *out_err_offset);

/* Snaps offset down to the start of its UTF-8 codepoint (at most 3 bytes). */
size_t ec_utf8_align_down(const char *buf, size_t offset);

/* Steps backward from offset to the previous UTF-8 codepoint boundary. */
size_t ec_utf8_prev_boundary(const char *buf, size_t offset);

/* Steps forward from offset to the next UTF-8 codepoint boundary within len. */
size_t ec_utf8_next_boundary(const char *buf, size_t len, size_t offset);

/* Counts codepoints (including replacement steps for malformed bytes). */
size_t ec_utf8_count_codepoints(const char *buf, size_t len);

/* --------------------------------------------------------------------------
 * Document (B-Tree Piece Table)
 * -------------------------------------------------------------------------- */

typedef struct ec_doc ec_doc;

/* Optional release callback for zero-copy borrowed buffers (e.g., munmap). */
typedef void (*ec_release_fn)(void *ctx, const char *data, size_t len);

/* Zero-copy streaming iterator across document byte ranges. */
typedef struct ec_chunk_iter {
    const ec_doc *doc;
    const void *node;
    size_t piece_idx;
    size_t piece_off;
    size_t remaining;
} ec_chunk_iter;

/* Creates an empty document. Pass NULL for the default libc allocator. */
ec_doc *ec_doc_create(const ec_allocator *alloc);

/* Creates a document initialized with an owned copy of data[0..len). */
ec_doc *ec_doc_create_from_bytes(const ec_allocator *alloc, const char *data,
                                 size_t len);

/* Creates a document referencing data[0..len) with zero copy.
 * If release != NULL, release(release_ctx, data, len) is called on destroy. */
ec_doc *ec_doc_create_borrowed(const ec_allocator *alloc, const char *data,
                               size_t len, ec_release_fn release,
                               void *release_ctx);

void ec_doc_destroy(ec_doc *doc);

/* Document metrics. Empty document has byte_len == 0 and line_count == 1. */
size_t ec_doc_byte_len(const ec_doc *doc);
size_t ec_doc_line_count(const ec_doc *doc);
uint64_t ec_doc_revision(const ec_doc *doc);

/* Coordinate conversion. Lines are delimited by '\n'.
 * pos.line >= line_count returns EC_ERR_OUT_OF_RANGE.
 * pos.col beyond line end clamps to the end of that line (before '\n'). */
ec_status ec_doc_byte_to_pos(const ec_doc *doc, size_t byte_offset,
                             ec_pos *out_pos);
ec_status ec_doc_pos_to_byte(const ec_doc *doc, ec_pos pos, size_t *out_byte);

/* Returns the byte range [start, end) of 0-based line.
 * When include_newline is false, excludes the trailing '\n' if present. */
ec_status ec_doc_line_range(const ec_doc *doc, size_t line,
                            bool include_newline, ec_range *out_range);

/* Core mutations. */
ec_status ec_doc_insert(ec_doc *doc, size_t byte_offset, const char *data,
                        size_t len);
ec_status ec_doc_delete(ec_doc *doc, size_t byte_offset, size_t len);
ec_status ec_doc_replace(ec_doc *doc, size_t byte_offset, size_t del_len,
                         const char *data, size_t ins_len);

/* Zero-copy streaming iteration over [byte_offset, byte_offset + len). */
ec_status ec_doc_iter_init(const ec_doc *doc, size_t byte_offset, size_t len,
                           ec_chunk_iter *out_iter);
bool ec_doc_iter_next(ec_chunk_iter *iter, ec_slice *out_slice);

/* Copies up to len bytes starting at byte_offset into dst. Returns bytes copied. */
size_t ec_doc_copy(const ec_doc *doc, size_t byte_offset, char *dst,
                   size_t len);

/* Zero-copy streaming literal byte search starting at start_byte.
 * Returns EC_OK and writes match offset to out_match_byte, or EC_ERR_NOT_FOUND. */
ec_status ec_doc_find(const ec_doc *doc, size_t start_byte, const char *needle,
                      size_t needle_len, size_t *out_match_byte);

/* UTF-8 codepoint navigation across piece boundaries. */
size_t ec_doc_align_char(const ec_doc *doc, size_t byte_offset);
size_t ec_doc_prev_char(const ec_doc *doc, size_t byte_offset);
size_t ec_doc_next_char(const ec_doc *doc, size_t byte_offset);

/* Verifies internal B-tree piece table invariants (intended for tests/fuzzing). */
bool ec_doc_debug_validate(const ec_doc *doc);

/* --------------------------------------------------------------------------
 * Transactions, Edit Deltas & Linear Undo/Redo History
 * -------------------------------------------------------------------------- */

/* Incremental change notification (compatible with Tree-sitter TSInputEdit). */
typedef struct ec_edit_delta {
    size_t start_byte;
    size_t old_end_byte;
    size_t new_end_byte;
    ec_pos start_pos;
    ec_pos old_end_pos;
    ec_pos new_end_pos;
    uint64_t revision;
} ec_edit_delta;

typedef void (*ec_change_fn)(void *ctx, const ec_doc *doc,
                             const ec_edit_delta *delta);

/* Registers/unregisters change listeners notified after every mutation/undo/redo. */
ec_status ec_doc_add_change_listener(ec_doc *doc, ec_change_fn fn, void *ctx,
                                     uint32_t *out_id);
ec_status ec_doc_remove_change_listener(ec_doc *doc, uint32_t listener_id);

/* Atomic edit transactions. Multiple edits between begin/commit undo together. */
ec_status ec_doc_tx_begin(ec_doc *doc);
ec_status ec_doc_tx_commit(ec_doc *doc);
ec_status ec_doc_tx_abort(ec_doc *doc);
bool ec_doc_tx_active(const ec_doc *doc);

/* Linear undo/redo stack (zero-copy piece history). */
ec_status ec_doc_undo(ec_doc *doc);
ec_status ec_doc_redo(ec_doc *doc);
bool ec_doc_can_undo(const ec_doc *doc);
bool ec_doc_can_redo(const ec_doc *doc);
size_t ec_doc_undo_depth(const ec_doc *doc);
size_t ec_doc_redo_depth(const ec_doc *doc);
void ec_doc_history_clear(ec_doc *doc);
/* max_entries == 0 means unlimited history. Default is 1024. */
void ec_doc_history_set_limit(ec_doc *doc, size_t max_entries);

/* --------------------------------------------------------------------------
 * Multi-Cursor Selections
 * -------------------------------------------------------------------------- */

typedef struct ec_cursor {
    size_t anchor;
    size_t head;
    size_t desired_col;
} ec_cursor;

typedef struct ec_sel_set ec_sel_set;

ec_range ec_cursor_range(ec_cursor c);

ec_sel_set *ec_sel_create(const ec_allocator *alloc);
void ec_sel_destroy(ec_sel_set *sel);

size_t ec_sel_count(const ec_sel_set *sel);
ec_cursor ec_sel_get(const ec_sel_set *sel, size_t index);
size_t ec_sel_primary_index(const ec_sel_set *sel);
ec_status ec_sel_set_primary(ec_sel_set *sel, size_t index);

ec_status ec_sel_set_single(ec_sel_set *sel, size_t anchor, size_t head);
ec_status ec_sel_add(ec_sel_set *sel, size_t anchor, size_t head);
void ec_sel_clear_secondary(ec_sel_set *sel);

/* Adjusts all cursor anchors/heads in response to a document edit delta. */
void ec_sel_apply_delta(ec_sel_set *sel, const ec_edit_delta *delta);

/* Atomically replaces every selected range in doc with text[0..len) and
 * collapses each cursor to the end of its inserted text. */
ec_status ec_sel_edit_replace(ec_doc *doc, ec_sel_set *sel, const char *text,
                              size_t len);

/* --------------------------------------------------------------------------
 * Extmarks / Range Overlays
 * -------------------------------------------------------------------------- */

typedef enum ec_gravity {
    EC_GRAVITY_LEFT = 0,
    EC_GRAVITY_RIGHT = 1
} ec_gravity;

typedef struct ec_extmark {
    uint64_t id;
    size_t start;
    size_t end;
    uint32_t ns;
    uint32_t tag;
    uint64_t user_data;
    ec_gravity start_gravity;
    ec_gravity end_gravity;
} ec_extmark;

typedef struct ec_mark_set ec_mark_set;

ec_mark_set *ec_marks_create(const ec_allocator *alloc);
void ec_marks_destroy(ec_mark_set *marks);

ec_status ec_marks_add(ec_mark_set *marks, ec_extmark mark, uint64_t *out_id);
ec_status ec_marks_remove(ec_mark_set *marks, uint64_t id);
void ec_marks_clear_ns(ec_mark_set *marks, uint32_t ns);
size_t ec_marks_count(const ec_mark_set *marks);
ec_status ec_marks_get(const ec_mark_set *marks, uint64_t id,
                       ec_extmark *out_mark);

/* Shifts all marks in response to a document edit delta. */
void ec_marks_apply_delta(ec_mark_set *marks, const ec_edit_delta *delta);

/* Queries marks overlapping range [start, end). If filter_by_ns is true,
 * only marks with mark.ns == ns_filter are returned. Writes up to out_cap
 * marks into out_buf and returns the total number of matching marks. */
size_t ec_marks_query(const ec_mark_set *marks, ec_range range,
                      uint32_t ns_filter, bool filter_by_ns,
                      ec_extmark *out_buf, size_t out_cap);

/* --------------------------------------------------------------------------
 * Headless Viewport & Damage Tracking
 * -------------------------------------------------------------------------- */

typedef struct ec_view ec_view;

typedef struct ec_damage {
    bool dirty;
    bool full_redraw;
    size_t first_dirty_line;
    size_t last_dirty_line; /* inclusive when dirty && !full_redraw */
    uint64_t revision;
} ec_damage;

/* Creates a headless viewport subscribed to doc's change deltas. */
ec_view *ec_view_create(ec_doc *doc, size_t width, size_t height);
void ec_view_destroy(ec_view *view);

void ec_view_resize(ec_view *view, size_t width, size_t height);
void ec_view_scroll_to(ec_view *view, size_t top_line, size_t left_col);
void ec_view_ensure_visible(ec_view *view, ec_pos pos, size_t margin_lines,
                            size_t margin_cols);

size_t ec_view_top_line(const ec_view *view);
size_t ec_view_left_col(const ec_view *view);
size_t ec_view_width(const ec_view *view);
size_t ec_view_height(const ec_view *view);

/* Half-open visible line range [start, end) clamped to doc line_count. */
ec_range ec_view_visible_lines(const ec_view *view);

/* Inspects or consumes accumulated damage state since the last render. */
ec_damage ec_view_peek_damage(const ec_view *view);
ec_damage ec_view_take_damage(ec_view *view);

#ifdef __cplusplus
}
#endif

#endif /* EDITCORE_H */
