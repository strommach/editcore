#include "ec_internal.h"

struct ec_mark_set {
    ec_allocator alloc;
    ec_extmark *items;
    size_t len;
    size_t cap;
    uint64_t next_id;
};

static size_t ec_mark_shift_pos(size_t pos, size_t start, size_t old_end,
                                size_t new_end, ec_gravity gravity) {
    if (pos < start) {
        return pos;
    }
    if (pos > old_end) {
        return pos - (old_end - start) + (new_end - start);
    }
    if (pos == start && start == old_end) {
        /* Pure insertion right at pos. */
        return gravity == EC_GRAVITY_RIGHT ? new_end : start;
    }
    if (pos == start) {
        /* Replacement/deletion starting at pos. */
        return gravity == EC_GRAVITY_RIGHT ? new_end : start;
    }
    if (pos == old_end) {
        return new_end;
    }
    /* Strictly inside deleted/replaced region: clamp to edit boundary. */
    return gravity == EC_GRAVITY_RIGHT ? new_end : start;
}

static size_t ec_marks_lower_bound(const ec_mark_set *marks, size_t start) {
    size_t lo = 0;
    size_t hi = marks->len;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (marks->items[mid].start < start) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

ec_mark_set *ec_marks_create(const ec_allocator *alloc) {
    ec_allocator resolved = ec_alloc_resolve(alloc);
    ec_mark_set *m =
        (ec_mark_set *)ec_alloc_mem(&resolved, sizeof(ec_mark_set));
    if (m == NULL) {
        return NULL;
    }
    memset(m, 0, sizeof(ec_mark_set));
    m->alloc = resolved;
    m->next_id = 1;
    return m;
}

void ec_marks_destroy(ec_mark_set *marks) {
    ec_allocator alloc;
    if (marks == NULL) {
        return;
    }
    alloc = marks->alloc;
    ec_free_mem(&alloc, marks->items, marks->cap * sizeof(ec_extmark));
    ec_free_mem(&alloc, marks, sizeof(ec_mark_set));
}

ec_status ec_marks_add(ec_mark_set *marks, ec_extmark mark, uint64_t *out_id) {
    size_t idx;

    if (marks == NULL || mark.end < mark.start) {
        return EC_ERR_INVALID_ARG;
    }

    if (marks->len == marks->cap) {
        size_t new_cap = marks->cap == 0 ? 16 : marks->cap * 2;
        ec_extmark *ni = (ec_extmark *)ec_realloc_mem(
            &marks->alloc, marks->items, marks->cap * sizeof(ec_extmark),
            new_cap * sizeof(ec_extmark));
        if (ni == NULL) {
            return EC_ERR_NOMEM;
        }
        marks->items = ni;
        marks->cap = new_cap;
    }

    mark.id = marks->next_id++;
    idx = ec_marks_lower_bound(marks, mark.start);
    if (idx < marks->len) {
        memmove(&marks->items[idx + 1], &marks->items[idx],
                (marks->len - idx) * sizeof(ec_extmark));
    }
    marks->items[idx] = mark;
    marks->len++;

    if (out_id != NULL) {
        *out_id = mark.id;
    }
    return EC_OK;
}

ec_status ec_marks_remove(ec_mark_set *marks, uint64_t id) {
    size_t i;
    if (marks == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    for (i = 0; i < marks->len; i++) {
        if (marks->items[i].id == id) {
            if (i + 1 < marks->len) {
                memmove(&marks->items[i], &marks->items[i + 1],
                        (marks->len - i - 1) * sizeof(ec_extmark));
            }
            marks->len--;
            return EC_OK;
        }
    }
    return EC_ERR_NOT_FOUND;
}

void ec_marks_clear_ns(ec_mark_set *marks, uint32_t ns) {
    size_t i;
    size_t w = 0;
    if (marks == NULL) {
        return;
    }
    for (i = 0; i < marks->len; i++) {
        if (marks->items[i].ns != ns) {
            marks->items[w++] = marks->items[i];
        }
    }
    marks->len = w;
}

size_t ec_marks_count(const ec_mark_set *marks) {
    return marks != NULL ? marks->len : 0;
}

ec_status ec_marks_get(const ec_mark_set *marks, uint64_t id,
                       ec_extmark *out_mark) {
    size_t i;
    if (marks == NULL || out_mark == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    for (i = 0; i < marks->len; i++) {
        if (marks->items[i].id == id) {
            *out_mark = marks->items[i];
            return EC_OK;
        }
    }
    return EC_ERR_NOT_FOUND;
}

void ec_marks_apply_delta(ec_mark_set *marks, const ec_edit_delta *delta) {
    size_t i;
    bool need_sort = false;

    if (marks == NULL || delta == NULL || marks->len == 0) {
        return;
    }

    for (i = 0; i < marks->len; i++) {
        ec_extmark *m = &marks->items[i];
        /* Fast skip: marks strictly before the edit are unchanged. */
        if (m->end < delta->start_byte) {
            continue;
        }
        m->start = ec_mark_shift_pos(m->start, delta->start_byte,
                                     delta->old_end_byte, delta->new_end_byte,
                                     m->start_gravity);
        m->end = ec_mark_shift_pos(m->end, delta->start_byte,
                                   delta->old_end_byte, delta->new_end_byte,
                                   m->end_gravity);
        if (m->end < m->start) {
            m->end = m->start;
        }
        if (i > 0 && marks->items[i - 1].start > m->start) {
            need_sort = true;
        }
    }

    if (need_sort) {
        for (i = 1; i < marks->len; i++) {
            ec_extmark key = marks->items[i];
            size_t j = i;
            while (j > 0 && marks->items[j - 1].start > key.start) {
                marks->items[j] = marks->items[j - 1];
                j--;
            }
            marks->items[j] = key;
        }
    }
}

size_t ec_marks_query(const ec_mark_set *marks, ec_range range,
                      uint32_t ns_filter, bool filter_by_ns,
                      ec_extmark *out_buf, size_t out_cap) {
    size_t i;
    size_t found = 0;

    if (marks == NULL || range.end < range.start) {
        return 0;
    }

    for (i = 0; i < marks->len; i++) {
        const ec_extmark *m = &marks->items[i];
        bool overlaps;

        /* Because marks are sorted by start, we can stop once m->start > range.end. */
        if (m->start > range.end) {
            break;
        }
        if (filter_by_ns && m->ns != ns_filter) {
            continue;
        }

        if (m->start == m->end) {
            overlaps = (m->start >= range.start && m->start <= range.end);
        } else if (range.start == range.end) {
            overlaps = (range.start >= m->start && range.start <= m->end);
        } else {
            overlaps = (m->start < range.end && m->end > range.start);
        }

        if (overlaps) {
            if (out_buf != NULL && found < out_cap) {
                out_buf[found] = *m;
            }
            found++;
        }
    }

    return found;
}
