#include "ec_internal.h"

/* --------------------------------------------------------------------------
 * Newline scanning & piece helpers
 * -------------------------------------------------------------------------- */

/* Portable, UB-free SWAR 64-bit newline counter (8 bytes/step, branchless). */
size_t ec_count_lfs(const char *data, size_t len) {
    size_t count = 0;
    size_t i = 0;

    while (i + 8 <= len) {
        uint64_t acc = 0;
        size_t batch = (len - i) / 8;
        size_t j;
        if (batch > 31) {
            batch = 31;
        }
        for (j = 0; j < batch; j++) {
            uint64_t w;
            uint64_t x;
            uint64_t m;
            memcpy(&w, data + i, sizeof(w));
            i += 8;
            x = w ^ 0x0A0A0A0A0A0A0A0AULL;
            m = (x - 0x0101010101010101ULL) & ~x & 0x8080808080808080ULL;
            acc += (m >> 7);
        }
        count += (size_t)((acc * 0x0101010101010101ULL) >> 56);
    }

    while (i < len) {
        if (data[i] == '\n') {
            count++;
        }
        i++;
    }
    return count;
}

const char *ec_pt_piece_data(const ec_doc *doc, const ec_piece *p) {
    if (p->buf_id == 0) {
        return doc->orig_data + p->offset;
    }
    return doc->add_pages[p->buf_id - 1].data + p->offset;
}

void ec_piece_vec_init(ec_piece_vec *v) {
    v->items = NULL;
    v->len = 0;
    v->cap = 0;
}

void ec_piece_vec_free(const ec_allocator *alloc, ec_piece_vec *v) {
    if (v->items != NULL) {
        ec_free_mem(alloc, v->items, v->cap * sizeof(ec_piece));
    }
    v->items = NULL;
    v->len = 0;
    v->cap = 0;
}

ec_status ec_piece_vec_push(const ec_allocator *alloc, ec_piece_vec *v,
                            ec_piece p) {
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 8 : v->cap * 2;
        ec_piece *ni = (ec_piece *)ec_realloc_mem(
            alloc, v->items, v->cap * sizeof(ec_piece),
            new_cap * sizeof(ec_piece));
        if (ni == NULL) {
            return EC_ERR_NOMEM;
        }
        v->items = ni;
        v->cap = new_cap;
    }
    v->items[v->len++] = p;
    return EC_OK;
}

/* --------------------------------------------------------------------------
 * Node allocation & summary maintenance
 * -------------------------------------------------------------------------- */

static ec_node *ec_node_new(const ec_allocator *alloc, bool is_leaf) {
    ec_node *n = (ec_node *)ec_alloc_mem(alloc, sizeof(ec_node));
    if (n == NULL) {
        return NULL;
    }
    memset(n, 0, sizeof(ec_node));
    n->is_leaf = is_leaf;
    return n;
}

static void ec_node_destroy_tree(const ec_allocator *alloc, ec_node *n) {
    if (n == NULL) {
        return;
    }
    if (!n->is_leaf) {
        uint16_t i;
        for (i = 0; i < n->count; i++) {
            ec_node_destroy_tree(alloc, n->u.inner.children[i]);
        }
    }
    ec_free_mem(alloc, n, sizeof(ec_node));
}

static void ec_node_totals(const ec_node *n, size_t *out_bytes,
                           size_t *out_lines) {
    size_t b = 0;
    size_t l = 0;
    uint16_t i;

    if (n->is_leaf) {
        for (i = 0; i < n->count; i++) {
            b += n->u.leaf.pieces[i].len;
            l += n->u.leaf.pieces[i].lf_count;
        }
    } else {
        for (i = 0; i < n->count; i++) {
            b += n->u.inner.child_bytes[i];
            l += n->u.inner.child_lines[i];
        }
    }
    *out_bytes = b;
    *out_lines = l;
}

static uint16_t ec_find_child_idx(const ec_node *parent, const ec_node *child) {
    uint16_t i;
    for (i = 0; i < parent->count; i++) {
        if (parent->u.inner.children[i] == child) {
            return i;
        }
    }
    return parent->count;
}

/* Recomputes parent summary entries upward from node to root. */
static void ec_recompute_upward(ec_node *node) {
    ec_node *cur = node;
    while (cur != NULL && cur->parent != NULL) {
        ec_node *p = cur->parent;
        uint16_t idx = ec_find_child_idx(p, cur);
        size_t b = 0;
        size_t l = 0;
        ec_node_totals(cur, &b, &l);
        p->u.inner.child_bytes[idx] = b;
        p->u.inner.child_lines[idx] = l;
        cur = p;
    }
}

/* --------------------------------------------------------------------------
 * Add-buffer pool (segmented append-only pages)
 * -------------------------------------------------------------------------- */

static ec_status ec_add_pool_push_page(ec_doc *doc, size_t cap,
                                       uint32_t *out_buf_id) {
    ec_add_page page;

    if (doc->add_page_count == doc->add_page_cap) {
        size_t new_cap = doc->add_page_cap == 0 ? 4 : doc->add_page_cap * 2;
        ec_add_page *np = (ec_add_page *)ec_realloc_mem(
            &doc->alloc, doc->add_pages,
            doc->add_page_cap * sizeof(ec_add_page),
            new_cap * sizeof(ec_add_page));
        if (np == NULL) {
            return EC_ERR_NOMEM;
        }
        doc->add_pages = np;
        doc->add_page_cap = new_cap;
    }

    page.data = (char *)ec_alloc_mem(&doc->alloc, cap);
    if (page.data == NULL) {
        return EC_ERR_NOMEM;
    }
    page.used = 0;
    page.cap = cap;

    doc->add_pages[doc->add_page_count] = page;
    doc->add_page_count++;
    *out_buf_id = (uint32_t)doc->add_page_count; /* 1-based */
    return EC_OK;
}

ec_status ec_pt_append_bytes(ec_doc *doc, const char *data, size_t len,
                             ec_piece_vec *out_pieces) {
    size_t pos = 0;

    while (pos < len) {
        size_t chunk = ec_min_size(len - pos, EC_MAX_PIECE_BYTES);
        uint32_t buf_id = 0;
        ec_add_page *page = NULL;
        ec_piece p;
        ec_status st;

        if (doc->add_page_count > 0) {
            ec_add_page *last = &doc->add_pages[doc->add_page_count - 1];
            if (last->cap - last->used >= chunk) {
                page = last;
                buf_id = (uint32_t)doc->add_page_count;
            }
        }

        if (page == NULL) {
            size_t alloc_cap = ec_max_size(EC_ADD_PAGE_SIZE, len - pos);
            /* Cap oversized single page allocations to 4 MB chunks. */
            if (alloc_cap > 4u * 1024u * 1024u) {
                alloc_cap = 4u * 1024u * 1024u;
            }
            st = ec_add_pool_push_page(doc, alloc_cap, &buf_id);
            if (st != EC_OK) {
                return st;
            }
            page = &doc->add_pages[buf_id - 1];
        }

        p.buf_id = buf_id;
        p.offset = page->used;
        p.len = chunk;
        p.lf_count = (uint32_t)ec_count_lfs(data + pos, chunk);

        memcpy(page->data + page->used, data + pos, chunk);
        page->used += chunk;

        st = ec_piece_vec_push(&doc->alloc, out_pieces, p);
        if (st != EC_OK) {
            return st;
        }
        pos += chunk;
    }

    return EC_OK;
}

/* --------------------------------------------------------------------------
 * Lifecycle & bottom-up bulk load
 * -------------------------------------------------------------------------- */

ec_status ec_pt_init_empty(ec_doc *doc) {
    ec_node *root = ec_node_new(&doc->alloc, true);
    if (root == NULL) {
        return EC_ERR_NOMEM;
    }
    doc->root = root;
    doc->first_leaf = root;
    doc->last_leaf = root;
    doc->total_bytes = 0;
    doc->total_lfs = 0;
    return EC_OK;
}

ec_status ec_pt_bulk_load_orig(ec_doc *doc) {
    size_t num_pieces;
    size_t num_leaves;
    ec_node **level = NULL;
    size_t level_len = 0;
    size_t i;
    size_t off = 0;
    size_t total_lfs = 0;

    if (doc->orig_len == 0) {
        return ec_pt_init_empty(doc);
    }

    num_pieces = (doc->orig_len + EC_MAX_PIECE_BYTES - 1) / EC_MAX_PIECE_BYTES;
    num_leaves = (num_pieces + EC_LEAF_BULK - 1) / EC_LEAF_BULK;

    level = (ec_node **)ec_alloc_mem(&doc->alloc, num_leaves * sizeof(ec_node *));
    if (level == NULL) {
        return EC_ERR_NOMEM;
    }

    /* Build linked leaf level directly. */
    for (i = 0; i < num_leaves; i++) {
        ec_node *leaf = ec_node_new(&doc->alloc, true);
        size_t take;
        size_t j;

        if (leaf == NULL) {
            size_t k;
            for (k = 0; k < i; k++) {
                ec_free_mem(&doc->alloc, level[k], sizeof(ec_node));
            }
            ec_free_mem(&doc->alloc, level, num_leaves * sizeof(ec_node *));
            return EC_ERR_NOMEM;
        }

        take = ec_min_size(EC_LEAF_BULK, num_pieces - i * EC_LEAF_BULK);
        leaf->count = (uint16_t)take;
        for (j = 0; j < take; j++) {
            size_t plen = ec_min_size(EC_MAX_PIECE_BYTES, doc->orig_len - off);
            uint32_t lfs = (uint32_t)ec_count_lfs(doc->orig_data + off, plen);
            leaf->u.leaf.pieces[j].buf_id = 0;
            leaf->u.leaf.pieces[j].offset = off;
            leaf->u.leaf.pieces[j].len = plen;
            leaf->u.leaf.pieces[j].lf_count = lfs;
            off += plen;
            total_lfs += lfs;
        }

        if (i > 0) {
            leaf->u.leaf.prev = level[i - 1];
            level[i - 1]->u.leaf.next = leaf;
        }
        level[i] = leaf;
    }

    doc->first_leaf = level[0];
    doc->last_leaf = level[num_leaves - 1];
    level_len = num_leaves;

    /* Pack internal levels bottom-up until a single root remains. */
    while (level_len > 1) {
        size_t parent_count = (level_len + EC_NODE_BULK - 1) / EC_NODE_BULK;
        ec_node **parents = (ec_node **)ec_alloc_mem(
            &doc->alloc, parent_count * sizeof(ec_node *));
        size_t p;

        if (parents == NULL) {
            for (i = 0; i < level_len; i++) {
                ec_node_destroy_tree(&doc->alloc, level[i]);
            }
            ec_free_mem(&doc->alloc, level, level_len * sizeof(ec_node *));
            doc->first_leaf = NULL;
            doc->last_leaf = NULL;
            return EC_ERR_NOMEM;
        }

        for (p = 0; p < parent_count; p++) {
            ec_node *inner = ec_node_new(&doc->alloc, false);
            size_t start = p * EC_NODE_BULK;
            size_t take = ec_min_size(EC_NODE_BULK, level_len - start);
            size_t j;

            if (inner == NULL) {
                size_t k;
                for (k = 0; k < p; k++) {
                    ec_node_destroy_tree(&doc->alloc, parents[k]);
                }
                for (k = start; k < level_len; k++) {
                    ec_node_destroy_tree(&doc->alloc, level[k]);
                }
                ec_free_mem(&doc->alloc, parents,
                            parent_count * sizeof(ec_node *));
                ec_free_mem(&doc->alloc, level, level_len * sizeof(ec_node *));
                doc->first_leaf = NULL;
                doc->last_leaf = NULL;
                return EC_ERR_NOMEM;
            }

            inner->count = (uint16_t)take;
            for (j = 0; j < take; j++) {
                ec_node *child = level[start + j];
                size_t cb = 0;
                size_t cl = 0;
                ec_node_totals(child, &cb, &cl);
                inner->u.inner.children[j] = child;
                inner->u.inner.child_bytes[j] = cb;
                inner->u.inner.child_lines[j] = cl;
                child->parent = inner;
            }
            parents[p] = inner;
        }

        ec_free_mem(&doc->alloc, level, level_len * sizeof(ec_node *));
        level = parents;
        level_len = parent_count;
    }

    doc->root = level[0];
    ec_free_mem(&doc->alloc, level, sizeof(ec_node *));
    doc->total_bytes = doc->orig_len;
    doc->total_lfs = total_lfs;
    return EC_OK;
}

void ec_pt_destroy(ec_doc *doc) {
    size_t i;

    ec_node_destroy_tree(&doc->alloc, doc->root);
    doc->root = NULL;
    doc->first_leaf = NULL;
    doc->last_leaf = NULL;

    for (i = 0; i < doc->add_page_count; i++) {
        ec_free_mem(&doc->alloc, doc->add_pages[i].data, doc->add_pages[i].cap);
    }
    ec_free_mem(&doc->alloc, doc->add_pages,
                doc->add_page_cap * sizeof(ec_add_page));
    doc->add_pages = NULL;
    doc->add_page_count = 0;
    doc->add_page_cap = 0;

    if (doc->orig_data != NULL) {
        if (doc->orig_owned) {
            ec_free_mem(&doc->alloc, (void *)doc->orig_data, doc->orig_len);
        } else if (doc->orig_release != NULL) {
            doc->orig_release(doc->orig_release_ctx, doc->orig_data,
                              doc->orig_len);
        }
    }
    doc->orig_data = NULL;
    doc->orig_len = 0;
}

/* --------------------------------------------------------------------------
 * Tree lookups (byte -> leaf/piece, line -> start byte)
 * -------------------------------------------------------------------------- */

void ec_pt_find_byte(const ec_doc *doc, size_t byte_offset,
                     ec_leaf_loc *out_loc) {
    ec_node *cur = doc->root;
    size_t acc_bytes = 0;
    size_t acc_lines = 0;
    uint16_t i;

    while (!cur->is_leaf) {
        uint16_t chosen = (uint16_t)(cur->count - 1);
        for (i = 0; i < cur->count; i++) {
            size_t cb = cur->u.inner.child_bytes[i];
            if (byte_offset < acc_bytes + cb ||
                (byte_offset == acc_bytes + cb && i + 1 == cur->count)) {
                chosen = i;
                break;
            }
            acc_bytes += cb;
            acc_lines += cur->u.inner.child_lines[i];
        }
        cur = cur->u.inner.children[chosen];
    }

    out_loc->leaf = cur;
    if (cur->count == 0) {
        out_loc->piece_idx = 0;
        out_loc->piece_off = 0;
        out_loc->bytes_before_piece = 0;
        out_loc->lines_before_piece = 0;
        return;
    }

    for (i = 0; i < cur->count; i++) {
        const ec_piece *p = &cur->u.leaf.pieces[i];
        if (byte_offset < acc_bytes + p->len || i + 1 == cur->count) {
            out_loc->piece_idx = i;
            out_loc->piece_off = byte_offset - acc_bytes;
            out_loc->bytes_before_piece = acc_bytes;
            out_loc->lines_before_piece = acc_lines;
            return;
        }
        acc_bytes += p->len;
        acc_lines += p->lf_count;
    }
}

static size_t ec_pt_find_nth_lf(const char *data, size_t len, size_t nth) {
    size_t i = 0;
    size_t seen = 0;

    /* Fast SWAR scan 8 bytes at a time to locate the word containing nth '\n'. */
    while (i + 8 <= len) {
        uint64_t w;
        uint64_t x;
        uint64_t m;
        size_t c;
        memcpy(&w, data + i, sizeof(w));
        x = w ^ 0x0A0A0A0A0A0A0A0AULL;
        m = (x - 0x0101010101010101ULL) & ~x & 0x8080808080808080ULL;
        if (m != 0) {
            c = (size_t)(((m >> 7) * 0x0101010101010101ULL) >> 56);
            if (seen + c >= nth) {
                size_t k;
                for (k = 0; k < 8; k++) {
                    if (data[i + k] == '\n') {
                        seen++;
                        if (seen == nth) {
                            return i + k;
                        }
                    }
                }
            }
            seen += c;
        }
        i += 8;
    }

    while (i < len) {
        if (data[i] == '\n') {
            seen++;
            if (seen == nth) {
                return i;
            }
        }
        i++;
    }
    return len;
}

static void ec_pt_locate_line_start(const ec_doc *doc, size_t line,
                                    ec_leaf_loc *out_loc) {
    ec_node *cur = doc->root;
    size_t acc_bytes = 0;
    size_t acc_lines = 0;
    uint16_t i;

    if (line == 0 || doc->total_bytes == 0) {
        out_loc->leaf = doc->first_leaf;
        out_loc->piece_idx = 0;
        out_loc->piece_off = 0;
        out_loc->bytes_before_piece = 0;
        out_loc->lines_before_piece = 0;
        return;
    }

    /* Find the piece containing the `line`-th '\n' (1-based). */
    while (!cur->is_leaf) {
        uint16_t chosen = (uint16_t)(cur->count - 1);
        for (i = 0; i < cur->count; i++) {
            if (acc_lines + cur->u.inner.child_lines[i] >= line) {
                chosen = i;
                break;
            }
            acc_bytes += cur->u.inner.child_bytes[i];
            acc_lines += cur->u.inner.child_lines[i];
        }
        cur = cur->u.inner.children[chosen];
    }

    for (i = 0; i < cur->count; i++) {
        const ec_piece *p = &cur->u.leaf.pieces[i];
        if (acc_lines + p->lf_count >= line) {
            size_t need = line - acc_lines;
            const char *base = ec_pt_piece_data(doc, p);
            size_t nl_off = ec_pt_find_nth_lf(base, p->len, need);
            out_loc->leaf = cur;
            out_loc->piece_idx = i;
            out_loc->piece_off = nl_off < p->len ? nl_off + 1 : p->len;
            out_loc->bytes_before_piece = acc_bytes;
            out_loc->lines_before_piece = acc_lines;
            return;
        }
        acc_bytes += p->len;
        acc_lines += p->lf_count;
    }

    out_loc->leaf = doc->last_leaf;
    out_loc->piece_idx = doc->last_leaf->count > 0 ? doc->last_leaf->count - 1 : 0;
    out_loc->piece_off =
        doc->last_leaf->count > 0
            ? doc->last_leaf->u.leaf.pieces[out_loc->piece_idx].len
            : 0;
    out_loc->bytes_before_piece = doc->total_bytes - out_loc->piece_off;
    out_loc->lines_before_piece = doc->total_lfs;
}

size_t ec_pt_line_start_byte(const ec_doc *doc, size_t line) {
    ec_leaf_loc loc;
    if (line == 0 || doc->total_bytes == 0) {
        return 0;
    }
    ec_pt_locate_line_start(doc, line, &loc);
    return loc.bytes_before_piece + loc.piece_off;
}

void ec_pt_line_range(const ec_doc *doc, size_t line, bool include_newline,
                      ec_range *out_range) {
    ec_leaf_loc loc;
    const ec_node *leaf;
    size_t idx;
    size_t off;
    size_t start;
    size_t cur_byte;

    ec_pt_locate_line_start(doc, line, &loc);
    start = loc.bytes_before_piece + loc.piece_off;
    out_range->start = start;

    if (line == doc->total_lfs) {
        out_range->end = doc->total_bytes;
        return;
    }

    /* Scan forward from start across pieces to find the single next '\n'. */
    leaf = loc.leaf;
    idx = loc.piece_idx;
    off = loc.piece_off;
    cur_byte = start;

    while (leaf != NULL) {
        while (idx < leaf->count) {
            const ec_piece *p = &leaf->u.leaf.pieces[idx];
            if (off < p->len) {
                if (p->lf_count > 0) {
                    const char *base = ec_pt_piece_data(doc, p) + off;
                    size_t rem = p->len - off;
                    const char *nl = (const char *)memchr(base, '\n', rem);
                    if (nl != NULL) {
                        size_t nl_byte = cur_byte + (size_t)(nl - base);
                        out_range->end = include_newline ? nl_byte + 1 : nl_byte;
                        return;
                    }
                }
                cur_byte += p->len - off;
            }
            idx++;
            off = 0;
        }
        leaf = leaf->u.leaf.next;
        idx = 0;
        off = 0;
    }

    out_range->end = doc->total_bytes;
}

/* --------------------------------------------------------------------------
 * B+ Tree split & child insertion helpers
 * -------------------------------------------------------------------------- */

static ec_status ec_insert_child_after(ec_doc *doc, ec_node *left,
                                       ec_node *right);

static ec_status ec_split_inner(ec_doc *doc, ec_node *node,
                                ec_node **out_right) {
    ec_node *right = ec_node_new(&doc->alloc, false);
    uint16_t mid = (uint16_t)(node->count / 2);
    uint16_t move_count = (uint16_t)(node->count - mid);
    uint16_t i;

    if (right == NULL) {
        return EC_ERR_NOMEM;
    }

    right->count = move_count;
    for (i = 0; i < move_count; i++) {
        right->u.inner.children[i] = node->u.inner.children[mid + i];
        right->u.inner.child_bytes[i] = node->u.inner.child_bytes[mid + i];
        right->u.inner.child_lines[i] = node->u.inner.child_lines[mid + i];
        right->u.inner.children[i]->parent = right;
    }
    node->count = mid;
    *out_right = right;
    return EC_OK;
}

static ec_status ec_insert_child_after(ec_doc *doc, ec_node *left,
                                       ec_node *right) {
    ec_node *parent = left->parent;
    size_t lb = 0, ll = 0, rb = 0, rl = 0;
    uint16_t idx;

    ec_node_totals(left, &lb, &ll);
    ec_node_totals(right, &rb, &rl);

    if (parent == NULL) {
        ec_node *new_root = ec_node_new(&doc->alloc, false);
        if (new_root == NULL) {
            return EC_ERR_NOMEM;
        }
        new_root->count = 2;
        new_root->u.inner.children[0] = left;
        new_root->u.inner.child_bytes[0] = lb;
        new_root->u.inner.child_lines[0] = ll;
        new_root->u.inner.children[1] = right;
        new_root->u.inner.child_bytes[1] = rb;
        new_root->u.inner.child_lines[1] = rl;
        left->parent = new_root;
        right->parent = new_root;
        doc->root = new_root;
        return EC_OK;
    }

    idx = ec_find_child_idx(parent, left);
    parent->u.inner.child_bytes[idx] = lb;
    parent->u.inner.child_lines[idx] = ll;

    if (parent->count < EC_NODE_MAX) {
        uint16_t ins = (uint16_t)(idx + 1);
        if (ins < parent->count) {
            size_t shift = (size_t)(parent->count - ins);
            memmove(&parent->u.inner.children[ins + 1],
                    &parent->u.inner.children[ins], shift * sizeof(ec_node *));
            memmove(&parent->u.inner.child_bytes[ins + 1],
                    &parent->u.inner.child_bytes[ins], shift * sizeof(size_t));
            memmove(&parent->u.inner.child_lines[ins + 1],
                    &parent->u.inner.child_lines[ins], shift * sizeof(size_t));
        }
        parent->u.inner.children[ins] = right;
        parent->u.inner.child_bytes[ins] = rb;
        parent->u.inner.child_lines[ins] = rl;
        right->parent = parent;
        parent->count++;
        ec_recompute_upward(parent);
        return EC_OK;
    }

    /* Parent is full: split parent first, then insert right into proper half. */
    {
        ec_node *parent_right = NULL;
        ec_status st = ec_split_inner(doc, parent, &parent_right);
        ec_node *target;
        uint16_t tins;

        if (st != EC_OK) {
            return st;
        }

        if (idx < parent->count) {
            target = parent;
            tins = (uint16_t)(idx + 1);
        } else {
            target = parent_right;
            tins = (uint16_t)(idx - parent->count + 1);
        }

        if (tins < target->count) {
            size_t shift = (size_t)(target->count - tins);
            memmove(&target->u.inner.children[tins + 1],
                    &target->u.inner.children[tins], shift * sizeof(ec_node *));
            memmove(&target->u.inner.child_bytes[tins + 1],
                    &target->u.inner.child_bytes[tins], shift * sizeof(size_t));
            memmove(&target->u.inner.child_lines[tins + 1],
                    &target->u.inner.child_lines[tins], shift * sizeof(size_t));
        }
        target->u.inner.children[tins] = right;
        target->u.inner.child_bytes[tins] = rb;
        target->u.inner.child_lines[tins] = rl;
        right->parent = target;
        target->count++;

        return ec_insert_child_after(doc, parent, parent_right);
    }
}

/* Inserts a single piece into leaf at slot `idx`, splitting leaf if full.
 * Updates *io_leaf and *io_idx to point right after the inserted piece. */
static ec_status ec_leaf_insert_piece(ec_doc *doc, ec_node **io_leaf,
                                      size_t *io_idx, ec_piece p) {
    ec_node *leaf = *io_leaf;
    size_t idx = *io_idx;

    if (leaf->count < EC_LEAF_MAX) {
        if (idx < leaf->count) {
            memmove(&leaf->u.leaf.pieces[idx + 1], &leaf->u.leaf.pieces[idx],
                    ((size_t)leaf->count - idx) * sizeof(ec_piece));
        }
        leaf->u.leaf.pieces[idx] = p;
        leaf->count++;
        ec_recompute_upward(leaf);
        *io_idx = idx + 1;
        return EC_OK;
    }

    /* Leaf is full: split into two leaves. */
    {
        ec_node *right = ec_node_new(&doc->alloc, true);
        uint16_t mid = (uint16_t)(leaf->count / 2);
        uint16_t move_count = (uint16_t)(leaf->count - mid);
        ec_status st;

        if (right == NULL) {
            return EC_ERR_NOMEM;
        }

        memcpy(right->u.leaf.pieces, &leaf->u.leaf.pieces[mid],
               move_count * sizeof(ec_piece));
        right->count = move_count;
        leaf->count = mid;

        /* Update doubly-linked leaf chain. */
        right->u.leaf.prev = leaf;
        right->u.leaf.next = leaf->u.leaf.next;
        if (leaf->u.leaf.next != NULL) {
            leaf->u.leaf.next->u.leaf.prev = right;
        } else {
            doc->last_leaf = right;
        }
        leaf->u.leaf.next = right;

        if (idx <= leaf->count) {
            if (idx < leaf->count) {
                memmove(&leaf->u.leaf.pieces[idx + 1],
                        &leaf->u.leaf.pieces[idx],
                        ((size_t)leaf->count - idx) * sizeof(ec_piece));
            }
            leaf->u.leaf.pieces[idx] = p;
            leaf->count++;
            *io_leaf = leaf;
            *io_idx = idx + 1;
        } else {
            size_t ridx = idx - leaf->count;
            if (ridx < right->count) {
                memmove(&right->u.leaf.pieces[ridx + 1],
                        &right->u.leaf.pieces[ridx],
                        ((size_t)right->count - ridx) * sizeof(ec_piece));
            }
            right->u.leaf.pieces[ridx] = p;
            right->count++;
            *io_leaf = right;
            *io_idx = ridx + 1;
        }

        st = ec_insert_child_after(doc, leaf, right);
        if (st != EC_OK) {
            return st;
        }
        return EC_OK;
    }
}

/* Splits a piece at `inner_off` (0 < inner_off < p.len) in leaf[idx],
 * leaving left half at idx and inserting right half at idx + 1. */
static ec_status ec_split_piece_at(ec_doc *doc, ec_node **io_leaf,
                                   size_t *io_idx, size_t inner_off) {
    ec_node *leaf = *io_leaf;
    size_t idx = *io_idx;
    ec_piece orig = leaf->u.leaf.pieces[idx];
    ec_piece left_p = orig;
    ec_piece right_p = orig;
    const char *base = ec_pt_piece_data(doc, &orig);

    left_p.len = inner_off;
    right_p.offset = orig.offset + inner_off;
    right_p.len = orig.len - inner_off;

    /* Count newlines only in the shorter half. */
    if (left_p.len <= right_p.len) {
        left_p.lf_count = (uint32_t)ec_count_lfs(base, left_p.len);
        right_p.lf_count = orig.lf_count - left_p.lf_count;
    } else {
        right_p.lf_count = (uint32_t)ec_count_lfs(base + inner_off, right_p.len);
        left_p.lf_count = orig.lf_count - right_p.lf_count;
    }

    leaf->u.leaf.pieces[idx] = left_p;
    {
        ec_node *ins_leaf = leaf;
        size_t ins_idx = idx + 1;
        ec_status st = ec_leaf_insert_piece(doc, &ins_leaf, &ins_idx, right_p);
        if (st != EC_OK) {
            return st;
        }
        /* Position cursor right BEFORE right_p. */
        *io_leaf = ins_leaf;
        *io_idx = ins_idx - 1;
        return EC_OK;
    }
}

/* --------------------------------------------------------------------------
 * Public internal insert & delete operations
 * -------------------------------------------------------------------------- */

ec_status ec_pt_insert_pieces(ec_doc *doc, size_t byte_offset,
                              const ec_piece *pieces, size_t count) {
    ec_leaf_loc loc;
    ec_node *leaf;
    size_t idx;
    size_t i;
    size_t added_bytes = 0;
    size_t added_lfs = 0;

    if (byte_offset > doc->total_bytes) {
        return EC_ERR_OUT_OF_RANGE;
    }
    if (count == 0) {
        return EC_OK;
    }

    ec_pt_find_byte(doc, byte_offset, &loc);
    leaf = loc.leaf;
    idx = loc.piece_idx;

    if (leaf->count > 0) {
        ec_piece *cur_p = &leaf->u.leaf.pieces[idx];
        if (loc.piece_off == cur_p->len) {
            idx++;
        } else if (loc.piece_off > 0) {
            ec_status st = ec_split_piece_at(doc, &leaf, &idx, loc.piece_off);
            if (st != EC_OK) {
                return st;
            }
        }
    }

    for (i = 0; i < count; i++) {
        ec_status st;
        if (pieces[i].len == 0) {
            continue;
        }
        st = ec_leaf_insert_piece(doc, &leaf, &idx, pieces[i]);
        if (st != EC_OK) {
            return st;
        }
        added_bytes += pieces[i].len;
        added_lfs += pieces[i].lf_count;
    }

    doc->total_bytes += added_bytes;
    doc->total_lfs += added_lfs;
    return EC_OK;
}

ec_status ec_pt_insert_bytes(ec_doc *doc, size_t byte_offset, const char *data,
                             size_t len, ec_piece_vec *out_inserted) {
    ec_piece_vec pieces;
    ec_status st;

    if (byte_offset > doc->total_bytes) {
        return EC_ERR_OUT_OF_RANGE;
    }
    if (len == 0) {
        return EC_OK;
    }

    /* Fast path: sequential typing coalescing at the tail of the latest add page. */
    if (doc->total_bytes > 0 && len <= EC_MAX_PIECE_BYTES &&
        doc->add_page_count > 0 && byte_offset > 0) {
        ec_leaf_loc loc;
        ec_pt_find_byte(doc, byte_offset - 1, &loc);
        if (loc.leaf->count > 0) {
            ec_piece *p = &loc.leaf->u.leaf.pieces[loc.piece_idx];
            if (loc.piece_off + 1 == p->len && p->buf_id >= 1 &&
                p->len + len <= EC_MAX_PIECE_BYTES) {
                ec_add_page *page = &doc->add_pages[p->buf_id - 1];
                if (p->offset + p->len == page->used &&
                    page->cap - page->used >= len) {
                    size_t lfs = ec_count_lfs(data, len);
                    size_t write_off = page->used;
                    if (out_inserted != NULL) {
                        ec_piece desc;
                        desc.buf_id = p->buf_id;
                        desc.offset = write_off;
                        desc.len = len;
                        desc.lf_count = (uint32_t)lfs;
                        st = ec_piece_vec_push(&doc->alloc, out_inserted, desc);
                        if (st != EC_OK) {
                            return st;
                        }
                    }
                    memcpy(page->data + write_off, data, len);
                    page->used += len;
                    p->len += len;
                    p->lf_count += (uint32_t)lfs;
                    ec_recompute_upward(loc.leaf);
                    doc->total_bytes += len;
                    doc->total_lfs += lfs;
                    return EC_OK;
                }
            }
        }
    }

    ec_piece_vec_init(&pieces);
    st = ec_pt_append_bytes(doc, data, len, &pieces);
    if (st != EC_OK) {
        ec_piece_vec_free(&doc->alloc, &pieces);
        return st;
    }

    st = ec_pt_insert_pieces(doc, byte_offset, pieces.items, pieces.len);
    if (st == EC_OK && out_inserted != NULL) {
        size_t i;
        for (i = 0; i < pieces.len; i++) {
            st = ec_piece_vec_push(&doc->alloc, out_inserted, pieces.items[i]);
            if (st != EC_OK) {
                break;
            }
        }
    }
    ec_piece_vec_free(&doc->alloc, &pieces);
    return st;
}

/* Removes an empty non-root node from its parent and collapses single-child roots. */
static void ec_remove_empty_node(ec_doc *doc, ec_node *node) {
    ec_node *parent = node->parent;

    if (node->is_leaf) {
        if (node->u.leaf.prev != NULL) {
            node->u.leaf.prev->u.leaf.next = node->u.leaf.next;
        } else {
            doc->first_leaf = node->u.leaf.next;
        }
        if (node->u.leaf.next != NULL) {
            node->u.leaf.next->u.leaf.prev = node->u.leaf.prev;
        } else {
            doc->last_leaf = node->u.leaf.prev;
        }
    }

    ec_free_mem(&doc->alloc, node, sizeof(ec_node));

    if (parent == NULL) {
        return;
    }

    {
        uint16_t idx = ec_find_child_idx(parent, node);
        if (idx + 1 < parent->count) {
            size_t shift = (size_t)(parent->count - idx - 1);
            memmove(&parent->u.inner.children[idx],
                    &parent->u.inner.children[idx + 1],
                    shift * sizeof(ec_node *));
            memmove(&parent->u.inner.child_bytes[idx],
                    &parent->u.inner.child_bytes[idx + 1],
                    shift * sizeof(size_t));
            memmove(&parent->u.inner.child_lines[idx],
                    &parent->u.inner.child_lines[idx + 1],
                    shift * sizeof(size_t));
        }
        parent->count--;
    }

    if (parent->count == 0) {
        if (parent == doc->root) {
            /* Document became completely empty; convert root into empty leaf. */
            memset(parent, 0, sizeof(ec_node));
            parent->is_leaf = true;
            doc->first_leaf = parent;
            doc->last_leaf = parent;
        } else {
            ec_remove_empty_node(doc, parent);
        }
        return;
    }

    /* Collapse single-child root to keep tree height minimal. */
    if (parent == doc->root && parent->count == 1) {
        ec_node *only = parent->u.inner.children[0];
        only->parent = NULL;
        doc->root = only;
        ec_free_mem(&doc->alloc, parent, sizeof(ec_node));
        return;
    }

    ec_recompute_upward(parent);
}

/* Merges leaf with its next sibling if both are small enough to fit in one leaf. */
static void ec_try_merge_with_next(ec_doc *doc, ec_node *leaf) {
    ec_node *next;

    if (leaf == NULL || !leaf->is_leaf) {
        return;
    }
    next = leaf->u.leaf.next;
    if (next == NULL || leaf->count + next->count > EC_LEAF_MAX) {
        return;
    }
    /* Merge only when combined occupancy stays reasonably compact. */
    if (leaf->count > EC_LEAF_MAX / 2 && next->count > EC_LEAF_MAX / 2) {
        return;
    }

    memcpy(&leaf->u.leaf.pieces[leaf->count], next->u.leaf.pieces,
           next->count * sizeof(ec_piece));
    leaf->count = (uint16_t)(leaf->count + next->count);
    next->count = 0;
    ec_recompute_upward(leaf);
    ec_remove_empty_node(doc, next);
}

ec_status ec_pt_delete_range(ec_doc *doc, size_t byte_offset, size_t len,
                             ec_piece_vec *out_removed) {
    ec_leaf_loc loc;
    ec_node *leaf;
    size_t idx;
    size_t inner_off;
    size_t rem = len;
    size_t removed_lfs = 0;

    if (byte_offset > doc->total_bytes || len > doc->total_bytes - byte_offset) {
        return EC_ERR_OUT_OF_RANGE;
    }
    if (len == 0) {
        return EC_OK;
    }

    ec_pt_find_byte(doc, byte_offset, &loc);
    leaf = loc.leaf;
    idx = loc.piece_idx;
    inner_off = loc.piece_off;

    /* Case A: deletion strictly inside the middle of a single piece. */
    if (leaf->count > 0 && inner_off > 0 &&
        inner_off + rem < leaf->u.leaf.pieces[idx].len) {
        ec_piece orig = leaf->u.leaf.pieces[idx];
        const char *base = ec_pt_piece_data(doc, &orig);
        ec_piece left_p = orig;
        ec_piece mid_p = orig;
        ec_piece right_p = orig;
        ec_node *ins_leaf = leaf;
        size_t ins_idx = idx + 1;
        ec_status st;

        left_p.len = inner_off;
        left_p.lf_count = (uint32_t)ec_count_lfs(base, left_p.len);

        mid_p.offset = orig.offset + inner_off;
        mid_p.len = rem;
        mid_p.lf_count = (uint32_t)ec_count_lfs(base + inner_off, rem);

        right_p.offset = orig.offset + inner_off + rem;
        right_p.len = orig.len - inner_off - rem;
        right_p.lf_count = orig.lf_count - left_p.lf_count - mid_p.lf_count;

        if (out_removed != NULL) {
            st = ec_piece_vec_push(&doc->alloc, out_removed, mid_p);
            if (st != EC_OK) {
                return st;
            }
        }

        leaf->u.leaf.pieces[idx] = left_p;
        st = ec_leaf_insert_piece(doc, &ins_leaf, &ins_idx, right_p);
        if (st != EC_OK) {
            return st;
        }
        doc->total_bytes -= rem;
        doc->total_lfs -= mid_p.lf_count;
        return EC_OK;
    }

    /* Case B: general deletion across one or more pieces and leaves. */
    while (rem > 0 && leaf != NULL) {
        ec_node *next_leaf = leaf->u.leaf.next;
        uint16_t write_idx = 0;
        uint16_t read_idx;

        /* Keep pieces before idx untouched. */
        write_idx = (uint16_t)idx;

        for (read_idx = (uint16_t)idx; read_idx < leaf->count; read_idx++) {
            ec_piece p = leaf->u.leaf.pieces[read_idx];

            if (rem == 0) {
                leaf->u.leaf.pieces[write_idx++] = p;
                continue;
            }

            if (inner_off > 0) {
                /* Delete from inner_off to end of this piece. */
                size_t take = ec_min_size(rem, p.len - inner_off);
                const char *base = ec_pt_piece_data(doc, &p);
                ec_piece del_p = p;
                ec_piece keep_p = p;

                del_p.offset = p.offset + inner_off;
                del_p.len = take;
                del_p.lf_count = (uint32_t)ec_count_lfs(base + inner_off, take);

                keep_p.len = inner_off;
                keep_p.lf_count = p.lf_count - del_p.lf_count;

                if (out_removed != NULL) {
                    ec_status st =
                        ec_piece_vec_push(&doc->alloc, out_removed, del_p);
                    if (st != EC_OK) {
                        return st;
                    }
                }
                leaf->u.leaf.pieces[write_idx++] = keep_p;
                removed_lfs += del_p.lf_count;
                rem -= take;
                inner_off = 0;
            } else if (p.len <= rem) {
                /* Delete entire piece. */
                if (out_removed != NULL) {
                    ec_status st =
                        ec_piece_vec_push(&doc->alloc, out_removed, p);
                    if (st != EC_OK) {
                        return st;
                    }
                }
                removed_lfs += p.lf_count;
                rem -= p.len;
            } else {
                /* Delete prefix [0..rem) of this piece; keep suffix. */
                const char *base = ec_pt_piece_data(doc, &p);
                ec_piece del_p = p;
                ec_piece keep_p = p;

                del_p.len = rem;
                del_p.lf_count = (uint32_t)ec_count_lfs(base, rem);

                keep_p.offset = p.offset + rem;
                keep_p.len = p.len - rem;
                keep_p.lf_count = p.lf_count - del_p.lf_count;

                if (out_removed != NULL) {
                    ec_status st =
                        ec_piece_vec_push(&doc->alloc, out_removed, del_p);
                    if (st != EC_OK) {
                        return st;
                    }
                }
                leaf->u.leaf.pieces[write_idx++] = keep_p;
                removed_lfs += del_p.lf_count;
                rem = 0;
            }
        }

        leaf->count = write_idx;
        if (leaf->count == 0) {
            if (leaf != doc->root) {
                ec_node *prev_leaf = leaf->u.leaf.prev;
                ec_remove_empty_node(doc, leaf);
                if (rem == 0) {
                    ec_try_merge_with_next(doc, prev_leaf);
                }
            }
        } else {
            ec_recompute_upward(leaf);
            if (rem == 0) {
                ec_node *prev_leaf = leaf->u.leaf.prev;
                ec_try_merge_with_next(doc, leaf);
                if (prev_leaf != NULL) {
                    ec_try_merge_with_next(doc, prev_leaf);
                }
            }
        }

        leaf = next_leaf;
        idx = 0;
        inner_off = 0;
    }

    doc->total_bytes -= len;
    doc->total_lfs -= removed_lfs;
    return EC_OK;
}

/* --------------------------------------------------------------------------
 * Tree invariant validator (for tests & fuzzing)
 * -------------------------------------------------------------------------- */

static bool ec_validate_node(const ec_doc *doc, const ec_node *node,
                             const ec_node *expected_parent, size_t *out_bytes,
                             size_t *out_lines, const ec_node **io_prev_leaf) {
    uint16_t i;
    size_t b = 0;
    size_t l = 0;

    if (node == NULL || node->parent != expected_parent) {
        return false;
    }

    if (node->is_leaf) {
        if (node->count > EC_LEAF_MAX) {
            return false;
        }
        if (node != doc->root && node->count == 0) {
            return false;
        }
        if (node->u.leaf.prev != *io_prev_leaf) {
            return false;
        }
        if (*io_prev_leaf != NULL && (*io_prev_leaf)->u.leaf.next != node) {
            return false;
        }
        *io_prev_leaf = node;

        for (i = 0; i < node->count; i++) {
            const ec_piece *p = &node->u.leaf.pieces[i];
            if (p->len == 0 || p->len > EC_MAX_PIECE_BYTES) {
                return false;
            }
            if (ec_count_lfs(ec_pt_piece_data(doc, p), p->len) != p->lf_count) {
                return false;
            }
            b += p->len;
            l += p->lf_count;
        }
        *out_bytes = b;
        *out_lines = l;
        return true;
    }

    if (node->count == 0 || node->count > EC_NODE_MAX) {
        return false;
    }
    if (node == doc->root && node->count < 2) {
        return false;
    }

    for (i = 0; i < node->count; i++) {
        size_t cb = 0;
        size_t cl = 0;
        if (!ec_validate_node(doc, node->u.inner.children[i], node, &cb, &cl,
                              io_prev_leaf)) {
            return false;
        }
        if (cb != node->u.inner.child_bytes[i] ||
            cl != node->u.inner.child_lines[i]) {
            return false;
        }
        b += cb;
        l += cl;
    }
    *out_bytes = b;
    *out_lines = l;
    return true;
}

bool ec_pt_validate(const ec_doc *doc) {
    size_t b = 0;
    size_t l = 0;
    const ec_node *prev_leaf = NULL;

    if (doc == NULL || doc->root == NULL) {
        return false;
    }
    if (!ec_validate_node(doc, doc->root, NULL, &b, &l, &prev_leaf)) {
        return false;
    }
    if (b != doc->total_bytes || l != doc->total_lfs) {
        return false;
    }
    if (doc->last_leaf != prev_leaf) {
        return false;
    }
    if (doc->first_leaf == NULL || doc->first_leaf->u.leaf.prev != NULL) {
        return false;
    }
    if (doc->last_leaf == NULL || doc->last_leaf->u.leaf.next != NULL) {
        return false;
    }
    return true;
}
