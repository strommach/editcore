#include "ec_internal.h"

#define EC_DEFAULT_HISTORY_LIMIT 1024u

/* --------------------------------------------------------------------------
 * Internal tx entry & stack management
 * -------------------------------------------------------------------------- */

static void ec_op_free(const ec_allocator *alloc, ec_edit_op *op) {
    ec_piece_vec_free(alloc, &op->removed);
    ec_piece_vec_free(alloc, &op->inserted);
    op->removed_bytes = 0;
    op->inserted_bytes = 0;
}

static void ec_tx_entry_init(ec_tx_entry *entry) {
    entry->ops = NULL;
    entry->len = 0;
    entry->cap = 0;
}

static void ec_tx_entry_free(const ec_allocator *alloc, ec_tx_entry *entry) {
    size_t i;
    for (i = 0; i < entry->len; i++) {
        ec_op_free(alloc, &entry->ops[i]);
    }
    ec_free_mem(alloc, entry->ops, entry->cap * sizeof(ec_edit_op));
    entry->ops = NULL;
    entry->len = 0;
    entry->cap = 0;
}

static ec_status ec_tx_entry_push(const ec_allocator *alloc, ec_tx_entry *entry,
                                  ec_edit_op op) {
    if (entry->len == entry->cap) {
        size_t new_cap = entry->cap == 0 ? 4 : entry->cap * 2;
        ec_edit_op *no = (ec_edit_op *)ec_realloc_mem(
            alloc, entry->ops, entry->cap * sizeof(ec_edit_op),
            new_cap * sizeof(ec_edit_op));
        if (no == NULL) {
            return EC_ERR_NOMEM;
        }
        entry->ops = no;
        entry->cap = new_cap;
    }
    entry->ops[entry->len++] = op;
    return EC_OK;
}

static void ec_tx_stack_clear(const ec_allocator *alloc, ec_tx_stack *stack) {
    size_t i;
    for (i = 0; i < stack->len; i++) {
        ec_tx_entry_free(alloc, &stack->entries[i]);
    }
    stack->len = 0;
}

static void ec_tx_stack_destroy(const ec_allocator *alloc, ec_tx_stack *stack) {
    ec_tx_stack_clear(alloc, stack);
    ec_free_mem(alloc, stack->entries, stack->cap * sizeof(ec_tx_entry));
    stack->entries = NULL;
    stack->cap = 0;
}

static ec_status ec_tx_stack_push(const ec_allocator *alloc, ec_tx_stack *stack,
                                  ec_tx_entry entry, size_t limit) {
    if (limit > 0 && stack->len >= limit) {
        size_t drop = stack->len - limit + 1;
        size_t i;
        for (i = 0; i < drop; i++) {
            ec_tx_entry_free(alloc, &stack->entries[i]);
        }
        if (drop < stack->len) {
            memmove(&stack->entries[0], &stack->entries[drop],
                    (stack->len - drop) * sizeof(ec_tx_entry));
        }
        stack->len -= drop;
    }

    if (stack->len == stack->cap) {
        size_t new_cap = stack->cap == 0 ? 16 : stack->cap * 2;
        ec_tx_entry *ne = (ec_tx_entry *)ec_realloc_mem(
            alloc, stack->entries, stack->cap * sizeof(ec_tx_entry),
            new_cap * sizeof(ec_tx_entry));
        if (ne == NULL) {
            return EC_ERR_NOMEM;
        }
        stack->entries = ne;
        stack->cap = new_cap;
    }
    stack->entries[stack->len++] = entry;
    return EC_OK;
}

void ec_history_init(ec_doc *doc) {
    doc->history_limit = EC_DEFAULT_HISTORY_LIMIT;
    doc->next_listener_id = 1;
    ec_tx_entry_init(&doc->active_tx);
}

void ec_history_destroy(ec_doc *doc) {
    ec_tx_entry_free(&doc->alloc, &doc->active_tx);
    ec_tx_stack_destroy(&doc->alloc, &doc->undo_stack);
    ec_tx_stack_destroy(&doc->alloc, &doc->redo_stack);
    ec_free_mem(&doc->alloc, doc->listeners,
                doc->listener_cap * sizeof(ec_change_listener));
    doc->listeners = NULL;
    doc->listener_count = 0;
    doc->listener_cap = 0;
}

/* --------------------------------------------------------------------------
 * Change listeners & delta notification
 * -------------------------------------------------------------------------- */

ec_status ec_doc_add_change_listener(ec_doc *doc, ec_change_fn fn, void *ctx,
                                     uint32_t *out_id) {
    uint32_t id;

    if (doc == NULL || fn == NULL) {
        return EC_ERR_INVALID_ARG;
    }

    if (doc->listener_count == doc->listener_cap) {
        size_t new_cap = doc->listener_cap == 0 ? 4 : doc->listener_cap * 2;
        ec_change_listener *nl = (ec_change_listener *)ec_realloc_mem(
            &doc->alloc, doc->listeners,
            doc->listener_cap * sizeof(ec_change_listener),
            new_cap * sizeof(ec_change_listener));
        if (nl == NULL) {
            return EC_ERR_NOMEM;
        }
        doc->listeners = nl;
        doc->listener_cap = new_cap;
    }

    id = doc->next_listener_id++;
    doc->listeners[doc->listener_count].id = id;
    doc->listeners[doc->listener_count].fn = fn;
    doc->listeners[doc->listener_count].ctx = ctx;
    doc->listener_count++;

    if (out_id != NULL) {
        *out_id = id;
    }
    return EC_OK;
}

ec_status ec_doc_remove_change_listener(ec_doc *doc, uint32_t listener_id) {
    size_t i;
    if (doc == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    for (i = 0; i < doc->listener_count; i++) {
        if (doc->listeners[i].id == listener_id) {
            if (i + 1 < doc->listener_count) {
                memmove(&doc->listeners[i], &doc->listeners[i + 1],
                        (doc->listener_count - i - 1) *
                            sizeof(ec_change_listener));
            }
            doc->listener_count--;
            return EC_OK;
        }
    }
    return EC_ERR_NOT_FOUND;
}

void ec_doc_notify_delta(const ec_doc *doc, const ec_edit_delta *delta) {
    size_t i;
    for (i = 0; i < doc->listener_count; i++) {
        doc->listeners[i].fn(doc->listeners[i].ctx, doc, delta);
    }
}

/* --------------------------------------------------------------------------
 * Edit application with history recording & delta dispatch
 * -------------------------------------------------------------------------- */

ec_status ec_doc_apply_edit(ec_doc *doc, size_t byte_offset, size_t del_len,
                            const char *data, size_t ins_len) {
    ec_edit_op op;
    ec_edit_delta delta;
    bool need_delta = doc->listener_count > 0;
    ec_status st;

    if (byte_offset > doc->total_bytes ||
        del_len > doc->total_bytes - byte_offset) {
        return EC_ERR_OUT_OF_RANGE;
    }

    memset(&delta, 0, sizeof(delta));
    if (need_delta) {
        delta.start_byte = byte_offset;
        delta.old_end_byte = byte_offset + del_len;
        delta.new_end_byte = byte_offset + ins_len;
        ec_doc_byte_to_pos(doc, byte_offset, &delta.start_pos);
        if (del_len == 0) {
            delta.old_end_pos = delta.start_pos;
        } else {
            ec_doc_byte_to_pos(doc, byte_offset + del_len, &delta.old_end_pos);
        }
    }

    op.byte_offset = byte_offset;
    ec_piece_vec_init(&op.removed);
    ec_piece_vec_init(&op.inserted);
    op.removed_bytes = del_len;
    op.inserted_bytes = ins_len;

    if (del_len > 0) {
        st = ec_pt_delete_range(doc, byte_offset, del_len, &op.removed);
        if (st != EC_OK) {
            ec_op_free(&doc->alloc, &op);
            return st;
        }
    }

    if (ins_len > 0) {
        st = ec_pt_insert_bytes(doc, byte_offset, data, ins_len, &op.inserted);
        if (st != EC_OK) {
            /* Roll back deletion if insert failed. */
            if (op.removed.len > 0) {
                ec_pt_insert_pieces(doc, byte_offset, op.removed.items,
                                    op.removed.len);
            }
            ec_op_free(&doc->alloc, &op);
            return st;
        }
    }

    doc->revision++;

    if (doc->tx_active) {
        st = ec_tx_entry_push(&doc->alloc, &doc->active_tx, op);
        if (st != EC_OK) {
            ec_op_free(&doc->alloc, &op);
            return st;
        }
    } else {
        ec_tx_entry entry;
        ec_tx_entry_init(&entry);
        st = ec_tx_entry_push(&doc->alloc, &entry, op);
        if (st != EC_OK) {
            ec_op_free(&doc->alloc, &op);
            return st;
        }
        ec_tx_stack_clear(&doc->alloc, &doc->redo_stack);
        st = ec_tx_stack_push(&doc->alloc, &doc->undo_stack, entry,
                              doc->history_limit);
        if (st != EC_OK) {
            ec_tx_entry_free(&doc->alloc, &entry);
            return st;
        }
    }

    if (need_delta) {
        delta.revision = doc->revision;
        if (ins_len == 0) {
            delta.new_end_pos = delta.start_pos;
        } else {
            ec_doc_byte_to_pos(doc, byte_offset + ins_len, &delta.new_end_pos);
        }
        ec_doc_notify_delta(doc, &delta);
    }

    return EC_OK;
}

/* --------------------------------------------------------------------------
 * Transactions
 * -------------------------------------------------------------------------- */

ec_status ec_doc_tx_begin(ec_doc *doc) {
    if (doc == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    if (doc->tx_active) {
        return EC_ERR_TX_ACTIVE;
    }
    ec_tx_entry_init(&doc->active_tx);
    doc->tx_active = true;
    return EC_OK;
}

ec_status ec_doc_tx_commit(ec_doc *doc) {
    ec_status st;
    if (doc == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    if (!doc->tx_active) {
        return EC_ERR_NO_TX;
    }
    doc->tx_active = false;
    if (doc->active_tx.len == 0) {
        ec_tx_entry_free(&doc->alloc, &doc->active_tx);
        return EC_OK;
    }

    ec_tx_stack_clear(&doc->alloc, &doc->redo_stack);
    st = ec_tx_stack_push(&doc->alloc, &doc->undo_stack, doc->active_tx,
                          doc->history_limit);
    if (st != EC_OK) {
        ec_tx_entry_free(&doc->alloc, &doc->active_tx);
        return st;
    }
    ec_tx_entry_init(&doc->active_tx);
    return EC_OK;
}

static ec_status ec_apply_entry_reverse(ec_doc *doc, const ec_tx_entry *entry) {
    size_t i;
    bool need_delta = doc->listener_count > 0;

    for (i = entry->len; i > 0; i--) {
        const ec_edit_op *op = &entry->ops[i - 1];
        ec_edit_delta delta;
        ec_status st;

        memset(&delta, 0, sizeof(delta));
        if (need_delta) {
            delta.start_byte = op->byte_offset;
            delta.old_end_byte = op->byte_offset + op->inserted_bytes;
            delta.new_end_byte = op->byte_offset + op->removed_bytes;
            ec_doc_byte_to_pos(doc, delta.start_byte, &delta.start_pos);
            if (op->inserted_bytes == 0) {
                delta.old_end_pos = delta.start_pos;
            } else {
                ec_doc_byte_to_pos(doc, delta.old_end_byte, &delta.old_end_pos);
            }
        }

        if (op->inserted_bytes > 0) {
            st = ec_pt_delete_range(doc, op->byte_offset, op->inserted_bytes,
                                    NULL);
            if (st != EC_OK) {
                return st;
            }
        }
        if (op->removed.len > 0) {
            st = ec_pt_insert_pieces(doc, op->byte_offset, op->removed.items,
                                     op->removed.len);
            if (st != EC_OK) {
                return st;
            }
        }

        doc->revision++;
        if (need_delta) {
            delta.revision = doc->revision;
            if (op->removed_bytes == 0) {
                delta.new_end_pos = delta.start_pos;
            } else {
                ec_doc_byte_to_pos(doc, delta.new_end_byte, &delta.new_end_pos);
            }
            ec_doc_notify_delta(doc, &delta);
        }
    }

    return EC_OK;
}

static ec_status ec_apply_entry_forward(ec_doc *doc, const ec_tx_entry *entry) {
    size_t i;
    bool need_delta = doc->listener_count > 0;

    for (i = 0; i < entry->len; i++) {
        const ec_edit_op *op = &entry->ops[i];
        ec_edit_delta delta;
        ec_status st;

        memset(&delta, 0, sizeof(delta));
        if (need_delta) {
            delta.start_byte = op->byte_offset;
            delta.old_end_byte = op->byte_offset + op->removed_bytes;
            delta.new_end_byte = op->byte_offset + op->inserted_bytes;
            ec_doc_byte_to_pos(doc, delta.start_byte, &delta.start_pos);
            if (op->removed_bytes == 0) {
                delta.old_end_pos = delta.start_pos;
            } else {
                ec_doc_byte_to_pos(doc, delta.old_end_byte, &delta.old_end_pos);
            }
        }

        if (op->removed_bytes > 0) {
            st = ec_pt_delete_range(doc, op->byte_offset, op->removed_bytes,
                                    NULL);
            if (st != EC_OK) {
                return st;
            }
        }
        if (op->inserted.len > 0) {
            st = ec_pt_insert_pieces(doc, op->byte_offset, op->inserted.items,
                                     op->inserted.len);
            if (st != EC_OK) {
                return st;
            }
        }

        doc->revision++;
        if (need_delta) {
            delta.revision = doc->revision;
            if (op->inserted_bytes == 0) {
                delta.new_end_pos = delta.start_pos;
            } else {
                ec_doc_byte_to_pos(doc, delta.new_end_byte, &delta.new_end_pos);
            }
            ec_doc_notify_delta(doc, &delta);
        }
    }

    return EC_OK;
}

ec_status ec_doc_tx_abort(ec_doc *doc) {
    ec_status st;
    if (doc == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    if (!doc->tx_active) {
        return EC_ERR_NO_TX;
    }
    doc->tx_active = false;
    st = ec_apply_entry_reverse(doc, &doc->active_tx);
    ec_tx_entry_free(&doc->alloc, &doc->active_tx);
    return st;
}

bool ec_doc_tx_active(const ec_doc *doc) {
    return doc != NULL && doc->tx_active;
}

/* --------------------------------------------------------------------------
 * Undo / Redo
 * -------------------------------------------------------------------------- */

ec_status ec_doc_undo(ec_doc *doc) {
    ec_tx_entry entry;
    ec_status st;

    if (doc == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    if (doc->tx_active) {
        return EC_ERR_TX_ACTIVE;
    }
    if (doc->undo_stack.len == 0) {
        return EC_ERR_EMPTY;
    }

    entry = doc->undo_stack.entries[--doc->undo_stack.len];
    st = ec_apply_entry_reverse(doc, &entry);
    if (st != EC_OK) {
        ec_tx_entry_free(&doc->alloc, &entry);
        return st;
    }

    st = ec_tx_stack_push(&doc->alloc, &doc->redo_stack, entry, 0);
    if (st != EC_OK) {
        ec_tx_entry_free(&doc->alloc, &entry);
        return st;
    }
    return EC_OK;
}

ec_status ec_doc_redo(ec_doc *doc) {
    ec_tx_entry entry;
    ec_status st;

    if (doc == NULL) {
        return EC_ERR_INVALID_ARG;
    }
    if (doc->tx_active) {
        return EC_ERR_TX_ACTIVE;
    }
    if (doc->redo_stack.len == 0) {
        return EC_ERR_EMPTY;
    }

    entry = doc->redo_stack.entries[--doc->redo_stack.len];
    st = ec_apply_entry_forward(doc, &entry);
    if (st != EC_OK) {
        ec_tx_entry_free(&doc->alloc, &entry);
        return st;
    }

    st = ec_tx_stack_push(&doc->alloc, &doc->undo_stack, entry,
                          doc->history_limit);
    if (st != EC_OK) {
        ec_tx_entry_free(&doc->alloc, &entry);
        return st;
    }
    return EC_OK;
}

bool ec_doc_can_undo(const ec_doc *doc) {
    return doc != NULL && !doc->tx_active && doc->undo_stack.len > 0;
}

bool ec_doc_can_redo(const ec_doc *doc) {
    return doc != NULL && !doc->tx_active && doc->redo_stack.len > 0;
}

size_t ec_doc_undo_depth(const ec_doc *doc) {
    return doc != NULL ? doc->undo_stack.len : 0;
}

size_t ec_doc_redo_depth(const ec_doc *doc) {
    return doc != NULL ? doc->redo_stack.len : 0;
}

void ec_doc_history_clear(ec_doc *doc) {
    if (doc == NULL) {
        return;
    }
    ec_tx_stack_clear(&doc->alloc, &doc->undo_stack);
    ec_tx_stack_clear(&doc->alloc, &doc->redo_stack);
}

void ec_doc_history_set_limit(ec_doc *doc, size_t max_entries) {
    if (doc == NULL) {
        return;
    }
    doc->history_limit = max_entries;
    if (max_entries > 0 && doc->undo_stack.len > max_entries) {
        size_t drop = doc->undo_stack.len - max_entries;
        size_t i;
        for (i = 0; i < drop; i++) {
            ec_tx_entry_free(&doc->alloc, &doc->undo_stack.entries[i]);
        }
        memmove(&doc->undo_stack.entries[0], &doc->undo_stack.entries[drop],
                max_entries * sizeof(ec_tx_entry));
        doc->undo_stack.len = max_entries;
    }
}
