-- The standard library.  Runs in a directory where it may create files.
local function same(actual, expected, what)
  if actual ~= expected or math.type(actual) ~= math.type(expected) then
    error(string.format("%s: %s, expected %s", what or "value", tostring(actual), tostring(expected)), 2)
  end
end
local function list(...) return table.concat(table.pack(...), ",") end

-- string
same(("hello"):upper(), "HELLO"); same(("abc"):reverse(), "cba"); same(("ab"):rep(3, "-"), "ab-ab-ab")
same(("hello world"):find("o w"), 5); same(("a.b"):find(".", 1, true), 2); same(("x"):byte(), 120)
same(list(("key = value"):match("^(%w+)%s*=%s*(%w+)$")), "key,value")
same(("hello"):sub(-3, -2), "ll"); same(#("\0a\0"), 3); same(("a\0b"):find("\0", 1, true), 2)
same(("one two  three"):gsub("%s+", "_"), "one_two_three")
same(("$name is $age"):gsub("%$(%w+)", { name = "Ann", age = 7 }), "Ann is 7")
same(("abc"):gsub("%w", "%0%0"), "aabbcc"); same(("(a(b)c)"):match("%b()"), "(a(b)c)")
same(("THE (quick) fox"):find("%((%a+)%)"), 5); same(("f(a,b)"):gsub("%f[%w]%w+", string.upper), "F(A,B)")
local words = {}
for word in ("the quick brown fox"):gmatch("%a+") do words[#words + 1] = word end
same(#words, 4); same(words[3], "brown")
same(string.format("%5d|%-5d|%05d|%+d|%x|%X|%#x|%o", 42, 42, 42, 42, 255, 255, 255, 8),
  "   42|42   |00042|+42|ff|FF|0xff|10")
same(string.format("%.3f|%10.2f|%e|%g|%g|%.14g", 1 / 3, 2.5, 12345.678, 1e20, 0.0001, 0.1),
  "0.333|      2.50|1.234568e+04|1e+20|0.0001|0.1")
same(string.format("%s|%10s|%-10s|%.2s|%q|%c|%%", true, "right", "left", "cut", 'say "hi"\n', 65),
  'true|     right|left      |cu|"say \\"hi\\"\\\n"|A|%')
same(string.format("%a", 1.0), "0x1p+0"); same(string.format("%i", 3.0), "3")
same(string.format("%q", 1 / 3), "0x1.5555555555555p-2"); same(string.format("%d", math.mininteger), "-9223372036854775808")
same(string.pack("<i4", 100), "d\0\0\0"); same(string.unpack("<i4", "d\0\0\0"), 100)
same(list(string.unpack(">I2 s1 z d", string.pack(">I2 s1 z d", 513, "abc", "end", 0.25))), "513,abc,end,0.25,19")
same(string.packsize("i4 i8 !8 d"), 24); same(tostring(tonumber("  0x1p4  ")), "16.0")
same(tonumber("zz", 36), 1295); same(tonumber("8", 8), nil); same(tonumber("1e"), nil); same(tonumber("0x"), nil)

-- table
local t = { 5, 2, 8, 1, 9, 3 }
table.sort(t); same(table.concat(t, " "), "1 2 3 5 8 9")
table.sort(t, function(x, y) return x > y end); same(table.concat(t, " ", 2, 4), "8 5 3")
table.insert(t, 1, 100); table.insert(t, 0); same(table.remove(t, 1), 100); same(table.remove(t), 0); same(#t, 6)
same(list(table.unpack({ 1, 2, 3 }, 2)), "2,3"); same(table.pack(nil, nil).n, 2)
same(table.concat(table.move({ 1, 2, 3 }, 1, 3, 2), ","), "1,1,2,3")
local big = {}
local seed = 42
for i = 1, 20000 do seed = (seed * 1103515245 + 12345) % 2147483648; big[i] = seed end
table.sort(big)
for i = 2, #big do assert(big[i - 1] <= big[i]) end

-- math
same(math.floor(-3.5), -4); same(math.ceil(-3.5), -3); same(math.tointeger(3.0), 3); same(math.tointeger(3.5), nil)
same(math.max(1, 5, 3), 5); same(math.min(2.5, 1), 1); same(math.fmod(-7, 3), -1); same(math.abs(math.mininteger), math.mininteger)
same(math.ult(1, -1), true); same(select(2, math.modf(-3.25)), -0.25); same(math.sqrt(144), 12.0)
local function near(x, y) assert(math.abs(x - y) <= 1e-14 * math.max(1, math.abs(y)), x .. " is not " .. y) end
near(math.sin(1), 0.8414709848078965); near(math.cos(1), 0.5403023058681398); near(math.tan(1), 1.5574077246549023)
near(math.asin(0.5), 0.5235987755982989); near(math.acos(0.5), 1.0471975511965979); near(math.atan(1, -1), 2.356194490192345)
near(math.exp(1), 2.718281828459045); near(math.log(10), 2.302585092994046); same(math.log(8, 2), 3.0); same(math.log(1000, 10), 3.0)
math.randomseed(7); local r1 = math.random(1000000); math.randomseed(7); same(math.random(1000000), r1)
for _ = 1, 1000 do local x = math.random(3, 5); assert(x >= 3 and x <= 5); x = math.random(); assert(x >= 0 and x < 1) end

-- utf8
same(utf8.char(1055, 1088, 8364, 128512), "Пр€😀"); same(utf8.len("Привіт"), 6); same(#"Привіт", 12)
same(utf8.codepoint("€"), 8364); same(utf8.offset("Привіт", 3), 5); same(utf8.len("\xff"), nil)
local codes = {}
for _, c in utf8.codes("aж€") do codes[#codes + 1] = c end
same(table.concat(codes, " "), "97 1078 8364")

-- io
local name = "library.txt"
local f = assert(io.open(name, "w"))
same(io.type(f), "file"); assert(f:write("first line\n", 42, " ", 3.5, "\n", "last"))
assert(f:close()); same(io.type(f), "closed file")
f = assert(io.open(name))
same(f:read(), "first line"); same(list(f:read("n", "n")), "42,3.5"); same(f:read("L"), "\n"); same(f:read(2), "la")
same(f:read("a"), "st"); same(f:read("a"), ""); same(f:read("l"), nil); same(f:read(0), nil)
same(f:seek("set", 6), 6); same(f:read("l"), "line"); same(f:seek("end"), 22); same(f:seek("cur", -4), 18); same(f:read(9), "last")
f:close()
f = assert(io.open(name, "a+")); f:write("\nmore"); f:close()
local lines = {}
for line in io.lines(name) do lines[#lines + 1] = line end
same(#lines, 4); same(lines[4], "more")
f = assert(io.open(name, "r+b")); f:write("FIRST"); f:seek("set", 0); same(f:read(), "FIRST line"); f:close()
f = assert(io.open(name, "w")); assert(f:setvbuf("full", 65536))
for i = 1, 5000 do f:write(i, "\n") end
f:close()
local total = 0
for n in io.lines(name, "n") do total = total + n end
same(total, 12502500)
local missing, message, code = io.open("no such/file")
same(missing, nil); same(message, "no such/file: No such file or directory"); same(code, 2)
assert(not pcall(io.lines, "no such file"))
f = assert(io.tmpfile()); f:write("x"); f:seek("set"); same(f:read("a"), "x"); f:close()

-- os
assert(os.rename(name, "renamed.txt")); assert(os.remove("renamed.txt"))
same(select(2, os.remove("renamed.txt")), "renamed.txt: No such file or directory")
local temporary = os.tmpname(); assert(io.open(temporary, "w")):close(); assert(os.remove(temporary))
same(os.date("!%Y-%m-%d %H:%M:%S %a %b %j", 86400 * 365), "1971-01-01 00:00:00 Fri Jan 001")
same(os.date("!*t", 0).year, 1970); same(os.date("!%c", 0), "Thu Jan  1 00:00:00 1970")
local when = os.time { year = 2026, month = 2, day = 30, hour = 12 }
same(os.date("%d.%m.%Y", when), "02.03.2026"); same(os.difftime(when, when - 5), 5.0)
assert(os.time() > 1700000000 and os.clock() >= 0 and not pcall(os.date, "%Ez", 0))
same(os.getenv("NO_SUCH_VARIABLE"), nil); same(os.setlocale("C"), "C"); same(os.setlocale(), "C")
local ok, how, status = os.execute("exit 3")
same(ok, nil); same(how, "exit"); same(status, 3)
local pipe = assert(io.popen("echo from the shell"))
same(pipe:read("a"), "from the shell\n"); assert(pipe:close())
pipe = assert(io.popen("cat > piped.txt", "w")); pipe:write("to the shell"); assert(pipe:close())
f = assert(io.open("piped.txt")); same(f:read("a"), "to the shell"); f:close(); os.remove("piped.txt")

-- load, dump, require
local env = { x = 5 }
same(load("x = x + 1; return x", "chunk", "t", env)(), 6); same(env.x, 6)
local parts = { "return ", "1 + ", "2" }
same(load(function() return table.remove(parts, 1) end)(), 3)
local binary = string.dump(function(n) local s = 0; for i = 1, n do s = s + i end; return s end, true)
same(load(binary, "binary", "b")(100), 5050); same(load(binary, "binary", "t"), nil)
f = assert(io.open("mymodule.lua", "w"))
f:write("local M = {}; function M.twice(x) return 2 * x end; M.name = ...; return M\n"); f:close()
local module = require "mymodule"
same(module.twice(21), 42); same(module.name, "mymodule"); same(require "mymodule", module)
same(package.loaded.mymodule, module); os.remove("mymodule.lua")
same(package.config:sub(1, 1), "/")
assert(debug.getinfo(1, "S").short_src:find("library.lua"))
local line = debug.getinfo(1, "l").currentline
same(debug.getinfo(1, "l").currentline, line + 1)
print("library ok")
