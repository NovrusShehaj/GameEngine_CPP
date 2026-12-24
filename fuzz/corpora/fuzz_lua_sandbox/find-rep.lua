function on_kill() local s=string.rep("a",3000) return s:find("a.-b") , ("x"):rep(1e9) end
