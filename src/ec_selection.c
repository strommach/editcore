#include "ec_internal.h"

struct ec_sel_set {
    ec_allocator alloc;
    ec_cursor *items;
    size_t len;
    size_t cap;
    size_t primary;
};

ec_range ec_cursor_range(ec_cursor c) {
    ec_range r;
    if (c.anchor <= c.head) {
        r.start = c.anchor;
        r.end = c.head;
    } else {
        r.start = c.head;
        r.end = c.anchor;
    }
    return r;
}

static size_t ec_adjust_offset(size_t pos, size_t start, size_t old_end,
                               size_t new_end, bool bias_right) {
    if (pos < start) {
        return pos;
    }
    if (pos > old_end) {
        return pos - (old_end - start) + (new_end - start);
    }
    if (pos == start && start == old_end) {
        return bias_right ? new_end : start;
    }
    if (pos == old_end && old_end > start) {
        return new_end;
    }
    /* Inside replaced/deleted range: clamp to edit end/start. */
    return new_end;
}

static int ec_cursor_cmp(ec_cursor a, ec_cursor b) {
    ec_range ra = ec_cursor_range(a);
    ec_range rb = ec_cursor_range(b);
    if (ra.start != rb.start) {
        return ra.start < rb.start ? -1 : 1;
    }
    if (ra.end != rb.end) {
        return ra.end < rb.end ? -1 : 1;
    }
    return 0;
}

/* Sorts cursors by start offset and merges overlapping/duplicate selections. */
static void ec_sel_normalize(ec_sel_set *sel) {
    size_t i;
    size_t write_idx;
    ec_cursor prim;

    if (sel->len <= 1) {
        sel->primary = 0;
        return;
    }

    prim = sel->items[sel->primary < sel->len ? sel->primary : 0];

    /* Insertion sort (cursor sets are typically small and nearly sorted). */
    for (i = 1; i < sel->len; i++) {
        ec_cursor key = sel->items[i];
        size_t j = i;
        while (j > 0 && ec_cursor_cmp(sel->items[j - 1], key) > 0) {
            sel->items[j] = sel->items[j - 1];
            j--;
        }
        sel->items[j] = key;
    }

    /* Merge overlapping ranges (and identical point cursors). */
    write_idx = 0;
    for (i = 1; i < sel->len; i++) {
        ec_cursor cur = sel->items[write_idx];
        ec_cursor next = sel->items[i];
        ec_range rc = ec_cursor_range(cur);
        ec_range rn = ec_cursor_range(next);

        bool overlap = false;
        if (rc.start == rc.end && rn.start == rn.end) {
            overlap = (rc.start == rn.start);
        } else if (rc.start == rc.end) {
            overlap = (rc.start >= rn.start && rc.start <= rn.end);
        } else if (rn.start == rn.end) {
            overlap = (rn.start >= rc.start && rn.start <= rc.end);
        } else {
            overlap = (rn.start < rc.end);
        }

        if (overlap) {
            size_t merged_start = ec_min_size(rc.start, rn.start);
            size_t merged_end = ec_max_size(rc.end, rn.end);
            bool forward = cur.head >= cur.anchor;
            sel->items[write_idx].anchor = forward ? merged_start : merged_end;
            sel->items[write_idx].head = forward ? merged_end : merged_start;
            sel->items[write_idx].desired_col = cur.desired_col;
        } else {
            write_idx++;
            sel->items[write_idx] = next;
        }
    }
    sel->len = write_idx + 1;

    /* Track primary cursor index after sort/merge. */
    sel->primary = 0;
    {
        ec_range rp = ec_cursor_range(prim);
        for (i = 0; i < sel->len; i++) {
            ec_range ri = ec_cursor_range(sel->items[i]);
            if (rp.start >= ri.start && rp.end <= ri.end) {
                sel->primary = i;
                break;
            }
        }
    }
}

ec_sel_set *ec_sel_create(const ec_allocator *alloc) {
    ec_allocator resolved = ec_alloc_resolve(alloc);
    ec_sel_set *sel = (ec_sel_set *)ec_alloc_mem(&resolved, sizeof(ec_sel_set));
    if (sel == NULL) {
        return NULL;
    }
    memset(sel, 0, sizeof(ec_sel_set));
    sel->alloc = resolved;
    sel->items = (ec_cursor *)ec_alloc_mem(&resolved, 4 * sizeof(ec_cursor));
    if (sel->items == NULL) {
        ec_free_mem(&resolved, sel, sizeof(ec_sel_set));
        return NULL;
    }
    sel->cap = 4;
    sel->len = 1;
    sel->items[0].anchor = 0;
    sel->items[0].head = 0;
    sel->items[0].desired_col = 0;
    sel->primary = 0;
    return sel;
}

void ec_sel_destroy(ec_sel_set *sel) {
    ec_allocator alloc;
    if (sel == NULL) {
        return;
    }
    alloc = sel->alloc;
    ec_free_mem(&alloc, sel->items, sel->cap * sizeof(ec_cursor));
    ec_free_mem(&alloc, sel, sizeof(ec_sel_set));
}

size_t ec_sel_count(const ec_sel_set *sel) {
    return sel != NULL ? sel->len : 0;
}

ec_cursor ec_sel_get(const ec_sel_set *sel, size_t index) {
    ec_cursor zero = {0, 0, 0};
    if (sel == NULL || index >= sel->len) {
        return zero;
    }
    return sel->items[index];
}

size_t ec_sel_primary_index(const ec_sel_set *sel) {
    return sel != NULL ? sel->primary : 0;
}

ec_status ec_sel_set_primary(ec_sel_set *sel, size_t index) {
    if (sel == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    if (index >= sel->len) {
        return EC_ERR_OUT_OF_RANGE;
    }
    sel->primary = index;
    return EC_OK;
}

ec_status ec_sel_set_single(ec_sel_set *sel, size_t anchor, size_t head) {
    if (sel == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    sel->len = 1;
    sel->primary = 0;
    sel->items[0].anchor = anchor;
    sel->items[0].head = head;
    sel->items[0].desired_col = 0;
    return EC_OK;
}

ec_status ec_sel_add(ec_sel_set *sel, size_t anchor, size_t head) {
    if (sel == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    if (sel->len == sel->cap) {
        size_t new_cap = sel->cap * 2;
        ec_cursor *ni = (ec_cursor *)ec_realloc_mem(
            &sel->alloc, sel->items, sel->cap * sizeof(ec_cursor),
            new_cap * sizeof(ec_cursor));
        if (ni == NULL) {
            return EC_ERR_NOMEM;
        }
        sel->items = ni;
        sel->cap = new_cap;
    }
    sel->items[sel->len].anchor = anchor;
    sel->items[sel->len].head = head;
    sel->items[sel->len].desired_col = 0;
    sel->primary = sel->len;
    sel->len++;
    ec_sel_normalize(sel);
    return EC_OK;
}

void ec_sel_clear_secondary(ec_sel_set *sel) {
    if (sel == NULL || sel->len <= 1) {
        return;
    }
    sel->items[0] = sel->items[sel->primary < sel->len ? sel->primary : 0];
    sel->len = 1;
    sel->primary = 0;
}

void ec_sel_apply_delta(ec_sel_set *sel, const ec_edit_delta *delta) {
    size_t i;
    if (sel == NULL || delta == NULL) {
        return;
    }
    for (i = 0; i < sel->len; i++) {
        sel->items[i].anchor =
            ec_adjust_offset(sel->items[i].anchor, delta->start_byte,
                             delta->old_end_byte, delta->new_end_byte, true);
        sel->items[i].head =
            ec_adjust_offset(sel->items[i].head, delta->start_byte,
                             delta->old_end_byte, delta->new_end_byte, true);
    }
    ec_sel_normalize(sel);
}

ec_status ec_sel_edit_replace(ec_doc *doc, ec_sel_set *sel, const char *text,
                              size_t len) {
    bool own_tx;
    size_t i;
    ptrdiff_t cumulative = 0;
    ec_status st;

    if (doc == NULL || sel == NULL || (text == NULL && len > 0)) {
        return EC_ERR_INVALID_ARG;
    }

    /* Validate all cursor ranges before mutating anything. */
    for (i = 0; i < sel->len; i++) {
        ec_range r = ec_cursor_range(sel->items[i]);
        if (r.end > ec_doc_byte_len(doc)) {
            return EC_ERR_OUT_OF_RANGE;
        }
    }

    own_tx = !ec_doc_tx_active(doc);
    if (own_tx) {
        st = ec_doc_tx_begin(doc);
        if (st != EC_OK) {
            return st;
        }
    }

    /* Apply edits back-to-front so earlier cursor offsets stay exact. */
    for (i = sel->len; i > 0; i--) {
        ec_range r = ec_cursor_range(sel->items[i - 1]);
        st = ec_doc_replace(doc, r.start, r.end - r.start, text, len);
        if (st != EC_OK) {
            if (own_tx) {
                ec_doc_tx_abort(doc);
            }
            return st;
        }
    }

    if (own_tx) {
        st = ec_doc_tx_commit(doc);
        if (st != EC_OK) {
            return st;
        }
    }

    /* Update cursor positions front-to-back accounting for net byte deltas. */
    for (i = 0; i < sel->len; i++) {
        ec_range r = ec_cursor_range(sel->items[i]);
        size_t del_len = r.end - r.start;
        size_t new_pos = (size_t)((ptrdiff_t)r.start + cumulative) + len;
        sel->items[i].anchor = new_pos;
        sel->items[i].head = new_pos;
        sel->items[i].desired_col = 0;
        cumulative += (ptrdiff_t)len - (ptrdiff_t)del_len;
    }
    ec_sel_normalize(sel);
    return EC_OK;
}
