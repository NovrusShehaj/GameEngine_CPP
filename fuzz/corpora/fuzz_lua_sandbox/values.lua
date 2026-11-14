function on_round_end(w,r,n) local s=0 for i=1,n*1000 do s=s+i end return utf8.char(65, 66), math.huge, -0.0, s, table.concat({1,2,3},",") end
