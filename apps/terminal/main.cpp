// The graphical terminal reuses the kernel console's VT parser. All input,
// line editing, job control and file access belong to the real PTY and shell.
#include <minikit/minikit.h>
#include <pcbridge/link.h>
#include <fcntl.h>
#include <pty.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#include <cmath>
#include <cstdlib>

extern "C" {
#include "../../kernel/drivers/video/vt.h"
}

namespace
{
using namespace mk;
using std::string;
using std::vector;
constexpr Color bg = 0xff141b2b, ink = 0xffe7edf7;
constexpr float margin = 14;

class Terminal final : public View
{
    Window* host;
    struct vt term{};
    vt_callbacks callbacks{};
    vector<unsigned char> memory;
    vector<vector<vt_cell>> lines;
    std::shared_ptr<int> alive = std::make_shared<int>(0);
    pid_t child = -1;
    int fd = -1, reader = 0, writer = 0, timer = 0;
    int first = -1, last = -1, offset = 0;
    float width = 9, height = 20;
    Font font{15, Weight::Regular, true};
    bool command = false, ended = false;
    bool waitingForLayout = false;
    vector<string> arguments;
    string pending;
    void sendInput(std::string_view input)
    {
        if (fd < 0 || pending.size() + input.size() > 65536) return;
        pending += input;
        while (!pending.empty()) {
            ssize_t n = write(fd, pending.data(), pending.size());
            if (n > 0)
                pending.erase(0, size_t(n));
            else if (n < 0 && errno == EINTR)
                continue;
            else if (n < 0 && errno == EAGAIN) {
                if (!writer) writer = watchFd(fd, false, true, [this] { sendInput({}); });
                return;
            } else {
                pending.clear();
                break;
            }
        }
        if (writer) {
            unwatchFd(writer);
            writer = 0;
        }
    }
    void detach()
    {
        if (reader) {
            unwatchFd(reader);
            reader = 0;
        }
        if (writer) {
            unwatchFd(writer);
            writer = 0;
        }
        if (fd >= 0) {
            close(fd);
            fd = -1;
        }
    }
    void receive()
    {
        if (fd < 0) return;
        char buffer[4096];
        // Limit a single dispatch so a noisy program cannot starve the GUI.
        int old = term.cursor.y;
        for (int i = 0; i < 16; i++) {
            auto bytes = read(fd, buffer, sizeof(buffer));
            if (bytes < 0 && errno == EINTR) continue;
            if (bytes < 0 && errno == EAGAIN) break;
            if (bytes <= 0) {
                detach();
                break;
            }
            vt_write(&term, buffer, bytes);
        }
        if (term.alternate) offset = 0;
        if (offset) {
            invalidate();
            return;
        }
        for (int i = 0; i < term.rows; i++)
            if (vt_row_dirty(&term, i) || i == old || i == term.cursor.y) {
                invalidate({0, margin + i * height, bounds().w, height});
                vt_clear_dirty(&term, i);
            }
    }
    void tick()
    {
        int status;
        if (child <= 0 || waitpid(child, &status, WNOHANG) != child) return;
        child = -1;
        receive();
        detach();
        if (!command && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
            host->close();
            return;
        }
        ended = true;
        string msg = WIFEXITED(status)
                         ? base::format("\r\n[Код завершення %d]  Enter — закрити", WEXITSTATUS(status))
                         : "\r\n[Програму зупинено]  Enter — закрити";
        vt_write(&term, msg.data(), msg.size());
        invalidate();
    }
    void scrollBy(int delta)
    {
        if (term.alternate) return;
        first = last = -1;
        offset = std::clamp(offset + delta, 0, int(lines.size()));
        invalidate();
    }
    int cell(Point p) const
    {
        return std::clamp(int((p.y - margin) / height), 0, term.rows - 1) * term.cols +
               std::clamp(int((p.x - margin) / width), 0, term.cols - 1);
    }
    const vt_cell* at(int x, int y) const
    {
        int line = y - offset;
        if (line >= 0) return &vt_line(&term, line)[x];
        int i = int(lines.size()) + line;
        return i >= 0 && x < int(lines[i].size()) ? &lines[i][x] : nullptr;
    }
    bool selected(int x, int y) const
    {
        int i = y * term.cols + x;
        return first >= 0 && last >= 0 && i >= std::min(first, last) && i <= std::max(first, last);
    }
    void copy()
    {
        if (first < 0 || last < 0) return;
        string out;
        int lo = std::min(first, last), hi = std::max(first, last);
        for (int i = lo; i <= hi; i++) {
            if (i != lo && i % term.cols == 0) {
                while (!out.empty() && out.back() == ' ')
                    out.pop_back();
                out += '\n';
            }
            const auto* c = at(i % term.cols, i / term.cols);
            if (!c || (c->attr & VT_WIDE_TAIL)) continue;
            char utf8[4];
            int n = gfx_utf8_encode(c->ch, utf8);
            if (n > 0) out.append(utf8, n);
        }
        if (!out.empty()) clipboard::setText(out);
    }
    void paste()
    {
        auto guard = std::weak_ptr<int>(alive);
        clipboard::getText([this, guard](string s) {
            if (guard.expired() || s.empty()) return;
            if (s.size() > 64000) {
                showError(host, "Термінал", "Завеликий фрагмент для вставлення.");
                return;
            }
            // Pasted text must not inject terminal escape sequences.
            std::erase_if(s, [](unsigned char c) { return c < 32 && c != '\r' && c != '\n' && c != '\t'; });
            if (term.modes & VT_MODE_BRACKETED_PASTE)
                sendInput("\033[200~" + s + "\033[201~");
            else {
                std::replace(s.begin(), s.end(), '\n', ' ');
                std::replace(s.begin(), s.end(), '\r', ' ');
                sendInput(s);
            }
        });
    }
    void reset()
    {
        lines.clear();
        offset = 0;
        first = last = -1;
        sendInput("\014");
        invalidate();
    }
    void resizeGrid()
    {
        width = std::ceil(font.width("M"));
        height = std::ceil(font.lineHeight() + 2);
        int cols = std::clamp(int((bounds().w - 2 * margin) / width), 8, VT_MAX_COLS);
        int rows = std::clamp(int((bounds().h - 2 * margin) / height), 3, VT_MAX_ROWS);
        if (term.cols == cols && term.rows == rows) return;
        vector<unsigned char> next(vt_memory_size(cols, rows));
        if (memory.empty())
            vt_init(&term, next.data(), cols, rows, &callbacks, this);
        else
            vt_resize(&term, next.data(), cols, rows);
        memory.swap(next);
        offset = 0;
        first = last = -1;
        if (fd >= 0) {
            winsize size{uint16_t(rows), uint16_t(cols)};
            ioctl(fd, TIOCSWINSZ, &size);
        }
        invalidate();
    }

public:
    explicit Terminal(Window* w) : host(w)
    {
        focusable = true;
        cursor = Cursor::Text;
        callbacks.reply = [](void* ctx, const char* data, size_t n) {
            static_cast<Terminal*>(ctx)->sendInput(std::string_view(data, n));
        };
        callbacks.title = [](void* ctx, const char* name) {
            static_cast<Terminal*>(ctx)->host->setTitle(*name ? name : "Термінал");
        };
        callbacks.scrolled_out = [](void* ctx, const vt_cell* line, int cols) {
            auto& t = *static_cast<Terminal*>(ctx);
            t.lines.emplace_back(line, line + cols);
            if (t.lines.size() > 1200) t.lines.erase(t.lines.begin(), t.lines.begin() + 160);
            if (t.offset) t.offset = std::min(int(t.lines.size()), t.offset + 1);
        };
        auto resize = [this](float n) {
            font.size = std::clamp(font.size + n, 11.f, 28.f);
            resizeGrid();
        };
        w->addShortcut("Ctrl+=", [resize] { resize(1); });
        w->addShortcut("Ctrl+-", [resize] { resize(-1); });
        Application::get().setMenus(
            {{"Оболонка", vector<MenuItem>{{"Нове вікно", [] { base::launchApp("terminal"); }, "Ctrl+Shift+N"},
                                           {"Очистити екран", [this] { reset(); }, "Ctrl+Shift+K"}}},
             {"Редагування", vector<MenuItem>{{"Скопіювати", [this] { copy(); }, "Ctrl+Shift+C"},
                                              {"Вставити", [this] { paste(); }, "Ctrl+Shift+V"}}}});
    }
    ~Terminal() override
    {
        if (timer) stopTimer(timer);
        if (child > 0) kill(child, SIGHUP);
        detach();
        if (child > 0) waitpid(child, nullptr, WNOHANG);
    }
    void launch(char** commandLine)
    {
        // The content view has no usable grid until MiniKit's first layout.
        // Programs that read their dimensions once must see the real PTY size.
        if (commandLine)
            for (auto** p = commandLine; *p; ++p) arguments.emplace_back(*p);
        waitingForLayout = true;
        arrange();
    }
    void arrange() override
    {
        resizeGrid();
        if (!waitingForLayout || bounds().w <= 2 * margin || bounds().h <= 2 * margin) return;
        waitingForLayout = false;
        vector<char*> args;
        for (auto& arg : arguments) args.push_back(arg.data());
        args.push_back(nullptr);
        winsize ws{uint16_t(term.rows), uint16_t(term.cols)};
        command = !arguments.empty();
        child = forkpty(&fd, nullptr, nullptr, &ws);
        if (!child) {
            setenv("TERM", "xterm-256color", 1);
            if (command)
                execv(args[0], args.data());
            else
                execl("/System/Commands/sh", "sh", "-i", nullptr);
            perror("terminal");
            _exit(127);
        }
        arguments.clear();
        if (child < 0 || fcntl(fd, F_SETFL, O_NONBLOCK) < 0) {
            showError(host, "Не вдалося відкрити термінал", base::errorText(errno));
            return;
        }
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        reader = watchFd(fd, true, false, [this] { receive(); });
        timer = startTimer(200, true, [this] { tick(); });
        host->setFocus(this);
    }
    void paint(Painter& p) override
    {
        p.fill(bounds(), bg);
        for (int y = 0; y < term.rows; y++) {
            float top = margin + y * height;
            if (!p.visible({0, top, bounds().w, height})) continue;
            for (int x = 0; x < term.cols; x++) {
                const vt_cell* cell = at(x, y);
                if (!cell || (cell->attr & VT_WIDE_TAIL)) continue;
                Rect r{margin + x * width, top, width * ((cell->attr & VT_WIDE) ? 2.f : 1.f), height};
                uint32_t fg, back;
                vt_cell_colors(&term, cell, ink & 0xffffff, bg & 0xffffff, &fg, &back);
                fg |= 0xff000000;
                back |= 0xff000000;
                if (selected(x, y)) back = 0xff3469ad, fg = 0xffffffff;
                bool caret = !offset && !ended && (term.modes & VT_MODE_CURSOR_VISIBLE) && x == term.cursor.x &&
                             y == term.cursor.y;
                if (caret && focused()) back = 0xffade2ff, fg = bg;
                if (back != bg) p.fill(r, back);
                if (caret && !focused()) p.stroke(r, 0, 1, 0xffade2ff);
                if (cell->ch != ' ') {
                    char data[4];
                    int n = gfx_utf8_encode(cell->ch, data);
                    if (n > 0)
                        p.textAt(std::string_view(data, n), {r.x, r.y + font.ascent() + 1},
                                 cell->attr & VT_BOLD ? font.with(Weight::Bold) : font, fg);
                }
                if (cell->attr & VT_UNDERLINE) p.hline(r.x, r.bottom() - 2, r.w, fg);
                if (cell->attr & VT_STRIKE) p.hline(r.x, r.center().y, r.w, fg);
            }
        }
        if (offset > 0) {
            float len = std::max(24.f, bounds().h * term.rows / (lines.size() + term.rows));
            float y = (bounds().h - len) * (1.f - float(offset) / lines.size());
            p.fill({bounds().w - 9, y, 6, len}, 3, 0x99ffffff);
        }
    }
    bool scroll(const ScrollEvent& e) override
    {
        if (!term.alternate)
            scrollBy(-int(std::round(e.dy / height)));
        else
            sendInput(e.dy > 0 ? "\033[B" : "\033[A");
        return true;
    }
    bool mouseDown(const MouseEvent& e) override
    {
        if (e.button != 1) return false;
        first = cell(e.pos);
        last = -1;
        invalidate();
        return true;
    }
    void mouseDrag(const MouseEvent& e) override
    {
        if (first >= 0) last = cell(e.pos);
        invalidate();
    }
    bool contextMenuAt(Point p) override
    {
        Menu({{"Скопіювати", [this] { copy(); }, "Ctrl+Shift+C"},
              {"Вставити", [this] { paste(); }, "Ctrl+Shift+V"},
              {"Очистити екран", [this] { reset(); }}})
            .popup(this, p);
        return true;
    }
    bool keyDown(const KeyEvent& e) override
    {
        if (ended && e.code == KEY_ENTER) {
            host->close();
            return true;
        }
        if (e.mods.super || (e.mods.ctrl && e.mods.shift)) return false;
        if (e.is(KEY_PAGEUP, {.shift = true})) {
            scrollBy(term.rows - 1);
            return true;
        }
        if (e.is(KEY_PAGEDOWN, {.shift = true})) {
            scrollBy(1 - term.rows);
            return true;
        }
        string seq;
        if (e.mods.ctrl) {
            if (e.base >= 'a' && e.base <= 'z')
                seq += char(e.base - 'a' + 1);
            else if (e.code == KEY_SPACE)
                seq += '\0';
            else if (e.base >= '[' && e.base <= '_')
                seq += char(e.base & 31);
            else
                return false;
        } else {
            const char* start = term.modes & VT_MODE_APP_CURSOR ? "\033O" : "\033[";
            switch (e.code) {
            case KEY_ENTER:
            case KEY_KPENTER:
                seq = "\r";
                break;
            case KEY_TAB:
                seq = e.mods.shift ? "\033[Z" : "\t";
                break;
            case KEY_BACKSPACE:
                seq = "\177";
                break;
            case KEY_ESC:
                seq = "\033";
                break;
            case KEY_UP:
                seq = string(start) + "A";
                break;
            case KEY_DOWN:
                seq = string(start) + "B";
                break;
            case KEY_RIGHT:
                seq = string(start) + "C";
                break;
            case KEY_LEFT:
                seq = string(start) + "D";
                break;
            case KEY_HOME:
                seq = string(start) + "H";
                break;
            case KEY_END:
                seq = string(start) + "F";
                break;
            case KEY_DELETE:
                seq = "\033[3~";
                break;
            case KEY_INSERT:
                seq = "\033[2~";
                break;
            case KEY_PAGEUP:
                seq = "\033[5~";
                break;
            case KEY_PAGEDOWN:
                seq = "\033[6~";
                break;
            case KEY_F1:
            case KEY_F2:
            case KEY_F3:
            case KEY_F4:
                seq = string("\033O") + char('P' + e.code - KEY_F1);
                break;
            case KEY_F5:
            case KEY_F6:
            case KEY_F7:
            case KEY_F8:
            case KEY_F9:
            case KEY_F10: {
                int numbers[] = {15, 17, 18, 19, 20, 21};
                seq = base::format("\033[%d~", numbers[e.code - KEY_F5]);
                break;
            }
            default:
                if (e.text.empty()) return false;
                seq = e.text;
            }
        }
        if (e.mods.alt) seq = "\033" + seq;
        if (offset || first >= 0) scrollBy(-offset);
        sendInput(seq);
        return true;
    }
};
}
int main(int argc, char** argv)
{
    string arg = argc > 1 ? argv[1] : "";
    bool codex = arg == "--codex" || arg == "--codex-projects";
    Application app(codex ? "codexvm" : "terminal", argc, argv);
    app.onLaunch = [&] {
        auto area = app.workArea();
        auto* w = Window::create({.title = codex ? "Codex CLI" : "Термінал",
                                  .size = {std::min(844.f, area.w - 60), std::min(534.f, area.h - 50)},
                                  .minSize = {360, 180},
                                  .autosave = app.id()});
        auto* terminal = w->setContent<Terminal>(w);
        w->show();
        if (codex) {
            if (!pcbridge::Endpoint(pcbridge::Helper::Codex).port) {
                showError(w, "Codex CLI", "Запустіть Setup Codex.cmd і перезапустіть MiniOS.");
                return;
            }
            char executable[] = "/System/Commands/codex", projects[] = "--projects";
            char* command[] = {executable, arg == "--codex-projects" ? projects : nullptr, nullptr};
            terminal->launch(command);
            return;
        }
        if (base::startsWith(arg, "--cwd=")) {
            if (chdir(arg.substr(6).c_str()) < 0)
                showError(w, "Не вдалося перейти до папки", base::errorText(errno));
        }
        if (base::startsWith(arg, "--command=")) {
            char shell[] = "/System/Commands/sh", option[] = "-c";
            char* command[] = {shell, option, argv[1] + 10, nullptr};
            terminal->launch(command);
        } else
            terminal->launch(argc >= 3 && arg == "--run" ? argv + 2 : nullptr);
    };
    return app.run();
}
