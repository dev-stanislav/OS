// The only graphical process that starts a session. Authentication stays in
// authd. Neither the password nor the login window's rights go to the desktop.
#include <cmd.h>
#include <minikit/minikit.h>
#include <minikit/shell.h>
#include <luma/session.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cstdlib>
#include <cstring>

using namespace mk;

namespace
{
struct Rights {
    char login[33]{}, desktop[33]{}, capture[33]{};

    bool load()
    {
        FILE* f = fopen(LUMA_TOKENS, "r");
        if (!f) return false;
        unsigned mask;
        char line[96], value[33];
        while (fgets(line, sizeof(line), f)) {
            if (sscanf(line, "%u %32s", &mask, value) != 2 || strlen(value) != 32) continue;
            if (mask == (LUMA_RIGHT_SHELL | LUMA_RIGHT_LOCK)) strcpy(login, value);
            if (mask == (LUMA_RIGHT_SHELL | LUMA_RIGHT_CAPTURE)) strcpy(desktop, value);
            if (mask == LUMA_RIGHT_CAPTURE) strcpy(capture, value);
        }
        fclose(f);
        return *login && *desktop && *capture;
    }
} rights;

class Login : public View
{
    std::vector<cmd_user> accounts;
    size_t selected = 0;
    Image wallpaper;
    TextField* field;
    std::string error, clock, date;
    pid_t session = -1;
    int channel = -1, timer = 0, pendingPower = -1;
    time_t confirmUntil = 0;
    bool busy = false, locked = true;
    Point pointer{-1, -1};

    Rect language() const { return {bounds().w - 74, 18, 52, 32}; }
    void readAccounts()
    {
        accounts.clear();
        FILE* f = cmd_config_open("passwd");
        if (f) {
            cmd_user u{};
            while (cmd_user_next(f, &u))
                if (u.uid >= 1000 && u.uid < 65534) accounts.push_back(u);
            fclose(f);
        }
        selected = 0;
        if (accounts.empty()) status("Немає доступних облікових записів");
        invalidate();
    }
    Rect fieldRect() const { return bounds().centered({248, 40}).offset(0, bounds().h * .17f); }
    Rect submit() const
    {
        Rect r = fieldRect();
        return {r.right() - 36, r.y + 4, 32, 32};
    }
    Rect account() const
    {
        Rect r = fieldRect();
        return {r.x, r.y - 48, r.w, 40};
    }
    Rect power(int index) const { return {bounds().w / 2 - 110 + index * 114, bounds().h - 82, 106, 69}; }
    void status(const std::string& s)
    {
        error = s;
        invalidate(fieldRect().inset({-135, -40}));
    }
    void setLock(bool on)
    {
        locked = on;
        pendingPower = -1;
        shell::setLocked(on);
        busy = false;
        field->setText("");
        error.clear();
        if (on) {
            window()->setFocus(field);
            updateTime();
            invalidate();
        }
    }
    void updateTime()
    {
        time_t now = time(nullptr);
        std::string next = base::formatTime(now);
        if (clock != next) {
            clock = next;
            date = base::formatDate(now, false);
            invalidate({0, 0, bounds().w, bounds().h * .33f});
        }
    }
    void tick()
    {
        if (locked) {
            updateTime();
            if (pendingPower >= 0 && time(nullptr) > confirmUntil) {
                pendingPower = -1;
                status("");
            }
        }
        if (session <= 0) return;
        char msg;
        while (read(channel, &msg, 1) == 1) {
            if (msg == 'R' && busy) setLock(false);
            if (msg == 'L' && !locked) setLock(true);
        }
        int code;
        if (waitpid(session, &code, WNOHANG) == session) {
            close(channel);
            channel = -1;
            session = -1;
            setLock(true);
            readAccounts();
            if (!WIFEXITED(code) || WEXITSTATUS(code)) status("Не вдалося запустити робочий стіл");
        }
    }
    void start(const cmd_user& user)
    {
        int fd[2];
        if (pipe2(fd, O_CLOEXEC | O_NONBLOCK) < 0) {
            busy = false;
            status("Не вдалося створити сеанс");
            return;
        }
        session = fork();
        if (!session) {
            close(fd[0]);
            char id[24];
            snprintf(id, sizeof(id), "%d", fd[1]);
            if (fcntl(fd[1], F_SETFD, 0) < 0 || !cmd_become(&user, true) || chdir(user.home) ||
                setenv("LUMA_TOKEN", rights.desktop, 1) || setenv("LUMA_CAPTURE_TOKEN", rights.capture, 1) ||
                setenv("LUMA_SESSION_FD", id, 1))
                _exit(126);
            execl("/Applications/luma.miniapp/luma", "luma", nullptr);
            _exit(127);
        }
        close(fd[1]);
        if (session < 0) {
            close(fd[0]);
            busy = false;
            status("Не вдалося створити сеанс");
        } else {
            channel = fd[0];
            status("Завантаження робочого столу…");
        }
    }
    void verify()
    {
        if (busy || !locked || accounts.empty()) return;
        busy = true;
        pendingPower = -1;
        status("Перевірка…");
        // Read the password only after the key event that submitted it unwinds.
        post([this] {
            const auto& user = accounts[selected];
            base::Json query = base::Json::object({{"op", "verify"}, {"user", user.name}});
            query.set("password", field->text());
            field->setText("");
            auto reply = base::AdminConnection().request(query);
            query.wipe();
            if (!reply["ok"].asBool()) {
                busy = false;
                status(reply["code"].asString() == "denied" ? "Неправильний пароль"
                                                            : reply["error"].asString("Служба входу недоступна"));
                window()->setFocus(field);
                return;
            }
            cmd_user fresh{};
            if (!cmd_user_find(user.name, &fresh) || fresh.uid != user.uid) {
                busy = false;
                status("Запис облікового запису змінився.");
            } else if (session > 0)
                setLock(false);
            else
                start(fresh);
        });
    }

public:
    Login()
    {
        clickFocus = false;
        readAccounts();
        shell::subscribe();
        shell::onLayoutChanged = [this] { invalidate(language()); };
        wallpaper = Image::load("/System/Library/Wallpapers/swell.jpg");
        field = add<TextField>("", "Пароль");
        field->plain = field->secure = true;
        field->inlineFocus = false;
        field->maxLength = 128;
        field->font = {15, Weight::Medium};
        field->onSubmit = [this](const std::string&) { verify(); };
        field->onChange = [this](const std::string&) {
            if (!busy && !error.empty()) {
                pendingPower = -1;
                status("");
            }
        };
        if (accounts.empty()) error = "Немає доступних облікових записів";
        updateTime();
        timer = startTimer(200, true, [this] { tick(); });
    }
    ~Login() override
    {
        shell::onLayoutChanged = nullptr;
        stopTimer(timer);
        if (channel >= 0) close(channel);
    }
    void arrange() override { field->setFrame(fieldRect().inset({17, 5, 43, 5})); }
    void paint(Painter& p) override
    {
        Rect b = bounds(), r = fieldRect();
        float cx = b.w / 2, cy = r.y - 96;
        if (wallpaper)
            p.imageFill(wallpaper, b);
        else
            p.fill(b, 0xff254a98);
        p.gradient(b, 0, 0x29021b48, 0x47031555);
        auto layouts = shell::keyboardLayouts();
        int index = shell::keyboardLayout();
        if (layouts.size() > 1 && index >= 0 && index < int(layouts.size())) {
            p.fill(language(), 16, 0x38ffffff);
            p.stroke(language(), 16, 1, 0x77ffffff);
            p.text(layouts[index], language(), theme().bodyStrong, 0xffffffff, TextAlign::Center);
        }
        p.text(date, {0, b.h * .06f, b.w, 32}, {21, Weight::SemiBold}, 0xffffffff, TextAlign::Center);
        p.text(clock, {0, b.h * .06f + 23, b.w, b.h * .17f}, {std::min(b.h * .14f, 118.f), Weight::Bold},
               0xf4ffffff, TextAlign::Center);
        Rect avatar{cx - 43, cy - 43, 86, 86};
        p.shadow(avatar, 43, 14, 5, 0x48071640);
        p.gradient(avatar, 43, 0xff9bf0ff, 0xff3859ef);
        p.save();
        p.clip(avatar, 43);
        p.circle({cx, cy - 9}, 15, 0xfff3faff);
        p.circle({cx, cy + 44}, 32, 0xfff3faff);
        p.restore();
        p.shadow(r, 20, 10, 4, 0x36061f57);
        p.fill(r, 20, theme().dark ? 0xde1a2032 : 0xe9ffffff);
        p.stroke(r, 20, 1, 0xafffffff);
    }
    void paintOver(Painter& p) override
    {
        Rect r = fieldRect(), a = account(), go = submit();
        p.stroke({r.center().x - 43, r.y - 139, 86, 86}, 43, 1.6f, 0xcaffffff);
        if (!accounts.empty()) {
            auto& u = accounts[selected];
            p.text(*u.full_name ? u.full_name : u.name, a, {20, Weight::SemiBold}, 0xffffffff, TextAlign::Center);
            if (accounts.size() > 1 && session < 0)
                p.icon("symbols/chevron-down", {a.right() - 18, a.y + 12, 16, 16}, 0xffffffff);
        }
        p.fill(go, 16, go.contains(pointer) ? 0xff0759dd : 0xff1678f1);
        p.icon("symbols/arrow-right", go.inset(6), 0xffffffff);
        p.text(error, {r.x - 128, r.bottom() + 7, r.w + 256, 26}, {13, Weight::SemiBold}, 0xffffffff,
               TextAlign::Center);
        for (int i = 0; i < 2; i++) {
            Rect box = power(i);
            Rect disk = box.centered({38, 38}).offset(0, -12);
            p.fill(disk, 19, box.contains(pointer) ? 0x63ffffff : 0x32ffffff);
            p.stroke(disk, 19, 1, 0x70ffffff);
            p.icon(i ? "symbols/power" : "symbols/restart", disk.inset(9), 0xffffffff);
            p.text(i ? "Вимкнути" : "Перезапустити", {box.x, box.y + 44, box.w, 21}, {12, Weight::Medium},
                   0xffffffff, TextAlign::Center);
        }
    }
    bool mouseDown(const MouseEvent& e) override
    {
        if (busy || e.button != 1) return false;
        if (language().contains(e.pos) && shell::keyboardLayouts().size() > 1) {
            shell::setKeyboardLayout((shell::keyboardLayout() + 1) % int(shell::keyboardLayouts().size()));
        } else if (submit().contains(e.pos))
            verify();
        else if (session < 0 && accounts.size() > 1 && account().contains(e.pos)) {
            selected = (selected + 1) % accounts.size();
            field->setText("");
            status("");
            invalidate(account());
        } else
            for (int i = 0; i < 2; i++)
                if (power(i).contains(e.pos)) {
                    if (pendingPower != i || time(nullptr) > confirmUntil) {
                        pendingPower = i;
                        confirmUntil = time(nullptr) + 5;
                        status(i ? "Натисніть ще раз, щоб вимкнути" : "Натисніть ще раз, щоб перезапустити");
                        return true;
                    }
                    pendingPower = -1;
                    auto result = base::AdminConnection().request(
                        base::Json::object({{"op", "power"}, {"action", i ? "off" : "restart"}}));
                    if (!result["ok"].asBool()) status(result["error"].asString());
                }
        window()->setFocus(field);
        return true;
    }
    void mouseMove(const MouseEvent& e) override
    {
        for (Rect r : {submit(), power(0), power(1)})
            if (r.contains(pointer) != r.contains(e.pos)) invalidate(r);
        pointer = e.pos;
    }
    Cursor cursorAt(Point pt) override
    {
        return (language().contains(pt) || submit().contains(pt) || power(0).contains(pt) ||
                power(1).contains(pt) || (session < 0 && accounts.size() > 1 && account().contains(pt)))
                   ? Cursor::Hand
                   : Cursor::Arrow;
    }
    TextField* password() const { return field; }
};
}

int main(int argc, char** argv)
{
    if (getuid() != 0 || !rights.load() || setenv("LUMA_TOKEN", rights.login, 1)) return 1;
    Application app("loginwindow", argc, argv);
    unsetenv("LUMA_TOKEN");
    app.onQuit = [] { return false; };
    app.onLaunch = [&] {
        shell::setLocked(true);
        auto screen = app.screenSize();
        auto* w = shell::createSurface(LUMA_KIND_LOCK, {0, 0, screen.w, screen.h}, "Вхід");
        auto* login = w->setContent<Login>();
        w->onClose = [] { return false; };
        w->show();
        w->setFocus(login->password());
    };
    return app.run();
}
