-- The language: numbers, closures, metatables, coroutines, errors, garbage.
local function same(actual, expected, what)
  if actual ~= expected or math.type(actual) ~= math.type(expected) then
    error(string.format("%s: %s, expected %s", what or "value", tostring(actual), tostring(expected)), 2)
  end
end
local function fails(pattern, f, ...)
  local ok, message = pcall(f, ...)
  if ok or not tostring(message):find(pattern) then
    error("expected the error '" .. pattern .. "', got " .. tostring(message), 2)
  end
end

-- integers and floats
same(7 // 2, 3); same(-7 // 2, -4); same(7 % -3, -2); same(-7 % 3, 2)
same(7.5 // 2, 3.0); same(-7.5 % 2, 0.5); same(7 / 2, 3.5); same(2 ^ 10, 1024.0)
same(math.maxinteger + 1, math.mininteger); same(math.mininteger // -1, math.mininteger)
same(0xffffffffffffffff, -1); same(0x7fffffffffffffff, math.maxinteger)
same(1 << 63, math.mininteger); same(1 << 64, 0); same(-1 >> 60, 15); same(~5 & 0xff, 250)
same(5 // 0.0, math.huge); same(-5 % math.huge, math.huge); assert(0 / 0 ~= 0 / 0)
same(3 | 4.0, 7); same("10" + 5, 15); same("0x10" * 1, 16); same("3.0" + 1, 4.0); same(10 .. "", "10")
same(1e15, 1000000000000000.0); same(tostring(1e15), "1e+15"); same(tostring(2^63), "9.2233720368548e+18")
same(tostring(-0.0), "-0.0"); same(tostring(3.0), "3.0"); same(1 == 1.0, true); same(math.type(1), "integer")
assert(1 < 1.5 and math.maxinteger < 2^63 and math.maxinteger + 0.0 == 2^63 and 2^53 ~= (1 << 53) + 1)
fails("attempt to divide by zero", function() return 1 // 0 end)
fails("number has no integer representation", function() return 1.5 | 1 end)

-- closures, varargs, goto, local attributes
local function counter() local n = 0; return function() n = n + 1; return n end end
local a, b = counter(), counter()
a(); a(); same(a(), 3); same(b(), 1)
local functions = {}
for i = 1, 3 do functions[i] = function() i = i + 10; return i end end
same(functions[1](), 11); same(functions[1](), 21); same(functions[3](), 13)
local function count(...) return select("#", ...), (select(-1, ...)) end
same(count(1, nil, nil), 3); same(select(2, count(1, 2, 9)), 9)
local sum = 0
for i = 10, 1, -3 do
  if i == 7 then goto continue end
  sum = sum + i
  ::continue::
end
same(sum, 15)
for i = math.maxinteger - 1, math.maxinteger do sum = i end
same(sum, math.maxinteger)
local order = {}
do
  local function closer(name) return setmetatable({}, { __close = function() order[#order + 1] = name end }) end
  local first <close> = closer("first")
  local second <close> = closer("second")
  local limit <const> = 5
  order[#order + 1] = "body" .. limit
end
same(table.concat(order, " "), "body5 second first")

-- deep recursion and tail calls
local function depth(n) if n == 0 then return 0 end return 1 + depth(n - 1) end
same(depth(10000), 10000)
local function loop(n) if n == 0 then return "end" end return loop(n - 1) end
same(loop(300000), "end")
fails("stack overflow", function() local function f() return 1 + f() end return f() end)

-- metatables
local Vector = {}
Vector.__index = Vector
Vector.__add = function(p, q) return Vector.new(p.x + q.x, p.y + q.y) end
Vector.__eq = function(p, q) return p.x == q.x and p.y == q.y end
Vector.__lt = function(p, q) return p:length() < q:length() end
Vector.__le = function(p, q) return p:length() <= q:length() end
Vector.__len = function() return 2 end
Vector.__call = function(self, k) return self[k] end
Vector.__tostring = function(p) return "(" .. p.x .. ", " .. p.y .. ")" end
Vector.__concat = function(p, q) return tostring(p) .. tostring(q) end
Vector.__unm = function(p) return Vector.new(-p.x, -p.y) end
Vector.__name = "Vector"
function Vector.new(x, y) return setmetatable({ x = x, y = y }, Vector) end
function Vector:length() return (self.x ^ 2 + self.y ^ 2) ^ 0.5 end
local v = Vector.new(3, 4)
same(v:length(), 5.0); same(tostring(v + v), "(6, 8)"); assert(v == Vector.new(3, 4) and v < v + v and v <= v)
same(#v, 2); same(v("x"), 3); same(v .. -v, "(3, 4)(-3, -4)")
fails("attempt to perform arithmetic on a nil value %(field 'z'%)", function() return v.z + 1 end)
fails("attempt to compare number with nil", function() return 1 < v.z end)
fails("attempt to call a nil value %(method 'fly'%)", function() v:fly() end)
local log = {}
local proxy = setmetatable({}, {
  __index = function(_, k) return k .. "!" end,
  __newindex = function(t, k, value) log[#log + 1] = k; rawset(t, k, value) end,
})
same(proxy.name, "name!"); proxy.x = 1; proxy.x = 2; same(#log, 1); same(rawget(proxy, "y"), nil)

-- coroutines
local squares = coroutine.wrap(function(limit)
  for i = 1, limit do
    local ok, value = pcall(function() return coroutine.yield(i * i) end)
    assert(ok and value == "next")
  end
  return "done"
end)
same(squares(3), 1); same(squares("next"), 4); same(squares("next"), 9); same(squares("next"), "done")
fails("cannot resume dead coroutine", squares)
local thread = coroutine.create(function() local x <close> = setmetatable({}, { __close = function() log = "closed" end })
  coroutine.yield() end)
coroutine.resume(thread); same(coroutine.status(thread), "suspended")
assert(coroutine.close(thread)); same(log, "closed"); same(coroutine.status(thread), "dead")
local many = {}
for i = 1, 2000 do many[i] = coroutine.wrap(function() local n = i; while true do coroutine.yield(n); n = n + 1 end end) end
for _ = 1, 3 do for i = 1, 2000 do many[i]() end end
same(many[2000](), 2003)

-- errors: values, line numbers, tracebacks
local ok, value = pcall(error, { code = 7 })
same(value.code, 7)
same(select(2, pcall(error, "plain", 0)), "plain")
local chunk = assert(load("local x = 1\n\nerror('third line')", "=chunk"))
same(select(2, pcall(chunk)), "chunk:3: third line")
same(select(2, load("x = = 1", "=bad")), "bad:1: unexpected symbol near '='")
same(select(2, load("for i = 1 do end", "=bad")), "bad:1: ',' expected near 'do'")
local _, trace = xpcall(function() error("deep") end, debug.traceback)
assert(trace:find("deep") and trace:find("stack traceback:") and trace:find("in function 'xpcall'"))
fails("unfinished string", function() assert(load('x = "abc')) end)

-- garbage collection
local weak = setmetatable({}, { __mode = "v" })
local collected = 0
for i = 1, 100 do weak[i] = setmetatable({}, { __gc = function() collected = collected + 1 end }) end
collectgarbage(); collectgarbage()
same(collected, 100); same(next(weak), nil)
collectgarbage("generational")
local data = {}
for i = 1, 100000 do data[i % 1000 + 1] = { i, tostring(i) } end
same(data[1][2], "100000")
collectgarbage("incremental"); data = nil; collectgarbage()
assert(collectgarbage("count") < 20000)
print("language ok")
