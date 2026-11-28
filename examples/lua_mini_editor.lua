-- Minimal example showing how a user builds custom modal keymaps and commands
-- in Lua on top of editcore's headless C99 engine.
--
-- Run with:
--   make lua
--   LUA_CPATH="build/?.so;;" luajit examples/lua_mini_editor.lua

local ec = require("editcore")

local Editor = {}
Editor.__index = Editor

function Editor.new(initial_text)
    local doc = ec.doc(initial_text or "")
    return setmetatable({
        doc = doc,
        sel = ec.selection(),
        view = doc:view(80, 20),
        mode = "normal",
    }, Editor)
end

-- User-defined keymap dispatch (completely outside libeditcore!)
function Editor:press(key)
    if self.mode == "insert" then
        if key == "<Esc>" then
            self.mode = "normal"
            return
        end
        self.sel:edit_replace(self.doc, key)
        return
    end

    -- Normal mode commands
    if key == "i" then
        self.mode = "insert"
    elseif key == "u" then
        self.doc:undo()
    elseif key == "<C-r>" then
        self.doc:redo()
    elseif key == "dd" then
        local _, head = self.sel:get(0)
        local line = self.doc:byte_to_pos(head)
        local s, e = self.doc:line_range(line, true)
        self.doc:delete(s, e - s)
        self.sel:set_single(s, s)
    end
end

function Editor:render_summary()
    local dmg = self.view:take_damage()
    local s, e = self.view:visible_lines()
    print(string.format("[%s] rev=%d dirty=%s lines=%d..%d",
        self.mode, dmg.revision, tostring(dmg.dirty), s, e - 1))
    for l = s, e - 1 do
        print(string.format("%2d | %s", l + 1, self.doc:line(l)))
    end
end

local ed = Editor.new("hello world\nsecond line\nthird line\n")
ed:render_summary()

ed:press("i")
ed:press("EDIT: ")
ed:press("<Esc>")
ed:render_summary()

ed:press("dd")
ed:render_summary()

ed:press("u")
ed:render_summary()
