// The C++ library: this program is built twice, with lib/c/include/c++ and with
// libstdc++.  Both builds do the same random operations; t_cxx.c compares what
// they print.
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cctype>
#include <cerrno>
#include <cfloat>
#include <cinttypes>
#include <climits>
#include <clocale>
#include <cmath>
#include <compare>
#include <concepts>
#include <csetjmp>
#include <csignal>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <cwctype>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>

using namespace std::literals;

static uint64_t state = 88172645463325252ull;
static unsigned rnd()
{
    state ^= state << 13, state ^= state >> 7, state ^= state << 17;
    return unsigned(state >> 16);
}
static size_t below(size_t n) { return n ? rnd() % n : 0; }

// Everything observable goes into a sum; line() prints it.
static uint64_t sum = 14695981039346656037ull;
static const char *section = "";
static void put(uint64_t v)
{
    for (int i = 0; i < 8; i++, v >>= 8) sum = (sum ^ (v & 255)) * 1099511628211ull;
}
static void put(std::string_view s) { put(uint64_t(s.size())); for (char c : s) put(uint64_t((unsigned char)c)); }
static void line(int step) { printf("%s %d %016" PRIx64 "\n", section, step, sum); }
static int sign(int v) { return (v > 0) - (v < 0); }
static uint64_t pos(size_t v) { return v == std::string::npos ? ~uint64_t(0) : v; }

// Counts its instances and notices when it is copied as plain bytes.
struct Item {
    static int live;
    int v;
    Item *self;
    std::string text;
    Item(int x = -1) : v(x), self(this), text(size_t(x & 31), char('a' + (x & 15))) { live++; }
    Item(const Item &i) : v(i.v), self(this), text(i.text) { live++; check(); i.check(); }
    Item(Item &&i) noexcept : v(i.v), self(this), text(std::move(i.text)) { live++; i.v = -2; i.text.clear(); }
    Item &operator=(const Item &i) { check(), i.check(); v = i.v, text = i.text; return *this; }
    Item &operator=(Item &&i) noexcept { check(); v = i.v; text = std::move(i.text); if (this != &i) i.v = -2, i.text.clear(); return *this; }
    ~Item() { check(); live--; self = nullptr; }
    void check() const { if (self != this) abort(); }
    bool operator<(const Item &i) const { return v < i.v; }
    bool operator==(const Item &i) const { return v == i.v && text == i.text; }
};
int Item::live;
template <> struct std::hash<Item> { size_t operator()(const Item &i) const { return size_t(i.v); } };
static void put(const Item &i) { i.check(); put(uint64_t(i.v)); put(i.text); }
static void put(int v) { put(uint64_t(v)); }
template <class A, class B> static void put(const std::pair<A, B> &p) { put(p.first); put(p.second); }
template <class C> static void put_all(const C &c)
{
    put(uint64_t(c.size()));
    for (const auto &v : c) put(v);
}

static void test_string()
{
    section = "string";
    std::vector<std::string> pool(8);
    auto text = [](size_t max) { std::string s; for (size_t n = below(max); n--;) s += char('a' + below(4)); return s; };
    for (int step = 0; step < 60000; step++) {
        std::string &a = pool[below(pool.size())], &b = pool[below(pool.size())];
        size_t i = below(a.size() + 1), n = below(12);
        const char *literal = "abcab";
        switch (below(34)) {
        case 0: a = text(below(8) ? 24 : 200); break;
        case 1: a += b; break;
        case 2: a += char('a' + below(4)); break;
        case 3: a.append(b, below(b.size() + 1), n); break;
        case 4: a.insert(i, b); break;
        case 5: a.erase(i, n); break;
        case 6: a.replace(i, n, b); break;
        case 7: a.replace(i, n, n, 'x'); break;
        case 8: a = b.substr(below(b.size() + 1), n); break;
        case 9: a = b; break;
        case 10: if (&a != &b) { a = std::move(b); b.clear(); } break;
        case 11: a.swap(b); break;
        case 12: a.resize(below(40), 'z'); break;
        case 13: if (!a.empty()) a.pop_back(); break;
        case 14: a.insert(a.begin() + ptrdiff_t(i), 'q'); break;
        case 15: if (i < a.size()) a.erase(a.begin() + ptrdiff_t(i)); break;
        case 16: a.append(a); break;
        case 17: a.insert(i, a); break;
        case 18: a.replace(i, n, a.data(), a.size() / 2); break;
        case 19: a = a + b + "-" + char('0' + n) + literal; break;
        case 20: a = "<" + b + std::string(n, '.'); break;
        case 21: a.assign(b.rbegin(), b.rend()); break;
        case 22: a.reserve(below(100)); if (below(2)) a.shrink_to_fit(); break;
        case 23: std::erase(a, 'b'); break;
        case 24: a.insert(0, 1, 'c'); a.insert(0, literal, 2); break;
        case 25: a = a.c_str() + i; break;
        case 26: a = std::to_string(int(rnd())) + std::to_string(rnd()) + std::to_string(int64_t(state)) + std::to_string(state); break;
        case 27: a = std::to_string(double(int(rnd())) / 1000.0); break;
        case 28: std::sort(a.begin(), a.end()); break;
        case 29: a = std::move(a) + b; break;
        case 31: a.assign(b, below(b.size() + 1), n); break;
        case 32: a.insert(i, b, below(b.size() + 1), n); break;
        case 30: a = { 'x', 'y', char('a' + n) }; break;
        default: break;
        }
        if (a.size() > 2000) a.resize(20);
        i = below(a.size() + 1);
        std::string_view v = b, w = std::string_view(a).substr(i, n);
        put(a);
        put(uint64_t(strlen(a.c_str())));
        put(pos(a.find(b, i))), put(pos(a.rfind(b, i))), put(pos(a.find(char('a' + n % 4), i)));
        put(pos(a.rfind('c', i))), put(pos(a.find_first_of("bd", i))), put(pos(a.find_last_of("bd", i)));
        put(pos(a.find_first_not_of("ab", i))), put(pos(a.find_last_not_of("ab", i)));
        put(pos(a.find("ab"))), put(pos(a.rfind("ab"))), put(pos(a.find(""sv, i))), put(pos(v.find_last_not_of('a')));
        put(pos(v.find(w))), put(pos(v.rfind(w))), put(pos(v.find_first_of(w))), put(pos(v.find_last_of(w)));
        put(sign(a.compare(b))), put(sign(a.compare(i, n, b))), put(sign(v.compare(w)));
        put(sign(a.compare(i, n, b, 0, 2))), put(sign(a.compare(i, 2, literal, 2)));
        put(int(a < b)), put(int(a == b)), put(int(a != "abc")), put(int("abc" < a)), put(int(v >= a)), put(int(w == v));
        put(int(a.starts_with(w))), put(int(a.ends_with(w))), put(int(a.starts_with('a'))), put(int(a.ends_with('a')));
        if (step % 5000 == 0) line(step);
    }
    size_t end = 0;
    put(uint64_t(std::stoi("123xyz", &end))), put(uint64_t(end)), put(uint64_t(std::stoul("ff", nullptr, 16)));
    put(uint64_t(std::stod("2.5e3") * 4)), put(uint64_t(std::stoll("-9000000000")));
    line(-1);
}

static void test_vector()
{
    section = "vector";
    std::vector<std::vector<Item>> pool(5);
    std::vector<int> plain;
    for (int step = 0; step < 40000; step++) {
        auto &a = pool[below(pool.size())], &b = pool[below(pool.size())];
        auto at = a.begin() + ptrdiff_t(below(a.size() + 1));
        size_t n = below(6);
        int v = int(below(1000));
        switch (below(24)) {
        case 0: case 1: case 2: a.push_back(Item(v)); break;
        case 3: a.emplace_back(v); break;
        case 4: if (!a.empty()) a.push_back(a[below(a.size())]); break;
        case 5: if (!a.empty()) a.insert(at, a[below(a.size())]); break;
        case 6: a.insert(at, n, Item(v)); break;
        case 7: if (&a != &b) a.insert(at, b.begin(), b.begin() + ptrdiff_t(below(b.size() + 1))); break;
        case 8: a.insert(at, { Item(1), Item(2), Item(3) }); break;
        case 9: if (at != a.end()) put(uint64_t(a.erase(at) - a.begin())); break;
        case 10: a.erase(at, at + ptrdiff_t(below(size_t(a.end() - at) + 1))); break;
        case 11: a = b; break;
        case 12: if (&a != &b) { a = std::move(b); b.clear(); } break;
        case 13: a.resize(below(30)); break;
        case 14: a.resize(below(30), Item(v)); break;
        case 15: std::swap(a, b); break;
        case 16: a.assign(n, Item(v)); break;
        case 17: a.reserve(below(60)); break;
        case 18: a.shrink_to_fit(); break;
        case 19: std::erase_if(a, [&](const Item &i) { return i.v % 3 == v % 3; }); break;
        case 20: std::stable_sort(a.begin(), a.end(), [](const Item &x, const Item &y) { return x.v % 10 < y.v % 10; }); break;
        case 21: std::sort(a.begin(), a.end(), [](const Item &x, const Item &y) { return x.v < y.v; }); break;
        case 22: a.emplace(at, v); break;
        case 23: if (!a.empty()) a.pop_back(); break;
        }
        if (a.size() > 300) a.erase(a.begin() + 10, a.end());
        put_all(a);
        put(int(a == b)), put(int(a < b));
        if (!a.empty()) put(a.front()), put(a.back()), put(*a.rbegin()), put(a.at(a.size() / 2));
        plain.insert(plain.begin() + ptrdiff_t(below(plain.size() + 1)), { v, int(n) });
        if (plain.size() > 200) plain.erase(plain.begin() + 5, plain.end() - 5);
        if (step % 50 == 0) put_all(plain);
        if (step % 4000 == 0) put(Item::live), line(step);
    }
    std::vector<bool> flags(10, true);
    flags[3] = false, flags.push_back(false);
    for (size_t i = 0; i < flags.size(); i++) put(int(bool(flags[i])));
    std::vector<std::unique_ptr<int>> owners;
    for (int i = 0; i < 100; i++) owners.insert(owners.begin() + ptrdiff_t(below(owners.size() + 1)), std::make_unique<int>(i));
    std::sort(owners.begin(), owners.end(), [](const auto &x, const auto &y) { return *x > *y; });
    for (auto &p : owners) put(*p);
    std::vector from(plain.begin(), plain.end());
    put(int(from == plain)), put(int((from <=> plain) == 0));
    from[from.size() / 2]++;
    put(int(from > plain));
    line(-1);
}

template <class M> static void test_map(const char *name, bool multi)
{
    section = name;
    M pool[3];
    for (int step = 0; step < 60000; step++) {
        M &a = pool[below(3)], &b = pool[below(3)];
        int k = int(below(step % 20000 < 10000 ? 300 : 40));
        switch (below(16)) {
        case 0: case 1: case 2: case 3: a.insert({ k, Item(step) }); break;
        case 4: a.emplace(k, step); break;
        case 5: case 6: case 7: case 8: put(uint64_t(a.erase(k))); break;
        case 9: if (auto i = a.find(k); i != a.end()) { i = a.erase(i); if (!multi && i != a.end()) put(i->first); } break;
        case 10: if (below(20) == 0) a = b; break;
        case 11: if (below(20) == 0 && &a != &b) { a = std::move(b); b.clear(); } break;
        case 12: if (below(50) == 0) a.clear(); break;
        case 13: a.swap(b); break;
        case 14: if (below(10) == 0) put(uint64_t(std::erase_if(a, [&](const auto &p) { return p.first % 7 == k % 7; }))); break;
        case 15: if (auto i = a.lower_bound(k), j = a.upper_bound(k + 5); i != a.end()) a.erase(i, j); break;
        }
        const M &c = a;
        put(uint64_t(c.size())), put(uint64_t(c.count(k))), put(int(c.contains(k)));
        if (auto i = c.lower_bound(k); i != c.end()) put(i->first), put(i->second.v);
        if (auto i = c.upper_bound(k); i != c.begin()) put((--i)->first);
        if (step % 40 == 0) {
            put_all(c);
            for (auto i = c.rbegin(); i != c.rend(); ++i) put(i->first);
            put(int(a == b)), put(int(a < b));
        }
        if (step % 5000 == 0) put(Item::live), line(step);
    }
}
static void test_associative()
{
    test_map<std::map<int, Item>>("map", false);
    test_map<std::multimap<int, Item>>("multimap", true);
    section = "map2";
    std::map<std::string, int, std::less<>> words{ { "one", 1 }, { "two", 2 }, { "three", 3 }, { "one", 9 } };
    words["four"] += 4;
    words["four"] += 4;
    put(int(words.try_emplace("two", 7).second)), put(int(words.insert_or_assign("two", 8).second)), put(words.at("two"));
    put(int(words.contains("three"sv))), put(words.find("one"sv)->second);
    for (auto &[k, v] : words) put(k), put(v);
    std::map<int, std::unique_ptr<Item>> owners;
    for (int i = 0; i < 50; i++) owners[int(below(20))] = std::make_unique<Item>(i);
    for (auto &[k, v] : owners) put(k), put(v->v);
    std::set<std::string> s{ "b", "a", "c", "a" };
    std::multiset<int, std::greater<int>> ms{ 3, 1, 2, 3, 3 };
    put_all(s), put_all(ms), put(uint64_t(ms.count(3))), put(int(*s.rbegin() == "c"));
    put(uint64_t(std::distance(ms.lower_bound(3), ms.upper_bound(3)))), put(int(s.insert("d").second)), put(int(s.insert("d").second));
    std::map<int, int> sorted;          // a list instead of a tree would take minutes
    for (int i = 0; i < 200000; i++) sorted.emplace_hint(sorted.end(), i, i);
    for (int i = 0; i < 200000; i += 2) sorted.erase(i);
    int64_t total = 0;
    for (auto &p : sorted) total += p.second;
    put(uint64_t(total)), put(Item::live), line(-1);
}

static void test_unordered()
{
    section = "unordered";
    std::unordered_map<std::string, Item> pool[3];
    auto sorted = [](const auto &m) {
        std::vector<std::pair<std::string, int>> v;
        for (auto &p : m) v.push_back({ p.first, p.second.v });
        std::sort(v.begin(), v.end());
        return v;
    };
    for (int step = 0; step < 40000; step++) {
        auto &a = pool[below(3)], &b = pool[below(3)];
        std::string k = std::to_string(below(400));
        switch (below(14)) {
        case 0: case 1: case 2: a.insert({ k, Item(step) }); break;
        case 3: a[k] = Item(step); break;
        case 4: a.emplace(k, step); break;
        case 5: case 6: case 7: put(uint64_t(a.erase(k))); break;
        case 8: if (auto i = a.find(k); i != a.end()) a.erase(i); break;
        case 9: if (below(20) == 0) a = b; break;
        case 10: if (below(20) == 0 && &a != &b) { a = std::move(b); b.clear(); } break;
        case 11: a.swap(b); break;
        case 12: if (below(20) == 0) a.clear(); else if (below(10) == 0) put(uint64_t(std::erase_if(a, [](const auto &p) { return p.second.v % 2; }))); break;
        case 13: a.reserve(below(1000)); break;
        }
        put(uint64_t(a.size())), put(int(a.contains(k)));
        if (auto i = a.find(k); i != a.end()) put(i->second);
        if (step % 100 == 0) put_all(sorted(a)), put(int(a == b)), put(int(a == decltype(a)(a)));
        if (step % 5000 == 0) put(Item::live), line(step);
    }
    std::unordered_set<int> s{ 1, 2, 3, 2 };
    for (int i = 0; i < 100000; i++) s.insert(int(unsigned(i) * 65536u + unsigned(i) / 65536));
    put(uint64_t(s.size())), put(uint64_t(s.count(65536 * 7))), put(uint64_t(s.erase(1))), put(int(s.contains(1)));
    std::unordered_map<const void *, int> pointers;
    pointers[&s] = 5;
    enum class color { red, green };
    std::unordered_map<color, double> names{ { color::red, 1.5 }, { color::green, 2.5 } };
    put(pointers.at(&s)), put(int(names.at(color::green) * 2)), put(uint64_t(names.size()));
    line(-1);
}

struct Base : std::enable_shared_from_this<Base> {
    static inline int destroyed;
    virtual ~Base() { destroyed++; }
    virtual int f() const { return 1; }
};
struct Derived : Base { int f() const override { return 2; } };
static void test_memory()
{
    section = "memory";
    std::vector<std::shared_ptr<Item>> strong(20);
    std::vector<std::weak_ptr<Item>> weak(20);
    for (int step = 0; step < 30000; step++) {
        auto &a = strong[below(20)], &b = strong[below(20)];
        auto &w = weak[below(20)];
        switch (below(9)) {
        case 0: a = std::make_shared<Item>(step); break;
        case 1: a.reset(new Item(step)); break;
        case 2: a = b; break;
        case 3: a = std::move(b); b.reset(); break;
        case 4: w = a; break;
        case 5: a = w.lock(); break;
        case 6: a.reset(); break;
        case 7: w.reset(); break;
        case 8: a = std::make_unique<Item>(step); break;
        }
        put(int(a.use_count())), put(int(w.expired())), put(int(w.use_count())), put(a ? a->v : -5), put(Item::live);
        if (step % 5000 == 0) line(step);
    }
    strong.clear(), weak.clear();
    put(Item::live);
    {
        std::shared_ptr<Base> p = std::make_shared<Derived>(), q = p->shared_from_this();
        std::shared_ptr<const Base> c = q;
        put(p->f()), put(int(p.use_count())), put(int(std::static_pointer_cast<Derived>(p)->f()));
        std::unique_ptr<Base> u = std::make_unique<Derived>();
        put(u->f());
        Base *raw = u.release();
        u.reset(raw);
        std::shared_ptr<Base> s(new Derived, [](Base *b) { put(77); delete b; });
        std::unique_ptr<FILE, int (*)(FILE *)> f(fopen("/dev/null", "r"), fclose);
        std::unique_ptr<int[]> array = std::make_unique<int[]>(5);
        array[4] = 3;
        put(int(bool(f))), put(array[0] + array[4]);
        std::shared_ptr<int> alias(s, &array[4]);
        put(*alias), put(int(s.use_count()));
    }
    put(Base::destroyed);
    line(-1);
}

static int twice(int x) { return 2 * x; }
struct Counter { int n = 0; int add(int k) { return n += k; } };
static void test_function()
{
    section = "function";
    std::vector<std::function<int(int)>> pool(10);
    int outside = 3;
    for (int step = 0; step < 20000; step++) {
        auto &a = pool[below(10)], &b = pool[below(10)];
        Item big(step & 255);
        switch (below(8)) {
        case 0: a = twice; break;
        case 1: a = [step](int x) { return x + step; }; break;
        case 2: a = [big, step](int x) { big.check(); return big.v * x + step; }; break;
        case 3: a = b; break;
        case 4: a = std::move(b); b = nullptr; break;
        case 5: std::swap(a, b); break;
        case 6: a = [&outside](int x) { return outside += x & 7; }; break;
        case 7: { auto p = std::make_shared<Item>(step); a = [p, n = 0](int x) mutable { return p->v + x + n++; }; break; }
        }
        put(int(bool(a))), put(a ? a(step) : -1);
        if (step % 4000 == 0) put(Item::live), line(step);
    }
    pool.clear();
    Counter c;
    std::function<int(Counter &, int)> member = &Counter::add;
    std::function<void()> ignore = [] { return 5; };
    std::function<std::unique_ptr<int>(std::unique_ptr<int>)> owner = [](std::unique_ptr<int> p) { ++*p; return p; };
    std::function<int(int)> none = static_cast<int (*)(int)>(nullptr);
    ignore();
    put(member(c, 4) + member(c, 5)), put(*owner(std::make_unique<int>(1))), put(int(none == nullptr));
    put(std::invoke(&Counter::add, &c, 1)), put(std::invoke(&Counter::n, c)), put(std::ref(c).get().n);
    put(Item::live);
    line(-1);
}

static void test_algorithm()
{
    section = "algorithm";
    for (int step = 0; step < 6000; step++) {
        size_t n = below(step % 100 ? 60 : 4000);
        unsigned range = unsigned(below(2) ? 10 : 100000) + 1;
        std::vector<int> v(n), w(below(50)), out;
        for (int &x : v) x = int(rnd() % range);
        for (int &x : w) x = int(rnd() % range);
        if (step % 7 == 0) std::sort(v.begin(), v.end());
        if (step % 11 == 0) std::reverse(v.begin(), v.end());
        int k = int(rnd() % range);
        size_t m = below(n + 1);
        put(uint64_t(std::find(v.begin(), v.end(), k) - v.begin())), put(uint64_t(std::count(v.begin(), v.end(), k)));
        put(int(std::any_of(v.begin(), v.end(), [&](int x) { return x == k; }))), put(int(std::all_of(v.begin(), v.end(), [&](int x) { return x >= 0; })));
        if (n) {
            auto mm = std::minmax_element(v.begin(), v.end());
            put(uint64_t(std::min_element(v.begin(), v.end()) - v.begin())), put(uint64_t(std::max_element(v.begin(), v.end()) - v.begin()));
            put(uint64_t(mm.first - v.begin())), put(uint64_t(mm.second - v.begin()));
        }
        auto a = v;
        put(uint64_t(std::rotate(a.begin(), a.begin() + ptrdiff_t(m), a.end()) - a.begin())), put_all(a);
        a = v, put(uint64_t(std::stable_partition(a.begin(), a.end(), [&](int x) { return x < k; }) - a.begin())), put_all(a);
        a = v, put(uint64_t(std::partition(a.begin(), a.end(), [&](int x) { return x < k; }) - a.begin()));
        a = v, a.erase(std::unique(a.begin(), a.end()), a.end()), put_all(a);
        a = v, a.erase(std::remove(a.begin(), a.end(), k), a.end()), put_all(a);
        a = v, std::replace(a.begin(), a.end(), k, -1), put_all(a);
        a = v, std::partial_sort(a.begin(), a.begin() + ptrdiff_t(m), a.end());
        for (size_t i = 0; i < m; i++) put(a[i]);
        if (m < n) a = v, std::nth_element(a.begin(), a.begin() + ptrdiff_t(m), a.end()), put(a[m]);
        a = v, std::make_heap(a.begin(), a.end()), put(int(std::is_heap(a.begin(), a.end())));
        a.push_back(k), std::push_heap(a.begin(), a.end()), put(a[0]);
        std::pop_heap(a.begin(), a.end()), put(a.back()), a.pop_back(), std::sort_heap(a.begin(), a.end()), put_all(a);
        std::vector<std::pair<int, int>> pairs;
        for (int x : v) pairs.push_back({ x % 10, int(pairs.size()) });
        std::stable_sort(pairs.begin(), pairs.end(), [](auto &x, auto &y) { return x.first < y.first; });
        put_all(pairs);
        std::sort(v.begin(), v.end()), std::sort(w.begin(), w.end()), put_all(v);
        put(int(std::is_sorted(v.begin(), v.end()))), put(int(std::binary_search(v.begin(), v.end(), k)));
        put(uint64_t(std::lower_bound(v.begin(), v.end(), k) - v.begin())), put(uint64_t(std::upper_bound(v.begin(), v.end(), k) - v.begin()));
        std::merge(v.begin(), v.end(), w.begin(), w.end(), std::back_inserter(out)), put_all(out), out.clear();
        std::set_union(v.begin(), v.end(), w.begin(), w.end(), std::back_inserter(out)), put_all(out), out.clear();
        std::set_intersection(v.begin(), v.end(), w.begin(), w.end(), std::back_inserter(out)), put_all(out), out.clear();
        std::set_difference(v.begin(), v.end(), w.begin(), w.end(), std::back_inserter(out)), put_all(out), out.clear();
        put(int(std::includes(v.begin(), v.end(), w.begin(), w.end()))), put(int(std::lexicographical_compare(v.begin(), v.end(), w.begin(), w.end())));
        std::transform(v.begin(), v.end(), std::back_inserter(out), [](int x) { return x / 2; }), put_all(out);
        put(std::accumulate(w.begin(), w.end(), 0)), put(uint64_t(std::search(v.begin(), v.end(), w.begin(), w.begin() + ptrdiff_t(w.size() / 20)) - v.begin()));
        if (step % 500 == 0) line(step);
    }
    // Inputs that make a plain quick sort quadratic.
    std::vector<int> hard(200000);
    for (int kind = 0; kind < 4; kind++) {
        for (size_t i = 0; i < hard.size(); i++)
            hard[i] = kind == 0 ? 0 : kind == 1 ? int(i) : kind == 2 ? int(i < hard.size() / 2 ? i : hard.size() - i) : int(i % 2 ? i : hard.size() - i);
        std::sort(hard.begin(), hard.end());
        put(int(std::is_sorted(hard.begin(), hard.end())));
    }
    std::vector<int> p{ 1, 2, 2, 3 };
    do put_all(p); while (std::next_permutation(p.begin(), p.end()));
    put_all(p);
    put(std::min({ 3, 1, 2 }) + std::max(4, 5) + std::clamp(9, 1, 7) + std::gcd(12, 18) + std::lcm(4, 6));
    put(std::minmax(4, 2).first);
    line(-1);
}

struct Tag {};
static void test_small()
{
    section = "small";
    std::optional<Item> a, b = Item(5);
    std::optional<std::string> s = "text";
    std::optional<int> i = 3, none;
    for (int step = 0; step < 2000; step++) {
        switch (below(7)) {
        case 0: a = b; break;
        case 1: b = Item(step); break;
        case 2: a.reset(); break;
        case 3: a.emplace(step); break;
        case 4: std::swap(a, b); break;
        case 5: b = std::nullopt; break;
        case 6: a = std::move(b); b.reset(); break;
        }
        put(int(a.has_value())), put(a ? a->v : -1), put(int(a == b)), put(b.value_or(Item(1)));
    }
    a.reset(), b.reset();
    put(Item::live), put(*s), put(int(i > none)), put(int(i == 3)), put(int(none == std::nullopt)), put(none.value_or(8)), put(int(i != none));

    std::array<int, 4> x{ 4, 3, 2, 1 }, y = x;
    std::sort(y.begin(), y.end());
    auto [p, q, r, t] = y;
    put(p * 1000 + q * 100 + r * 10 + t), put(int(x > y)), put(int(x == y)), put(std::get<1>(x));
    std::span<int> all = x;
    std::span<const int> tail = all.subspan(1, 2);
    std::vector<int> vec{ 1, 2, 3 };
    auto total = [](std::span<const int> v) { int n = 0; for (int e : v) n += e; return n; };
    put(total(tail)), put(total(vec)), put(total(x)), put(uint64_t(all.size_bytes())), put(tail.back());

    std::pair<std::string, int> one{ "a", 2 }, two = std::make_pair("a"s, 3);
    put(int(one < two)), put(int(one == two)), std::swap(one, two), put(one.second);
    auto &[first, second] = one;
    second += 5, put(first), put(one.second), put(std::exchange(second, 1));
    put(int((1 <=> 2) < 0)), put(int((1.0 <=> NAN) == std::partial_ordering::unordered));

    std::atomic<int> n{ 5 };
    std::atomic<uint64_t> wide{ 1ull << 40 };
    std::atomic<const char *> ptr{ "abc" };
    int expected = 4;
    put(int(n.compare_exchange_strong(expected, 9))), put(expected), put(n.fetch_add(3)), put(++n), put(n |= 32), put(n.exchange(1));
    put(uint64_t(wide += 5)), put(uint64_t(*++ptr));
    std::atomic_flag flag;
    put(int(flag.test_and_set())), put(int(flag.test_and_set()));

#define LIMITS(T) put(uint64_t(std::numeric_limits<T>::max())), put(uint64_t(std::numeric_limits<T>::min())),  \
    put(uint64_t(std::numeric_limits<T>::lowest())), put(std::numeric_limits<T>::digits), put(std::numeric_limits<T>::digits10), \
    put(int(std::numeric_limits<T>::is_signed))
    LIMITS(char), LIMITS(signed char), LIMITS(bool), LIMITS(short), LIMITS(unsigned short), LIMITS(int), LIMITS(unsigned);
    put(int(std::numeric_limits<long>::min() == LONG_MIN && std::numeric_limits<unsigned long>::max() == ULONG_MAX));
    LIMITS(long long), LIMITS(unsigned long long);
    char buf[200];
#define FLOATS(T) snprintf(buf, sizeof(buf), "%.20Lg %.20Lg %.20Lg %Lg %d %d %d %d %d", (long double)std::numeric_limits<T>::max(),    \
    (long double)std::numeric_limits<T>::min(), (long double)std::numeric_limits<T>::epsilon(), (long double)std::numeric_limits<T>::infinity(), \
    std::numeric_limits<T>::digits, std::numeric_limits<T>::max_digits10, std::numeric_limits<T>::min_exponent,           \
    std::numeric_limits<T>::max_exponent10, std::numeric_limits<T>::has_infinity); put(buf)
    FLOATS(float); FLOATS(double); FLOATS(long double);
    line(-1);
}

// Overloads of <cmath> and <cstdlib>, seen in the type of the result.
template <class T, class U> static void same(U v)
{
    static_assert(std::is_same_v<T, U>);
    char buf[80];
    snprintf(buf, sizeof(buf), "%.12Lg", (long double)v);
    put(buf);
}
static void test_math()
{
    section = "math";
    same<float>(std::sqrt(2.0f)), same<double>(std::sqrt(2)), same<long double>(std::sqrt(2.0L)), same<double>(std::sqrt(2.0));
    same<float>(std::abs(-1.5f)), same<double>(std::abs(-1.5)), same<int>(std::abs(-3)), same<long>(std::abs(-3l)), same<long long>(std::abs(-3ll));
    same<double>(std::pow(2.0f, 3)), same<float>(std::pow(2.0f, 3.0f)), same<double>(std::pow(2, 10)), same<double>(std::atan2(1.0, 2));
    same<float>(std::fmod(7.5f, 2.0f)), same<double>(std::fmod(7.5, 2)), same<float>(std::floor(-1.5f)), same<double>(std::floor(3));
    same<long>(std::lround(2.5f)), same<long long>(std::llround(-2.5)), same<float>(std::round(2.5f)), same<double>(std::hypot(3.0, 4.0));
    same<float>(std::fmax(1.0f, 2.0f)), same<double>(std::fmin(1.0, 2.0f)), same<double>(std::exp(1.0)), same<double>(std::log10(1000.0));
    same<float>(abs(-2.5f)), same<double>(abs(-2.5)), same<double>(fabs(-2.5)), same<double>(floor(2.5)), same<int>(abs(-2));
    int e;
    float whole;
    same<float>(std::frexp(10.0f, &e)), put(e), same<float>(std::modf(2.75f, &whole)), same<float>(whole), same<float>(std::ldexp(1.0f, 4));
    for (double v : { 0.0, -0.0, 1.0, double(NAN), double(INFINITY), 1e-310 })
        put(int(std::isnan(v)) | int(std::isinf(v)) << 1 | int(std::isfinite(v)) << 2 | int(std::isnormal(v)) << 3 | int(std::signbit(v)) << 4);
    put(int(std::isfinite(3))), put(int(std::isnan(float(NAN)))), put(int(std::isless(1.0f, 2.0)));
    line(-1);
}

template <class T, class = void> struct has_size : std::false_type {};
template <class T> struct has_size<T, std::void_t<decltype(std::declval<T>().size())>> : std::true_type {};
static_assert(has_size<std::string>::value && !has_size<int>::value);
static_assert(std::is_same_v<std::decay_t<const int (&)[3]>, const int *> && std::is_same_v<std::common_type_t<int, double>, double>);
static_assert(std::is_same_v<std::remove_cvref_t<const Item &>, Item> && std::is_same_v<std::make_unsigned_t<int>, unsigned>);
static_assert(std::is_base_of_v<Base, Derived> && std::is_convertible_v<Derived *, Base *> && !std::is_convertible_v<Base *, Derived *>);
static_assert(std::is_invocable_r_v<int, decltype(twice), int> && !std::is_invocable_v<decltype(twice), Tag>);
static_assert(std::is_same_v<std::invoke_result_t<decltype(&Counter::add), Counter &, int>, int>);
static_assert(std::is_same_v<std::conditional_t<true, int, char>, int> && std::is_enum_v<std::memory_order> && std::is_class_v<Item>);
static_assert(!std::is_copy_constructible_v<std::unique_ptr<int>> && std::is_nothrow_move_constructible_v<std::vector<Item>>);
static_assert(!std::is_convertible_v<const char *, std::unique_ptr<char>> && std::is_constructible_v<std::string, std::string_view>);
static_assert(!std::is_convertible_v<std::string_view, std::string> && std::is_convertible_v<std::string, std::string_view>);
static_assert(std::integral<char> && !std::integral<float> && std::same_as<int, int> && std::string_view("abc").find('c') == 2);
static_assert("abcabc"sv.rfind("abc") == 3 && "abc"sv < "abd"sv && std::max(3, 4) == 4 && std::is_same_v<std::string::value_type, char>);
static_assert(std::is_same_v<std::iterator_traits<std::vector<int>::iterator>::value_type, int>);

static std::atomic<int> made;
struct Slow { Slow() { struct timespec t = { 0, 20000000 }; nanosleep(&t, nullptr); made++; } };
static void test_runtime()
{
    section = "runtime";
    auto run = [](void *) -> void * { static Slow once; return nullptr; };
#ifdef __cpp_threadsafe_init
    pthread_t t[4];
#else
    pthread_t t[1];                     // the flags of MiniOS programs
#endif
    for (auto &x : t) pthread_create(&x, nullptr, run, nullptr);
    for (auto &x : t) pthread_join(x, nullptr);
    put(made.load());
    struct alignas(64) Wide { char c[64]; };
    auto wide = std::make_unique<Wide>();
    std::vector<Wide> many(3);
    put(int(uintptr_t(wide.get()) % 64)), put(int(uintptr_t(many.data()) % 64));
    volatile size_t huge = size_t(-1) / 8 * 7;     // must fail without ending the program
    char *p = new (std::nothrow) char[100];
    put(int(p != nullptr)), delete[] p;
    put(int(::operator new(huge, std::nothrow) == nullptr));
    line(-1);
}
static struct AtExit { ~AtExit() { printf("static destructor %d\n", Item::live); } } at_exit;

int main()
{
    test_string();
    test_vector();
    test_associative();
    test_unordered();
    test_memory();
    test_function();
    test_algorithm();
    test_small();
    test_math();
    test_runtime();
    return 0;
}
