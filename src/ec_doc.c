#include "ec_internal.h"

/* --------------------------------------------------------------------------
 * Document creation & destruction
 * -------------------------------------------------------------------------- */

static ec_doc *ec_doc_alloc_base(const ec_allocator *alloc) {
    ec_allocator resolved = ec_alloc_resolve(alloc);
    ec_doc *doc = (ec_doc *)ec_alloc_mem(&resolved, sizeof(ec_doc));
    if (doc == NULL) {
        return NULL;
    }
    memset(doc, 0, sizeof(ec_doc));
    doc->alloc = resolved;
    ec_history_init(doc);
    return doc;
}

ec_doc *ec_doc_create(const ec_allocator *alloc) {
    ec_doc *doc = ec_doc_alloc_base(alloc);
    if (doc == NULL) {
        return NULL;
    }
    if (ec_pt_init_empty(doc) != EC_OK) {
        ec_doc_destroy(doc);
        return NULL;
    }
    return doc;
}

ec_doc *ec_doc_create_from_bytes(const ec_allocator *alloc, const char *data,
                                 size_t len) {
    ec_doc *doc;
    char *copy = NULL;

    if (data == NULL && len > 0) {
        return NULL;
    }

    doc = ec_doc_alloc_base(alloc);
    if (doc == NULL) {
        return NULL;
    }

    if (len > 0) {
        copy = (char *)ec_alloc_mem(&doc->alloc, len);
        if (copy == NULL) {
            ec_doc_destroy(doc);
            return NULL;
        }
        memcpy(copy, data, len);
        doc->orig_data = copy;
        doc->orig_len = len;
        doc->orig_owned = true;
    }

    if (ec_pt_bulk_load_orig(doc) != EC_OK) {
        ec_doc_destroy(doc);
        return NULL;
    }
    return doc;
}

ec_doc *ec_doc_create_borrowed(const ec_allocator *alloc, const char *data,
                               size_t len, ec_release_fn release,
                               void *release_ctx) {
    ec_doc *doc;

    if (data == NULL && len > 0) {
        return NULL;
    }

    doc = ec_doc_alloc_base(alloc);
    if (doc == NULL) {
        return NULL;
    }

    doc->orig_data = data;
    doc->orig_len = len;
    doc->orig_owned = false;
    doc->orig_release = release;
    doc->orig_release_ctx = release_ctx;

    if (ec_pt_bulk_load_orig(doc) != EC_OK) {
        /* Avoid double-releasing if caller retains ownership on create failure. */
        doc->orig_release = NULL;
        ec_doc_destroy(doc);
        return NULL;
    }
    return doc;
}

void ec_doc_destroy(ec_doc *doc) {
    ec_allocator alloc;
    if (doc == NULL) {
        return;
    }
    alloc = doc->alloc;
    ec_history_destroy(doc);
    ec_pt_destroy(doc);
    ec_free_mem(&alloc, doc, sizeof(ec_doc));
}

/* --------------------------------------------------------------------------
 * Metrics & coordinate conversions
 * -------------------------------------------------------------------------- */

size_t ec_doc_byte_len(const ec_doc *doc) {
    return doc != NULL ? doc->total_bytes : 0;
}

size_t ec_doc_line_count(const ec_doc *doc) {
    return doc != NULL ? doc->total_lfs + 1 : 0;
}

uint64_t ec_doc_revision(const ec_doc *doc) {
    return doc != NULL ? doc->revision : 0;
}

ec_status ec_doc_byte_to_pos(const ec_doc *doc, size_t byte_offset,
                             ec_pos *out_pos) {
    ec_leaf_loc loc;
    size_t line;
    size_t col;

    if (doc == NULL || out_pos == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    if (byte_offset > doc->total_bytes) {
        return EC_ERR_OUT_OF_RANGE;
    }
    if (byte_offset == 0) {
        out_pos->line = 0;
        out_pos->col = 0;
        return EC_OK;
    }

    ec_pt_find_byte(doc, byte_offset, &loc);
    line = loc.lines_before_piece;

    if (loc.leaf->count > 0 && loc.piece_off > 0) {
        const ec_piece *p = &loc.leaf->u.leaf.pieces[loc.piece_idx];
        const char *base = ec_pt_piece_data(doc, p);
        size_t lfs_in_prefix = ec_count_lfs(base, loc.piece_off);
        line += lfs_in_prefix;

        if (lfs_in_prefix > 0) {
            /* Last '\n' before byte_offset lies inside this piece. */
            size_t scan = loc.piece_off;
            while (scan > 0 && base[scan - 1] != '\n') {
                scan--;
            }
            col = loc.piece_off - scan;
            out_pos->line = line;
            out_pos->col = col;
            return EC_OK;
        }
    }

    /* Fast O(log N) fallback for lines spanning multiple pieces. */
    col = byte_offset - ec_pt_line_start_byte(doc, line);
    out_pos->line = line;
    out_pos->col = col;
    return EC_OK;
}

ec_status ec_doc_line_range(const ec_doc *doc, size_t line,
                            bool include_newline, ec_range *out_range) {
    size_t line_count;
    size_t start;
    size_t end;

    if (doc == NULL || out_range == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    line_count = ec_doc_line_count(doc);
    if (line >= line_count) {
        return EC_ERR_OUT_OF_RANGE;
    }

    start = ec_pt_line_start_byte(doc, line);
    if (line + 1 < line_count) {
        end = ec_pt_line_start_byte(doc, line + 1);
        if (!include_newline && end > start) {
            end--; /* exclude trailing '\n' */
        }
    } else {
        end = doc->total_bytes;
    }

    out_range->start = start;
    out_range->end = end;
    return EC_OK;
}

ec_status ec_doc_pos_to_byte(const ec_doc *doc, ec_pos pos, size_t *out_byte) {
    ec_range r;
    ec_status st;
    size_t line_len;

    if (doc == NULL || out_byte == NULL) {
        return EC_ERR_INVALID_ARG;
    }

    st = ec_doc_line_range(doc, pos.line, false, &r);
    if (st != EC_OK) {
        return st;
    }

    line_len = r.end - r.start;
    *out_byte = r.start + ec_min_size(pos.col, line_len);
    return EC_OK;
}

/* --------------------------------------------------------------------------
 * Mutations
 * -------------------------------------------------------------------------- */

ec_status ec_doc_insert(ec_doc *doc, size_t byte_offset, const char *data,
                        size_t len) {
    if (doc == NULL || (data == NULL && len > 0)) {
        return EC_ERR_INVALID_ARG;
    }
    if (len == 0) {
        return byte_offset <= doc->total_bytes ? EC_OK : EC_ERR_OUT_OF_RANGE;
    }
    return ec_doc_apply_edit(doc, byte_offset, 0, data, len);
}

ec_status ec_doc_delete(ec_doc *doc, size_t byte_offset, size_t len) {
    if (doc == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    if (len == 0) {
        return byte_offset <= doc->total_bytes ? EC_OK : EC_ERR_OUT_OF_RANGE;
    }
    return ec_doc_apply_edit(doc, byte_offset, len, NULL, 0);
}

ec_status ec_doc_replace(ec_doc *doc, size_t byte_offset, size_t del_len,
                         const char *data, size_t ins_len) {
    if (doc == NULL || (data == NULL && ins_len > 0)) {
        return EC_ERR_INVALID_ARG;
    }
    if (byte_offset > doc->total_bytes ||
        del_len > doc->total_bytes - byte_offset) {
        return EC_ERR_OUT_OF_RANGE;
    }
    if (del_len == 0 && ins_len == 0) {
        return EC_OK;
    }
    return ec_doc_apply_edit(doc, byte_offset, del_len, data, ins_len);
}

/* --------------------------------------------------------------------------
 * Zero-copy chunk iteration & copy
 * -------------------------------------------------------------------------- */

ec_status ec_doc_iter_init(const ec_doc *doc, size_t byte_offset, size_t len,
                           ec_chunk_iter *out_iter) {
    ec_leaf_loc loc;

    if (doc == NULL || out_iter == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    if (byte_offset > doc->total_bytes) {
        return EC_ERR_OUT_OF_RANGE;
    }

    out_iter->doc = doc;
    out_iter->remaining = ec_min_size(len, doc->total_bytes - byte_offset);
    if (out_iter->remaining == 0) {
        out_iter->node = NULL;
        out_iter->piece_idx = 0;
        out_iter->piece_off = 0;
        return EC_OK;
    }

    ec_pt_find_byte(doc, byte_offset, &loc);
    out_iter->node = loc.leaf;
    out_iter->piece_idx = loc.piece_idx;
    out_iter->piece_off = loc.piece_off;
    return EC_OK;
}

bool ec_doc_iter_next(ec_chunk_iter *iter, ec_slice *out_slice) {
    const ec_node *leaf;
    const ec_piece *p;
    size_t avail;
    size_t take;

    if (iter == NULL || out_slice == NULL || iter->remaining == 0 ||
        iter->node == NULL) {
        return false;
    }

    leaf = (const ec_node *)iter->node;
    while (leaf != NULL && iter->piece_idx >= leaf->count) {
        leaf = leaf->u.leaf.next;
        iter->node = leaf;
        iter->piece_idx = 0;
        iter->piece_off = 0;
    }
    if (leaf == NULL) {
        iter->remaining = 0;
        return false;
    }

    p = &leaf->u.leaf.pieces[iter->piece_idx];
    avail = p->len - iter->piece_off;
    take = ec_min_size(avail, iter->remaining);

    out_slice->ptr = ec_pt_piece_data(iter->doc, p) + iter->piece_off;
    out_slice->len = take;

    iter->remaining -= take;
    iter->piece_off += take;
    if (iter->piece_off >= p->len) {
        iter->piece_idx++;
        iter->piece_off = 0;
    }
    return true;
}

size_t ec_doc_copy(const ec_doc *doc, size_t byte_offset, char *dst,
                   size_t len) {
    ec_chunk_iter it;
    ec_slice s;
    size_t copied = 0;

    if (doc == NULL || dst == NULL || len == 0 ||
        byte_offset >= doc->total_bytes) {
        return 0;
    }

    if (ec_doc_iter_init(doc, byte_offset, len, &it) != EC_OK) {
        return 0;
    }
    while (ec_doc_iter_next(&it, &s)) {
        memcpy(dst + copied, s.ptr, s.len);
        copied += s.len;
    }
    return copied;
}

static bool ec_doc_matches_at(const ec_doc *doc, size_t byte_offset,
                              const char *needle, size_t needle_len) {
    ec_chunk_iter it;
    ec_slice s;
    size_t matched = 0;

    if (ec_doc_iter_init(doc, byte_offset, needle_len, &it) != EC_OK) {
        return false;
    }
    while (ec_doc_iter_next(&it, &s)) {
        if (memcmp(s.ptr, needle + matched, s.len) != 0) {
            return false;
        }
        matched += s.len;
    }
    return matched == needle_len;
}

ec_status ec_doc_find(const ec_doc *doc, size_t start_byte, const char *needle,
                      size_t needle_len, size_t *out_match_byte) {
    ec_chunk_iter it;
    ec_slice s;
    size_t slice_doc_off;
    unsigned char first;
    ec_status st;

    if (doc == NULL || (needle == NULL && needle_len > 0)) {
        return EC_ERR_INVALID_ARG;
    }
    if (start_byte > doc->total_bytes) {
        return EC_ERR_OUT_OF_RANGE;
    }
    if (needle_len == 0) {
        if (out_match_byte != NULL) {
            *out_match_byte = start_byte;
        }
        return EC_OK;
    }
    if (needle_len > doc->total_bytes - start_byte) {
        return EC_ERR_NOT_FOUND;
    }

    st = ec_doc_iter_init(doc, start_byte, doc->total_bytes - start_byte, &it);
    if (st != EC_OK) {
        return st;
    }

    first = (unsigned char)needle[0];
    slice_doc_off = start_byte;

    while (ec_doc_iter_next(&it, &s)) {
        size_t off = 0;
        while (off < s.len) {
            const char *hit =
                (const char *)memchr(s.ptr + off, (int)first, s.len - off);
            size_t found_off;
            size_t candidate;

            if (hit == NULL) {
                break;
            }
            found_off = (size_t)(hit - s.ptr);
            candidate = slice_doc_off + found_off;

            if (needle_len > doc->total_bytes - candidate) {
                return EC_ERR_NOT_FOUND;
            }

            if (needle_len == 1 ||
                (found_off + needle_len <= s.len
                     ? memcmp(hit + 1, needle + 1, needle_len - 1) == 0
                     : ec_doc_matches_at(doc, candidate + 1, needle + 1,
                                         needle_len - 1))) {
                if (out_match_byte != NULL) {
                    *out_match_byte = candidate;
                }
                return EC_OK;
            }

            off = found_off + 1;
        }
        slice_doc_off += s.len;
    }

    return EC_ERR_NOT_FOUND;
}

/* --------------------------------------------------------------------------
 * UTF-8 navigation across piece boundaries
 * -------------------------------------------------------------------------- */

size_t ec_doc_align_char(const ec_doc *doc, size_t byte_offset) {
    char window[4];
    size_t start;
    size_t n;

    if (doc == NULL || byte_offset == 0) {
        return 0;
    }
    if (byte_offset >= doc->total_bytes) {
        return doc->total_bytes;
    }

    start = byte_offset > 3 ? byte_offset - 3 : 0;
    n = ec_doc_copy(doc, start, window, byte_offset - start + 1);
    if (n == 0) {
        return byte_offset;
    }
    return start + ec_utf8_align_down(window, byte_offset - start);
}

size_t ec_doc_prev_char(const ec_doc *doc, size_t byte_offset) {
    char window[4];
    size_t start;
    size_t clamped;

    if (doc == NULL || byte_offset == 0) {
        return 0;
    }
    clamped = ec_min_size(byte_offset, doc->total_bytes);
    if (clamped == 0) {
        return 0;
    }

    start = clamped > 4 ? clamped - 4 : 0;
    ec_doc_copy(doc, start, window, clamped - start);
    return start + ec_utf8_prev_boundary(window, clamped - start);
}

size_t ec_doc_next_char(const ec_doc *doc, size_t byte_offset) {
    char window[4];
    size_t n;

    if (doc == NULL) {
        return 0;
    }
    if (byte_offset >= doc->total_bytes) {
        return doc->total_bytes;
    }
    n = ec_doc_copy(doc, byte_offset, window, 4);
    return byte_offset + ec_utf8_next_boundary(window, n, 0);
}

bool ec_doc_debug_validate(const ec_doc *doc) {
    return ec_pt_validate(doc);
}
