#include "panes.h"
#include <audio/audio.h>
#include <cstdlib>

namespace settings
{
void Pane::account()
{
    auto user = base::currentUser();
    auto* name = add<TextField>(user.fullName, "Ім’я для відображення");
    name->maxLength = 60;
    field("Повне ім’я", name, 230);
    auto save = [this, user, name] {
        auto proposed = base::trim(name->text());
        if (proposed.empty()) {
            error("Вкажіть ім’я.");
            return;
        }
        auto r = base::AdminConnection().request(base::Json::object(
            {{"op", "user_full_name"}, {"name", user.name}, {"full_name", proposed}}));
        if (!r["ok"].asBool())
            error(r["error"].asString());
        else
            showAlert(host, {.title = "Ім’я збережено", .buttons = {"Гаразд"}});
    };
    name->onSubmit = [save](const string&) { save(); };
    field(user.name, add<Button>("Зберегти ім’я", save), 145, user.home, 58);
    section("Зміна пароля");
    auto password = [this](const string& title) {
        auto* fieldView = add<TextField>();
        fieldView->secure = true;
        fieldView->maxLength = 128;
        field(title, fieldView, 230);
        return fieldView;
    };
    auto* old = password("Поточний пароль");
    auto* next = password("Новий пароль");
    auto* repeat = password("Повторіть пароль");
    auto* button = add<Button>("Змінити пароль", nullptr, ButtonStyle::Primary);
    field("Вхід у MiniOS", button, 152);
    auto change = [this, user, old, next, repeat, button] {
        if (next->text().empty() || next->text() != repeat->text()) {
            error("Введіть однаковий новий пароль в обох полях.");
            return;
        }
        auto msg = base::Json::object({{"op", "user_password"}, {"name", user.name},
                                       {"old", old->text()}, {"new", next->text()}});
        old->setText("");
        next->setText("");
        repeat->setText("");
        button->setEnabled(false);
        std::weak_ptr<int> guard = life;
        auto reply = std::make_shared<base::Json>();
        runAsync([reply, msg] { *reply = base::AdminConnection().request(msg); },
                 [this, guard, button, reply] {
                     if (guard.expired()) return;
                     button->setEnabled(true);
                     if (!(*reply)["ok"].asBool())
                         error((*reply)["error"].asString());
                     else
                         showAlert(host, {.title = "Пароль змінено", .buttons = {"Гаразд"}});
                 });
    };
    button->onClick = change;
    repeat->onSubmit = [button](const string&) { button->click(); };
}

void Pane::sound()
{
    auto s = audio::status();
    auto* volume = add<Slider>(0., 100., audio::masterVolume());
    volume->minIcon = "symbols/volume-0";
    volume->maxIcon = "symbols/volume-3";
    volume->step = 1;
    volume->onCommit = [this](double v) { result(audio::setMasterVolume(int(v))); };
    field("Гучність системи", volume, 220);
    auto* mute = add<Switch>(audio::masterMuted());
    mute->onChange = [this, mute](bool muted) {
        if (!audio::setMasterMuted(muted)) {
            mute->setOn(!muted);
            result(false);
        }
    };
    field("Вимкнути звук", mute, 46);
    section("Виведення");
    line("Служба звуку", s.service ? "Працює" : "Недоступна");
    line("Пристрій", s.device ? s.deviceName : s.busy ? "Зайнятий" : "Немає пристрою");
    if (s.rate > 0) line("Частота", std::to_string(s.rate) + " Гц");
    if (!s.apps.empty()) section("Програми");
    for (auto& item : s.apps)
        line(item.app, item.muted ? "Вимкнено" : std::to_string(item.volume) + "%");
}

static string ip(const uint8_t* bytes)
{
    return base::format("%u.%u.%u.%u", unsigned(bytes[0]), unsigned(bytes[1]), unsigned(bytes[2]), unsigned(bytes[3]));
}

void Pane::network()
{
    size_t n = 0;
    auto* list = static_cast<si_netif*>(minios_sysinfo_list(SYSINFO_NETIFS, sizeof(si_netif), 0, &n));
    int total = 0;
    for (size_t i = 0; list && i < n; i++) {
        auto& net = list[i];
        if (net.flags & 1) continue;
        ++total;
        bool connected = net.running && net.up;
        string address = ip(net.ipv4);
        auto copy = add<Button>("Скопіювати IP", [address] { clipboard::setText(address); });
        copy->setEnabled(connected && address != "0.0.0.0");
        field(connected ? "Кабель під’єднано" : "Немає з’єднання", copy, 142,
              string(net.name) + "    ·    " + net.driver, 62);
        line("Адреса IPv4", address + (net.flags & 2 ? "   (DHCP)" : ""));
        line("Маска мережі", ip(net.netmask));
        line("Шлюз", ip(net.gateway));
        line("DNS", ip(net.dns));
        line("Отримано", base::humanSize(net.rx_bytes));
        line("Надіслано", base::humanSize(net.tx_bytes));
    }
    free(list);
    if (!total) line("Мережа", "Адаптер не знайдено");
    auto* button = add<Button>("Відкрити Ripple", [this] {
        auto r = base::launchApp("browser", {"https://werte.dev/"});
        if (!r.ok) error(r.error);
    });
    field("Відкрити werte.dev", button, 153);
}

void Pane::systemInfo()
{
    si_system sys{};
    si_memory ram{};
    if (minios_sysinfo(SYSINFO_SYSTEM, &sys, sizeof(sys), 0) >= ssize_t(sizeof(sys))) {
        line("Система", string(sys.os_name) + "  " + sys.version + "   ·   " + sys.arch);
        line("Назва комп’ютера", sys.hostname);
        line("Процесор", sys.cpu_brand[0] ? sys.cpu_brand : sys.cpu_vendor);
    }
    if (minios_sysinfo(SYSINFO_MEMORY, &ram, sizeof(ram), 0) >= ssize_t(sizeof(ram)))
        line("Пам’ять", base::humanSize(ram.total));
    Size screen = Application::get().screenSize();
    line("Роздільна здатність", base::format("%d × %d", int(screen.w), int(screen.h)));
    section("Диски");
    size_t count = 0;
    auto* drives = static_cast<si_mount*>(minios_sysinfo_list(SYSINFO_MOUNTS, sizeof(si_mount), 0, &count));
    for (size_t i = 0; drives && i < count; i++) {
        auto& fs = drives[i];
        string path = fs.target;
        if (path != "/" && !base::startsWith(path, "/Volumes/")) continue;
        if (!fs.blocks)
            line(path, fs.fstype);
        else
            line(path == "/" ? "MiniOS" : path, base::humanSize(fs.blocks_free * fs.block_size) +
                 " вільно з " + base::humanSize(fs.blocks * fs.block_size));
    }
    free(drives);
    field("Диспетчер завдань", add<Button>("Відкрити", [this] {
        auto r = base::launchApp("activity");
        if (!r.ok) error(r.error);
    }), 118, "Ctrl + Shift + Esc", 59);
}
}
