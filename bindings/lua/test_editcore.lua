local ec = require("editcore")

assert(ec.VERSION == "0.1.0", "unexpected version")

-- 1. Document basics, lines, coordinates, UTF-8, and search
local doc = ec.doc("alpha\nbeta\ngamma")
assert(doc:byte_len() == 16)
assert(doc:line_count() == 3)
assert(doc:line(1) == "beta")
assert(doc:line(1, true) == "beta\n")

local line, col = doc:byte_to_pos(8)
assert(line == 1 and col == 2)
assert(doc:pos_to_byte(1, 2) == 8)

assert(doc:find("gam") == 11)
assert(doc:find("missing") == nil)

-- 2. Transactions + undo/redo
assert(doc:tx_begin())
assert(doc:insert(0, ">>> "))
assert(doc:replace(15, 5, "GAMMA"))
assert(doc:tx_commit())
assert(doc:text() == ">>> alpha\nbeta\nGAMMA")

assert(doc:can_undo())
assert(doc:undo())
assert(doc:text() == "alpha\nbeta\ngamma")
assert(doc:can_redo())
assert(doc:redo())
assert(doc:text() == ">>> alpha\nbeta\nGAMMA")

-- 3. Multi-cursor selection atomic replace
local d2 = ec.doc("x + x = x")
local sel = ec.selection()
sel:set_single(0, 1)
sel:add(4, 5)
sel:add(8, 9)
assert(sel:count() == 3)
assert(sel:edit_replace(d2, "val"))
assert(d2:text() == "val + val = val")
assert(d2:undo())
assert(d2:text() == "x + x = x")

-- 4. Viewport damage tracking + GC safety
local v = d2:view(80, 10)
local dmg = v:take_damage()
assert(dmg.dirty and dmg.full_redraw)
dmg = v:take_damage()
assert(not dmg.dirty)

assert(d2:insert(0, "y = "))
dmg = v:take_damage()
assert(dmg.dirty and not dmg.full_redraw and dmg.first_line == 0 and dmg.last_line == 0)

-- 5. Extmarks
local marks = ec.marks()
local id = marks:add(0, 5, 1, 42)
assert(id == 1 and marks:count() == 1)
local hits = marks:query(2, 6, 1)
assert(#hits == 1 and hits[1].tag == 42)

-- 6. UTF-8 helpers
assert(ec.utf8_validate("hello \xF0\x9F\x9A\x80") == true)
assert(ec.utf8_count_codepoints("a\xC3\xA9\xF0\x9F\x9A\x80") == 3)

-- Exercise GC cleanup order (dropping doc reference before view)
d2 = nil
collectgarbage("collect")
assert(v:top_line() == 0)
v:close()

print("Lua editcore binding tests passed!")
