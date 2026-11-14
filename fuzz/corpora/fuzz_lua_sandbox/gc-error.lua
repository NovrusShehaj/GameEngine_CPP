setmetatable({}, {__gc=function() while true do end end}) function f() error({}) end
