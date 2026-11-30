-- The relay's Lua leg (relay.py): string.gsub, with a pattern and a function.
local M = {}

-- make(next_leg) is this leg: it changes the text and hands it on itself.
function M.make(next_leg)
  return function(s, log)
    local t = s:gsub("(%a)(%a*)", function(first, rest) return first:upper() .. rest end)
    log:append("string.gsub and a function\t" .. t)
    return next_leg(t, log)
  end
end

return M
