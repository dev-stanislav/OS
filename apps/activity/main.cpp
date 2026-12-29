#include <minikit/minikit.h>
#include <minios.h>
#include <signal.h>
#include <unistd.h>
#include <cerrno>
#include <cstdlib>

namespace
{
using namespace mk;
using std::string;
using std::vector;

struct Row {
    si_proc p;
    float load;
};

bool same(const si_proc& a, const si_proc& b)
{
    return a.pid == b.pid && a.start_ns == b.start_ns;
}

bool canEnd(const si_proc& p)
{
    return p.pid > 1 && p.pid != getpid() && p.uid == getuid() && p.uid && p.state != 'Z' &&
           string(p.name) != "luma" && string(p.name) != "loginwindow" && string(p.name) != "windowserver";
}

string state(char s)
{
    switch (s) {
    case 'R': return "Працює";
    case 'S': return "Очікує";
    case 'D': return "Ввід/вивід";
    case 'T': return "Зупинено";
    case 'Z': return "Завершено";
    default: return string(1, s);
    }
}

float ratio(uint64_t part, uint64_t total)
{
    return total ? std::min(1.f, float(part) / float(total)) : 0.f;
}

void remember(vector<float>& values, float next)
{
    if (values.size() == 60) values.erase(values.begin());
    values.push_back(next);
}

class Activity final : public View
{
    Window* host;
    TableView* list;
    TextField* search;
    Button *endButton, *detailButton, *pauseButton;
    vector<Row> all, shown;
    vector<float> cpuGraph, ramGraph;
    si_system system{};
    si_cpu cpu{};
    si_memory memory{};
    int timer = 0;
    bool paused = false, failed = false;
    string query;

    si_proc current() const
    {
        int n = list->current();
        return list->selected().count(n) && n >= 0 && n < int(shown.size()) ? shown[n].p : si_proc{};
    }
    void selection()
    {
        auto p = current();
        endButton->setEnabled(canEnd(p));
        detailButton->setEnabled(p.pid > 0);
    }
    void rebuild()
    {
        si_proc previous = current();
        bool keep = !list->selected().empty();
        shown.clear();
        for (auto& row : all)
            if (query.empty() || base::matches(row.p.name, query) || base::matches(std::to_string(row.p.pid), query))
                shown.push_back(row);
        int col = list->sortColumn();
        bool asc = list->sortAscending();
        std::stable_sort(shown.begin(), shown.end(), [=](const Row& x, const Row& y) {
            auto& a = asc ? x : y;
            auto& b = asc ? y : x;
            if (col == 0) {
                int result = base::naturalCompare(a.p.name, b.p.name);
                if (result) return result < 0;
            }
            if (col == 2 && a.load != b.load) return a.load < b.load;
            if (col == 3 && a.p.rss != b.p.rss) return a.p.rss < b.p.rss;
            if (col == 4 && a.p.threads != b.p.threads) return a.p.threads < b.p.threads;
            if (col == 5 && a.p.state != b.p.state) return a.p.state < b.p.state;
            return a.p.pid < b.p.pid;
        });
        list->reload();
        int row = -1;
        for (int i = 0; i < int(shown.size()); i++)
            if (keep && same(previous, shown[i].p)) row = i;
        if (list->current() != row || (row >= 0 && !list->selected().count(row))) {
            if (row >= 0)
                list->select(row);
            else
                list->clearSelection();
        }
        selection();
        invalidate();
    }
    void sample()
    {
        si_system s{};
        si_cpu c{};
        si_memory m{};
        failed = true;
        if (minios_sysinfo(SYSINFO_SYSTEM, &s, sizeof(s), 0) < ssize_t(sizeof(s)) ||
            minios_sysinfo(SYSINFO_CPU, &c, sizeof(c), 0) < ssize_t(sizeof(c)) ||
            minios_sysinfo(SYSINFO_MEMORY, &m, sizeof(m), 0) < ssize_t(sizeof(m))) {
            invalidate();
            return;
        }
        size_t count = 0;
        auto* ps = static_cast<si_proc*>(minios_sysinfo_list(SYSINFO_PROCS, sizeof(si_proc), 0, &count));
        if (!ps) {
            invalidate();
            return;
        }
        uint64_t interval = s.uptime_ns - system.uptime_ns;
        std::map<int, si_proc> old;
        for (auto& row : all)
            old[row.p.pid] = row.p;
        all.clear();
        for (size_t i = 0; i < count; i++) {
            auto& p = ps[i];
            auto it = old.find(p.pid);
            uint64_t used = p.user_ns + p.system_ns, delta = interval;
            if (it != old.end() && same(it->second, p)) {
                uint64_t last = it->second.user_ns + it->second.system_ns;
                used = used >= last ? used - last : 0;
            } else if (!system.uptime_ns)
                delta = s.uptime_ns > p.start_ns ? s.uptime_ns - p.start_ns : 0;
            all.push_back({p, ratio(used, delta)});
        }
        free(ps);
        uint64_t busy = (c.user_ns - cpu.user_ns) + (c.system_ns - cpu.system_ns) + (c.irq_ns - cpu.irq_ns);
        remember(cpuGraph, ratio(busy, busy + c.idle_ns - cpu.idle_ns));
        remember(ramGraph, ratio(m.total - std::min(m.total, m.free + m.cache), m.total));
        memory = m;
        cpu = c;
        system = s;
        failed = false;
        rebuild();
    }
    void details(si_proc p)
    {
        if (!p.pid) return;
        string info = base::format("PID %d    •    Батьківський процес %d    •    UID %u\n", p.pid, p.ppid, p.uid);
        info += base::format("Потоків %u    •    Дескрипторів %u\n", unsigned(p.threads), p.fds);
        info += "Фізична пам’ять   " + base::humanSize(p.rss) + "\nВіртуальна   " + base::humanSize(p.vsize);
        info += "\nПрочитано   " + base::humanSize(p.read_bytes) + "\nЗаписано   " + base::humanSize(p.write_bytes);
        showAlert(host, {.title = p.name, .message = info, .buttons = {"Закрити"}}, [](int, bool) {});
    }
    void terminate(si_proc p, bool force)
    {
        if (!canEnd(p)) return;
        showAlert(host, {.title = string(force ? "Примусово завершити " : "Завершити ") + p.name + "?",
                         .message = "Незбережені зміни може бути втрачено. PID " + std::to_string(p.pid),
                         .buttons = {"Скасувати", "Завершити"}, .cancel = 0, .destructive = true},
                  [this, p, force](int answer, bool) {
                      if (answer != 1) return;
                      // A confirmation may remain open past process exit or PID reuse.
                      sample();
                      if (!failed)
                          for (auto& r : all)
                              if (same(r.p, p) && canEnd(r.p)) {
                                  if (kill(p.pid, force ? SIGKILL : SIGTERM))
                                      showError(host, "Не вдалося завершити", base::errorText(errno));
                                  return;
                              }
                      showError(host, "Процес недоступний", "Оновіть список процесів.");
                  });
    }
    void pause()
    {
        paused = !paused;
        pauseButton->setTitle(paused ? "Продовжити" : "Призупинити");
        if (!paused) sample();
        invalidate();
    }
    void chart(Painter& p, Rect r, const string& name, const vector<float>& graph, Color color)
    {
        auto& t = theme();
        p.fill(r, 14, t.card);
        p.stroke(r, 14, 1, t.separator);
        p.text(name, {r.x + 15, r.y + 8, r.w - 26, 20}, t.bodyStrong, t.textSecondary);
        if (graph.empty()) return;
        p.text(base::format("%.0f%%", 100. * graph.back()), {r.x + 14, r.y + 29, 92, 37}, {25, Weight::Bold}, color);
        Rect plot = {r.x + 106, r.y + 32, r.w - 123, 30};
        p.hline(plot.x, plot.bottom(), plot.w, t.separator);
        auto point = [&](int i) {
            return Point{plot.right() - (int(graph.size()) - 1 - i) * plot.w / 59, plot.bottom() - graph[i] * plot.h};
        };
        for (int i = 1; i < int(graph.size()); i++)
            p.line(point(i - 1), point(i), 1.8f, color);
        p.circle(point(int(graph.size()) - 1), 2.6f, color);
    }

public:
    explicit Activity(Window* w) : host(w)
    {
        search = w->toolbarRight()->add<TextField>("", "Назва або PID");
        search->layout.width = 168;
        search->toolbar = search->clearButton = true;
        search->icon = "symbols/search";
        search->onChange = [this](const string& s) { query = s; rebuild(); };
        pauseButton = add<Button>("Призупинити", [this] { pause(); });
        detailButton = add<Button>("Відомості", [this] { details(current()); });
        endButton = add<Button>("Завершити…", [this] { terminate(current(), false); }, ButtonStyle::Danger);
        list = add<TableView>();
        list->setColumns({{"Процес", 160, 98, TextAlign::Left, true, true},
                          {"PID", 62, 52, TextAlign::Right}, {"ЦП", 74, 54, TextAlign::Right},
                          {"Пам’ять", 104, 78, TextAlign::Right}, {"Потоки", 85, 64, TextAlign::Right},
                          {"Стан", 116, 82}});
        list->setSort(3, false);
        list->count = [this] { return int(shown.size()); };
        list->text = [this](int i, int col) -> string {
            auto& row = shown[i];
            auto& p = row.p;
            switch (col) {
            case 0: return p.name;
            case 1: return std::to_string(p.pid);
            case 2: return base::format("%.1f%%", 100. * row.load);
            case 3: return base::humanSize(p.rss);
            case 4: return std::to_string(int(p.threads));
            default: return state(p.state);
            }
        };
        list->onSort = [this](int, bool) { rebuild(); };
        list->onSelect = [this] { selection(); };
        list->onActivate = [this](int i) { details(shown[i].p); };
        list->itemMenu = [this](int i) {
            if (i < 0 || i >= int(shown.size())) return Menu();
            auto p = shown[i].p;
            Menu m({{"Відомості", [this, p] { details(p); }}});
            if (canEnd(p)) {
                m.items.emplace_back("Завершити…", [this, p] { terminate(p, false); });
                m.items.emplace_back("Завершити примусово…", [this, p] { terminate(p, true); });
            }
            return m;
        };
        w->addShortcut("Ctrl+F", [this] { search->focus(); search->selectAll(); });
        w->addShortcut("F5", [this] { sample(); });
        list->onKey = [this](const KeyEvent& e) {
            if (!e.is(KEY_DELETE)) return false;
            terminate(current(), false);
            return true;
        };
        sample();
        timer = startTimer(1000, true, [this] { if (!paused) sample(); });
    }
    ~Activity() override { stopTimer(timer); }
    void arrange() override
    {
        auto b = bounds();
        list->setFrame({0, 103, b.w, b.h - 159});
        pauseButton->setFrame({b.w - 374, b.h - 43, 125, 30});
        detailButton->setFrame({b.w - 239, b.h - 43, 95, 30});
        endButton->setFrame({b.w - 134, b.h - 43, 118, 30});
    }
    void paint(Painter& p) override
    {
        auto b = bounds();
        auto& t = theme();
        float width = (b.w - 42) / 2;
        chart(p, {14, 12, width, 78}, "Процесор", cpuGraph, t.accentText);
        chart(p, {28 + width, 12, width, 78}, "Пам’ять   ·   " + base::humanSize(memory.total), ramGraph,
              t.success);
        p.hline(0, b.h - 56, b.w, t.separator);
        int sec = int(system.uptime_ns / 1000000000);
        string info = base::format("Процесів  %d   ·   Потоків  %u", int(all.size()), cpu.threads);
        p.text(failed ? "Дані недоступні" : info, {16, b.h - 48, b.w - 394, 20}, t.bodyStrong, t.text);
        p.text(paused ? "Оновлення призупинено" : base::format("Час роботи  %d:%02d:%02d", sec / 3600,
                                                              (sec / 60) % 60, sec % 60),
               {16, b.h - 28, b.w - 394, 18}, t.caption, t.textSecondary);
    }
    void paintOver(Painter& p) override
    {
        if (shown.empty() && !failed)
            p.text("Нічого не знайдено", list->frame(), theme().headline, theme().textSecondary, TextAlign::Center);
    }
};
}

int main(int argc, char** argv)
{
    mk::Application app("activity", argc, argv);
    app.onLaunch = [&] {
        auto area = app.workArea();
        auto* w = mk::Window::create({.title = "Диспетчер завдань",
                                      .size = {std::min(802.f, area.w - 42), std::min(571.f, area.h - 42)},
                                      .minSize = {610, 360}, .style = mk::WindowStyle::Unified,
                                      .autosave = "activity"});
        w->setContent<Activity>(w);
        w->show();
    };
    return app.run();
}
