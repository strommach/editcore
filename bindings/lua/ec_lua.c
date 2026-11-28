#include "editcore.h"

#include <stdlib.h>
#include <string.h>

#include <lauxlib.h>
#include <lua.h>

#define EC_LUA_DOC_MT   "editcore.doc"
#define EC_LUA_SEL_MT   "editcore.sel"
#define EC_LUA_MARKS_MT "editcore.marks"
#define EC_LUA_VIEW_MT  "editcore.view"

/* Public module entry point prototype for -Wmissing-prototypes. */
int luaopen_editcore(lua_State *L);

typedef struct ec_lua_doc {
    ec_doc *doc;
} ec_lua_doc;

typedef struct ec_lua_sel {
    ec_sel_set *sel;
} ec_lua_sel;

typedef struct ec_lua_marks {
    ec_mark_set *marks;
} ec_lua_marks;

typedef struct ec_lua_view {
    ec_view *view;
    int doc_ref;
} ec_lua_view;

static const char *ec_status_str(ec_status st) {
    switch (st) {
    case EC_OK:
        return "ok";
    case EC_ERR_NOMEM:
        return "out of memory";
    case EC_ERR_INVALID_ARG:
        return "invalid argument";
    case EC_ERR_OUT_OF_RANGE:
        return "out of range";
    case EC_ERR_TX_ACTIVE:
        return "transaction already active";
    case EC_ERR_NO_TX:
        return "no active transaction";
    case EC_ERR_EMPTY:
        return "empty";
    case EC_ERR_NOT_FOUND:
        return "not found";
    }
    return "unknown error";
}

static size_t ec_check_size(lua_State *L, int idx) {
    lua_Integer v = luaL_checkinteger(L, idx);
    if (v < 0) {
        luaL_argerror(L, idx, "expected non-negative integer");
    }
    return (size_t)v;
}

static ec_doc *ec_check_doc(lua_State *L, int idx) {
    ec_lua_doc *ud = (ec_lua_doc *)luaL_checkudata(L, idx, EC_LUA_DOC_MT);
    if (ud->doc == NULL) {
        luaL_error(L, "attempt to use closed editcore.doc");
    }
    return ud->doc;
}

static ec_sel_set *ec_check_sel(lua_State *L, int idx) {
    ec_lua_sel *ud = (ec_lua_sel *)luaL_checkudata(L, idx, EC_LUA_SEL_MT);
    if (ud->sel == NULL) {
        luaL_error(L, "attempt to use closed editcore.sel");
    }
    return ud->sel;
}

static ec_mark_set *ec_check_marks(lua_State *L, int idx) {
    ec_lua_marks *ud = (ec_lua_marks *)luaL_checkudata(L, idx, EC_LUA_MARKS_MT);
    if (ud->marks == NULL) {
        luaL_error(L, "attempt to use closed editcore.marks");
    }
    return ud->marks;
}

static ec_view *ec_check_view(lua_State *L, int idx) {
    ec_lua_view *ud = (ec_lua_view *)luaL_checkudata(L, idx, EC_LUA_VIEW_MT);
    if (ud->view == NULL) {
        luaL_error(L, "attempt to use closed editcore.view");
    }
    return ud->view;
}

static int ec_push_status(lua_State *L, ec_status st) {
    if (st == EC_OK) {
        lua_pushboolean(L, 1);
        return 1;
    }
    lua_pushnil(L);
    lua_pushstring(L, ec_status_str(st));
    return 2;
}

static void ec_push_doc_range_string(lua_State *L, const ec_doc *doc,
                                     size_t offset, size_t len) {
    luaL_Buffer b;
    ec_chunk_iter it;
    ec_slice s;

    luaL_buffinit(L, &b);
    if (ec_doc_iter_init(doc, offset, len, &it) == EC_OK) {
        while (ec_doc_iter_next(&it, &s)) {
            luaL_addlstring(&b, s.ptr, s.len);
        }
    }
    luaL_pushresult(&b);
}

/* --------------------------------------------------------------------------
 * editcore.Doc methods
 * -------------------------------------------------------------------------- */

static int l_doc_new(lua_State *L) {
    ec_lua_doc *ud;
    ec_doc *doc;

    if (lua_gettop(L) >= 1 && !lua_isnil(L, 1)) {
        size_t len = 0;
        const char *str = luaL_checklstring(L, 1, &len);
        doc = ec_doc_create_from_bytes(NULL, str, len);
    } else {
        doc = ec_doc_create(NULL);
    }

    if (doc == NULL) {
        return luaL_error(L, "failed to allocate editcore.doc");
    }

    ud = (ec_lua_doc *)lua_newuserdata(L, sizeof(ec_lua_doc));
    ud->doc = doc;
    luaL_getmetatable(L, EC_LUA_DOC_MT);
    lua_setmetatable(L, -2);
    return 1;
}

static int l_doc_close(lua_State *L) {
    ec_lua_doc *ud = (ec_lua_doc *)luaL_checkudata(L, 1, EC_LUA_DOC_MT);
    if (ud->doc != NULL) {
        ec_doc_destroy(ud->doc);
        ud->doc = NULL;
    }
    return 0;
}

static int l_doc_byte_len(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    lua_pushinteger(L, (lua_Integer)ec_doc_byte_len(doc));
    return 1;
}

static int l_doc_line_count(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    lua_pushinteger(L, (lua_Integer)ec_doc_line_count(doc));
    return 1;
}

static int l_doc_revision(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    lua_pushinteger(L, (lua_Integer)ec_doc_revision(doc));
    return 1;
}

static int l_doc_insert(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    size_t off = ec_check_size(L, 2);
    size_t len = 0;
    const char *text = luaL_checklstring(L, 3, &len);
    return ec_push_status(L, ec_doc_insert(doc, off, text, len));
}

static int l_doc_delete(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    size_t off = ec_check_size(L, 2);
    size_t len = ec_check_size(L, 3);
    return ec_push_status(L, ec_doc_delete(doc, off, len));
}

static int l_doc_replace(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    size_t off = ec_check_size(L, 2);
    size_t del_len = ec_check_size(L, 3);
    size_t ins_len = 0;
    const char *text = luaL_checklstring(L, 4, &ins_len);
    return ec_push_status(L, ec_doc_replace(doc, off, del_len, text, ins_len));
}

static int l_doc_slice(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    size_t off = ec_check_size(L, 2);
    size_t len = ec_check_size(L, 3);
    if (off > ec_doc_byte_len(doc)) {
        return ec_push_status(L, EC_ERR_OUT_OF_RANGE);
    }
    ec_push_doc_range_string(L, doc, off, len);
    return 1;
}

static int l_doc_text(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    ec_push_doc_range_string(L, doc, 0, ec_doc_byte_len(doc));
    return 1;
}

static int l_doc_line_range(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    size_t line = ec_check_size(L, 2);
    bool inc_nl = lua_toboolean(L, 3) != 0;
    ec_range r;
    ec_status st = ec_doc_line_range(doc, line, inc_nl, &r);
    if (st != EC_OK) {
        return ec_push_status(L, st);
    }
    lua_pushinteger(L, (lua_Integer)r.start);
    lua_pushinteger(L, (lua_Integer)r.end);
    return 2;
}

static int l_doc_line(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    size_t line = ec_check_size(L, 2);
    bool inc_nl = lua_toboolean(L, 3) != 0;
    ec_range r;
    ec_status st = ec_doc_line_range(doc, line, inc_nl, &r);
    if (st != EC_OK) {
        return ec_push_status(L, st);
    }
    ec_push_doc_range_string(L, doc, r.start, r.end - r.start);
    return 1;
}

static int l_doc_byte_to_pos(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    size_t off = ec_check_size(L, 2);
    ec_pos pos;
    ec_status st = ec_doc_byte_to_pos(doc, off, &pos);
    if (st != EC_OK) {
        return ec_push_status(L, st);
    }
    lua_pushinteger(L, (lua_Integer)pos.line);
    lua_pushinteger(L, (lua_Integer)pos.col);
    return 2;
}

static int l_doc_pos_to_byte(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    ec_pos pos;
    size_t off = 0;
    ec_status st;
    pos.line = ec_check_size(L, 2);
    pos.col = ec_check_size(L, 3);
    st = ec_doc_pos_to_byte(doc, pos, &off);
    if (st != EC_OK) {
        return ec_push_status(L, st);
    }
    lua_pushinteger(L, (lua_Integer)off);
    return 1;
}

static int l_doc_find(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    size_t nlen = 0;
    const char *needle = luaL_checklstring(L, 2, &nlen);
    size_t start = lua_gettop(L) >= 3 ? ec_check_size(L, 3) : 0;
    size_t match = 0;
    ec_status st = ec_doc_find(doc, start, needle, nlen, &match);
    if (st == EC_ERR_NOT_FOUND) {
        lua_pushnil(L);
        return 1;
    }
    if (st != EC_OK) {
        return ec_push_status(L, st);
    }
    lua_pushinteger(L, (lua_Integer)match);
    return 1;
}

static int l_doc_prev_char(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    size_t off = ec_check_size(L, 2);
    lua_pushinteger(L, (lua_Integer)ec_doc_prev_char(doc, off));
    return 1;
}

static int l_doc_next_char(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    size_t off = ec_check_size(L, 2);
    lua_pushinteger(L, (lua_Integer)ec_doc_next_char(doc, off));
    return 1;
}

static int l_doc_tx_begin(lua_State *L) {
    return ec_push_status(L, ec_doc_tx_begin(ec_check_doc(L, 1)));
}

static int l_doc_tx_commit(lua_State *L) {
    return ec_push_status(L, ec_doc_tx_commit(ec_check_doc(L, 1)));
}

static int l_doc_tx_abort(lua_State *L) {
    return ec_push_status(L, ec_doc_tx_abort(ec_check_doc(L, 1)));
}

static int l_doc_undo(lua_State *L) {
    return ec_push_status(L, ec_doc_undo(ec_check_doc(L, 1)));
}

static int l_doc_redo(lua_State *L) {
    return ec_push_status(L, ec_doc_redo(ec_check_doc(L, 1)));
}

static int l_doc_can_undo(lua_State *L) {
    lua_pushboolean(L, ec_doc_can_undo(ec_check_doc(L, 1)) ? 1 : 0);
    return 1;
}

static int l_doc_can_redo(lua_State *L) {
    lua_pushboolean(L, ec_doc_can_redo(ec_check_doc(L, 1)) ? 1 : 0);
    return 1;
}

static int l_doc_history_set_limit(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    size_t limit = ec_check_size(L, 2);
    ec_doc_history_set_limit(doc, limit);
    return 0;
}

static int l_doc_view(lua_State *L) {
    ec_doc *doc = ec_check_doc(L, 1);
    size_t w = ec_check_size(L, 2);
    size_t h = ec_check_size(L, 3);
    ec_view *v = ec_view_create(doc, w, h);
    ec_lua_view *ud;

    if (v == NULL) {
        return luaL_error(L, "failed to create editcore.view");
    }

    ud = (ec_lua_view *)lua_newuserdata(L, sizeof(ec_lua_view));
    ud->view = v;
    /* Pin doc userdata in registry so GC cannot collect doc before view. */
    lua_pushvalue(L, 1);
    ud->doc_ref = luaL_ref(L, LUA_REGISTRYINDEX);

    luaL_getmetatable(L, EC_LUA_VIEW_MT);
    lua_setmetatable(L, -2);
    return 1;
}

/* --------------------------------------------------------------------------
 * editcore.Selection methods
 * -------------------------------------------------------------------------- */

static int l_sel_new(lua_State *L) {
    ec_sel_set *sel = ec_sel_create(NULL);
    ec_lua_sel *ud;
    if (sel == NULL) {
        return luaL_error(L, "failed to allocate editcore.sel");
    }
    ud = (ec_lua_sel *)lua_newuserdata(L, sizeof(ec_lua_sel));
    ud->sel = sel;
    luaL_getmetatable(L, EC_LUA_SEL_MT);
    lua_setmetatable(L, -2);
    return 1;
}

static int l_sel_close(lua_State *L) {
    ec_lua_sel *ud = (ec_lua_sel *)luaL_checkudata(L, 1, EC_LUA_SEL_MT);
    if (ud->sel != NULL) {
        ec_sel_destroy(ud->sel);
        ud->sel = NULL;
    }
    return 0;
}

static int l_sel_count(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)ec_sel_count(ec_check_sel(L, 1)));
    return 1;
}

static int l_sel_get(lua_State *L) {
    ec_sel_set *sel = ec_check_sel(L, 1);
    size_t idx = ec_check_size(L, 2);
    ec_cursor c;
    if (idx >= ec_sel_count(sel)) {
        return ec_push_status(L, EC_ERR_OUT_OF_RANGE);
    }
    c = ec_sel_get(sel, idx);
    lua_pushinteger(L, (lua_Integer)c.anchor);
    lua_pushinteger(L, (lua_Integer)c.head);
    return 2;
}

static int l_sel_set_single(lua_State *L) {
    ec_sel_set *sel = ec_check_sel(L, 1);
    size_t anchor = ec_check_size(L, 2);
    size_t head = ec_check_size(L, 3);
    return ec_push_status(L, ec_sel_set_single(sel, anchor, head));
}

static int l_sel_add(lua_State *L) {
    ec_sel_set *sel = ec_check_sel(L, 1);
    size_t anchor = ec_check_size(L, 2);
    size_t head = ec_check_size(L, 3);
    return ec_push_status(L, ec_sel_add(sel, anchor, head));
}

static int l_sel_clear_secondary(lua_State *L) {
    ec_sel_clear_secondary(ec_check_sel(L, 1));
    return 0;
}

static int l_sel_edit_replace(lua_State *L) {
    ec_sel_set *sel = ec_check_sel(L, 1);
    ec_doc *doc = ec_check_doc(L, 2);
    size_t len = 0;
    const char *text = luaL_checklstring(L, 3, &len);
    return ec_push_status(L, ec_sel_edit_replace(doc, sel, text, len));
}

/* --------------------------------------------------------------------------
 * editcore.Marks methods
 * -------------------------------------------------------------------------- */

static int l_marks_new(lua_State *L) {
    ec_mark_set *marks = ec_marks_create(NULL);
    ec_lua_marks *ud;
    if (marks == NULL) {
        return luaL_error(L, "failed to allocate editcore.marks");
    }
    ud = (ec_lua_marks *)lua_newuserdata(L, sizeof(ec_lua_marks));
    ud->marks = marks;
    luaL_getmetatable(L, EC_LUA_MARKS_MT);
    lua_setmetatable(L, -2);
    return 1;
}

static int l_marks_close(lua_State *L) {
    ec_lua_marks *ud = (ec_lua_marks *)luaL_checkudata(L, 1, EC_LUA_MARKS_MT);
    if (ud->marks != NULL) {
        ec_marks_destroy(ud->marks);
        ud->marks = NULL;
    }
    return 0;
}

static int l_marks_add(lua_State *L) {
    ec_mark_set *marks = ec_check_marks(L, 1);
    ec_extmark m;
    uint64_t id = 0;
    ec_status st;

    memset(&m, 0, sizeof(m));
    m.start = ec_check_size(L, 2);
    m.end = ec_check_size(L, 3);
    m.ns = lua_gettop(L) >= 4 ? (uint32_t)ec_check_size(L, 4) : 0;
    m.tag = lua_gettop(L) >= 5 ? (uint32_t)ec_check_size(L, 5) : 0;
    m.start_gravity =
        lua_toboolean(L, 6) ? EC_GRAVITY_RIGHT : EC_GRAVITY_LEFT;
    m.end_gravity = lua_toboolean(L, 7) ? EC_GRAVITY_RIGHT : EC_GRAVITY_LEFT;

    st = ec_marks_add(marks, m, &id);
    if (st != EC_OK) {
        return ec_push_status(L, st);
    }
    lua_pushinteger(L, (lua_Integer)id);
    return 1;
}

static int l_marks_remove(lua_State *L) {
    ec_mark_set *marks = ec_check_marks(L, 1);
    uint64_t id = (uint64_t)ec_check_size(L, 2);
    return ec_push_status(L, ec_marks_remove(marks, id));
}

static int l_marks_clear_ns(lua_State *L) {
    ec_mark_set *marks = ec_check_marks(L, 1);
    uint32_t ns = (uint32_t)ec_check_size(L, 2);
    ec_marks_clear_ns(marks, ns);
    return 0;
}

static int l_marks_count(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)ec_marks_count(ec_check_marks(L, 1)));
    return 1;
}

static int l_marks_query(lua_State *L) {
    ec_mark_set *marks = ec_check_marks(L, 1);
    ec_range r;
    bool filter = lua_gettop(L) >= 4 && !lua_isnil(L, 4);
    uint32_t ns = filter ? (uint32_t)ec_check_size(L, 4) : 0;
    size_t total;
    ec_extmark *buf = NULL;
    size_t i;

    r.start = ec_check_size(L, 2);
    r.end = ec_check_size(L, 3);

    total = ec_marks_query(marks, r, ns, filter, NULL, 0);
    lua_createtable(L, (int)total, 0);
    if (total == 0) {
        return 1;
    }

    buf = (ec_extmark *)malloc(total * sizeof(ec_extmark));
    if (buf == NULL) {
        return luaL_error(L, "out of memory");
    }
    ec_marks_query(marks, r, ns, filter, buf, total);

    for (i = 0; i < total; i++) {
        lua_createtable(L, 0, 5);
        lua_pushinteger(L, (lua_Integer)buf[i].id);
        lua_setfield(L, -2, "id");
        lua_pushinteger(L, (lua_Integer)buf[i].start);
        lua_setfield(L, -2, "start");
        lua_pushinteger(L, (lua_Integer)buf[i].end);
        lua_setfield(L, -2, "end_byte");
        lua_pushinteger(L, (lua_Integer)buf[i].ns);
        lua_setfield(L, -2, "ns");
        lua_pushinteger(L, (lua_Integer)buf[i].tag);
        lua_setfield(L, -2, "tag");
        lua_rawseti(L, -2, (int)(i + 1));
    }

    free(buf);
    return 1;
}

/* --------------------------------------------------------------------------
 * editcore.View methods
 * -------------------------------------------------------------------------- */

static int l_view_close(lua_State *L) {
    ec_lua_view *ud = (ec_lua_view *)luaL_checkudata(L, 1, EC_LUA_VIEW_MT);
    if (ud->view != NULL) {
        ec_view_destroy(ud->view);
        ud->view = NULL;
    }
    if (ud->doc_ref != LUA_NOREF) {
        luaL_unref(L, LUA_REGISTRYINDEX, ud->doc_ref);
        ud->doc_ref = LUA_NOREF;
    }
    return 0;
}

static int l_view_resize(lua_State *L) {
    ec_view_resize(ec_check_view(L, 1), ec_check_size(L, 2),
                   ec_check_size(L, 3));
    return 0;
}

static int l_view_scroll_to(lua_State *L) {
    ec_view_scroll_to(ec_check_view(L, 1), ec_check_size(L, 2),
                      ec_check_size(L, 3));
    return 0;
}

static int l_view_ensure_visible(lua_State *L) {
    ec_view *view = ec_check_view(L, 1);
    ec_pos pos;
    size_t ml = lua_gettop(L) >= 4 ? ec_check_size(L, 4) : 0;
    size_t mc = lua_gettop(L) >= 5 ? ec_check_size(L, 5) : 0;
    pos.line = ec_check_size(L, 2);
    pos.col = ec_check_size(L, 3);
    ec_view_ensure_visible(view, pos, ml, mc);
    return 0;
}

static int l_view_top_line(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)ec_view_top_line(ec_check_view(L, 1)));
    return 1;
}

static int l_view_left_col(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)ec_view_left_col(ec_check_view(L, 1)));
    return 1;
}

static int l_view_visible_lines(lua_State *L) {
    ec_range r = ec_view_visible_lines(ec_check_view(L, 1));
    lua_pushinteger(L, (lua_Integer)r.start);
    lua_pushinteger(L, (lua_Integer)r.end);
    return 2;
}

static int l_view_take_damage(lua_State *L) {
    ec_damage d = ec_view_take_damage(ec_check_view(L, 1));
    lua_createtable(L, 0, 5);
    lua_pushboolean(L, d.dirty ? 1 : 0);
    lua_setfield(L, -2, "dirty");
    lua_pushboolean(L, d.full_redraw ? 1 : 0);
    lua_setfield(L, -2, "full_redraw");
    lua_pushinteger(L, (lua_Integer)d.first_dirty_line);
    lua_setfield(L, -2, "first_line");
    lua_pushinteger(L, (lua_Integer)d.last_dirty_line);
    lua_setfield(L, -2, "last_line");
    lua_pushinteger(L, (lua_Integer)d.revision);
    lua_setfield(L, -2, "revision");
    return 1;
}

/* --------------------------------------------------------------------------
 * Top-level UTF-8 helpers & module registration
 * -------------------------------------------------------------------------- */

static int l_utf8_validate(lua_State *L) {
    size_t len = 0;
    const char *s = luaL_checklstring(L, 1, &len);
    size_t err = 0;
    if (ec_utf8_validate(s, len, &err)) {
        lua_pushboolean(L, 1);
        return 1;
    }
    lua_pushboolean(L, 0);
    lua_pushinteger(L, (lua_Integer)err);
    return 2;
}

static int l_utf8_count_codepoints(lua_State *L) {
    size_t len = 0;
    const char *s = luaL_checklstring(L, 1, &len);
    lua_pushinteger(L, (lua_Integer)ec_utf8_count_codepoints(s, len));
    return 1;
}

static void ec_register_mt(lua_State *L, const char *name,
                           const luaL_Reg *methods) {
    luaL_newmetatable(L, name);
    lua_pushvalue(L, -1);
    lua_setfield(L, -2, "__index");
#if LUA_VERSION_NUM == 501
    luaL_register(L, NULL, methods);
#else
    luaL_setfuncs(L, methods, 0);
#endif
    lua_pop(L, 1);
}

static const luaL_Reg doc_methods[] = {
    {"__gc", l_doc_close},
    {"close", l_doc_close},
    {"byte_len", l_doc_byte_len},
    {"line_count", l_doc_line_count},
    {"revision", l_doc_revision},
    {"insert", l_doc_insert},
    {"delete", l_doc_delete},
    {"replace", l_doc_replace},
    {"slice", l_doc_slice},
    {"text", l_doc_text},
    {"line_range", l_doc_line_range},
    {"line", l_doc_line},
    {"byte_to_pos", l_doc_byte_to_pos},
    {"pos_to_byte", l_doc_pos_to_byte},
    {"find", l_doc_find},
    {"prev_char", l_doc_prev_char},
    {"next_char", l_doc_next_char},
    {"tx_begin", l_doc_tx_begin},
    {"tx_commit", l_doc_tx_commit},
    {"tx_abort", l_doc_tx_abort},
    {"undo", l_doc_undo},
    {"redo", l_doc_redo},
    {"can_undo", l_doc_can_undo},
    {"can_redo", l_doc_can_redo},
    {"history_set_limit", l_doc_history_set_limit},
    {"view", l_doc_view},
    {NULL, NULL}};

static const luaL_Reg sel_methods[] = {
    {"__gc", l_sel_close},
    {"close", l_sel_close},
    {"count", l_sel_count},
    {"get", l_sel_get},
    {"set_single", l_sel_set_single},
    {"add", l_sel_add},
    {"clear_secondary", l_sel_clear_secondary},
    {"edit_replace", l_sel_edit_replace},
    {NULL, NULL}};

static const luaL_Reg marks_methods[] = {
    {"__gc", l_marks_close},
    {"close", l_marks_close},
    {"add", l_marks_add},
    {"remove", l_marks_remove},
    {"clear_ns", l_marks_clear_ns},
    {"count", l_marks_count},
    {"query", l_marks_query},
    {NULL, NULL}};

static const luaL_Reg view_methods[] = {
    {"__gc", l_view_close},
    {"close", l_view_close},
    {"resize", l_view_resize},
    {"scroll_to", l_view_scroll_to},
    {"ensure_visible", l_view_ensure_visible},
    {"top_line", l_view_top_line},
    {"left_col", l_view_left_col},
    {"visible_lines", l_view_visible_lines},
    {"take_damage", l_view_take_damage},
    {NULL, NULL}};

static const luaL_Reg module_funcs[] = {
    {"doc", l_doc_new},
    {"selection", l_sel_new},
    {"marks", l_marks_new},
    {"utf8_validate", l_utf8_validate},
    {"utf8_count_codepoints", l_utf8_count_codepoints},
    {NULL, NULL}};

int luaopen_editcore(lua_State *L) {
    ec_register_mt(L, EC_LUA_DOC_MT, doc_methods);
    ec_register_mt(L, EC_LUA_SEL_MT, sel_methods);
    ec_register_mt(L, EC_LUA_MARKS_MT, marks_methods);
    ec_register_mt(L, EC_LUA_VIEW_MT, view_methods);

    lua_newtable(L);
#if LUA_VERSION_NUM == 501
    luaL_register(L, NULL, module_funcs);
#else
    luaL_setfuncs(L, module_funcs, 0);
#endif
    lua_pushliteral(L, "0.1.0");
    lua_setfield(L, -2, "VERSION");
    return 1;
}
