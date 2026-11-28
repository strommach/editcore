#include "ec_internal.h"

struct ec_view {
    ec_doc *doc;
    ec_allocator alloc;
    uint32_t listener_id;
    size_t top_line;
    size_t left_col;
    size_t width;
    size_t height;
    ec_damage damage;
};

static void ec_view_mark_full(ec_view *view) {
    view->damage.dirty = true;
    view->damage.full_redraw = true;
    view->damage.first_dirty_line = view->top_line;
    view->damage.last_dirty_line =
        view->height > 0 ? view->top_line + view->height - 1 : view->top_line;
    view->damage.revision = ec_doc_revision(view->doc);
}

static void ec_view_mark_lines(ec_view *view, size_t first_line,
                               size_t last_line) {
    size_t vis_start = view->top_line;
    size_t vis_end;

    if (view->height == 0) {
        return;
    }
    vis_end = view->top_line + view->height - 1;

    if (last_line < vis_start || first_line > vis_end) {
        return;
    }

    first_line = ec_max_size(first_line, vis_start);
    last_line = ec_min_size(last_line, vis_end);

    if (!view->damage.dirty) {
        view->damage.dirty = true;
        view->damage.full_redraw = false;
        view->damage.first_dirty_line = first_line;
        view->damage.last_dirty_line = last_line;
    } else if (!view->damage.full_redraw) {
        view->damage.first_dirty_line =
            ec_min_size(view->damage.first_dirty_line, first_line);
        view->damage.last_dirty_line =
            ec_max_size(view->damage.last_dirty_line, last_line);
    }
    view->damage.revision = ec_doc_revision(view->doc);
}

static void ec_view_on_delta(void *ctx, const ec_doc *doc,
                             const ec_edit_delta *delta) {
    ec_view *view = (ec_view *)ctx;
    size_t vis_end;
    (void)doc;

    if (view->height == 0) {
        return;
    }
    vis_end = view->top_line + view->height - 1;

    if (delta->old_end_pos.line != delta->new_end_pos.line) {
        /* Line count changed: lines at or below start_pos.line shifted. */
        if (delta->start_pos.line <= view->top_line) {
            ec_view_mark_full(view);
        } else if (delta->start_pos.line <= vis_end) {
            ec_view_mark_lines(view, delta->start_pos.line, vis_end);
        }
        return;
    }

    /* Same line count: only the affected line span is dirty. */
    {
        size_t end_line =
            ec_max_size(delta->old_end_pos.line, delta->new_end_pos.line);
        ec_view_mark_lines(view, delta->start_pos.line, end_line);
    }
}

ec_view *ec_view_create(ec_doc *doc, size_t width, size_t height) {
    ec_view *view;
    ec_status st;

    if (doc == NULL) {
        return NULL;
    }

    view = (ec_view *)ec_alloc_mem(&doc->alloc, sizeof(ec_view));
    if (view == NULL) {
        return NULL;
    }
    memset(view, 0, sizeof(ec_view));
    view->doc = doc;
    view->alloc = doc->alloc;
    view->width = width;
    view->height = height;

    st = ec_doc_add_change_listener(doc, ec_view_on_delta, view,
                                    &view->listener_id);
    if (st != EC_OK) {
        ec_free_mem(&doc->alloc, view, sizeof(ec_view));
        return NULL;
    }

    ec_view_mark_full(view);
    return view;
}

void ec_view_destroy(ec_view *view) {
    ec_allocator alloc;
    if (view == NULL) {
        return;
    }
    ec_doc_remove_change_listener(view->doc, view->listener_id);
    alloc = view->alloc;
    ec_free_mem(&alloc, view, sizeof(ec_view));
}

void ec_view_resize(ec_view *view, size_t width, size_t height) {
    if (view == NULL) {
        return;
    }
    if (view->width != width || view->height != height) {
        view->width = width;
        view->height = height;
        ec_view_mark_full(view);
    }
}

void ec_view_scroll_to(ec_view *view, size_t top_line, size_t left_col) {
    size_t max_line;
    if (view == NULL) {
        return;
    }
    max_line = ec_doc_line_count(view->doc);
    if (max_line > 0 && top_line >= max_line) {
        top_line = max_line - 1;
    }
    if (view->top_line != top_line || view->left_col != left_col) {
        view->top_line = top_line;
        view->left_col = left_col;
        ec_view_mark_full(view);
    }
}

void ec_view_ensure_visible(ec_view *view, ec_pos pos, size_t margin_lines,
                            size_t margin_cols) {
    size_t new_top;
    size_t new_left;
    size_t eff_ml;
    size_t eff_mc;

    if (view == NULL || view->height == 0 || view->width == 0) {
        return;
    }

    new_top = view->top_line;
    new_left = view->left_col;
    eff_ml = ec_min_size(margin_lines, (view->height - 1) / 2);
    eff_mc = ec_min_size(margin_cols, (view->width - 1) / 2);

    if (pos.line < new_top + eff_ml) {
        new_top = pos.line > eff_ml ? pos.line - eff_ml : 0;
    } else if (pos.line + eff_ml >= new_top + view->height) {
        new_top = pos.line + eff_ml + 1 - view->height;
    }

    if (pos.col < new_left + eff_mc) {
        new_left = pos.col > eff_mc ? pos.col - eff_mc : 0;
    } else if (pos.col + eff_mc >= new_left + view->width) {
        new_left = pos.col + eff_mc + 1 - view->width;
    }

    ec_view_scroll_to(view, new_top, new_left);
}

size_t ec_view_top_line(const ec_view *view) {
    return view != NULL ? view->top_line : 0;
}

size_t ec_view_left_col(const ec_view *view) {
    return view != NULL ? view->left_col : 0;
}

size_t ec_view_width(const ec_view *view) {
    return view != NULL ? view->width : 0;
}

size_t ec_view_height(const ec_view *view) {
    return view != NULL ? view->height : 0;
}

ec_range ec_view_visible_lines(const ec_view *view) {
    ec_range r = {0, 0};
    size_t total;
    if (view == NULL) {
        return r;
    }
    total = ec_doc_line_count(view->doc);
    r.start = ec_min_size(view->top_line, total);
    r.end = ec_min_size(r.start + view->height, total);
    return r;
}

ec_damage ec_view_peek_damage(const ec_view *view) {
    ec_damage zero;
    memset(&zero, 0, sizeof(zero));
    return view != NULL ? view->damage : zero;
}

ec_damage ec_view_take_damage(ec_view *view) {
    ec_damage d;
    memset(&d, 0, sizeof(d));
    if (view == NULL) {
        return d;
    }
    d = view->damage;
    d.revision = ec_doc_revision(view->doc);
    view->damage.dirty = false;
    view->damage.full_redraw = false;
    view->damage.first_dirty_line = 0;
    view->damage.last_dirty_line = 0;
    view->damage.revision = d.revision;
    return d;
}
