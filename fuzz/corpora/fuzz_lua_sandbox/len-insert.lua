local t = setmetatable({}, {__len=function() return 1e15 end}) function f() table.insert(t, 1, 0) end
