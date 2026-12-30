#include "desktop.h"
#include <pcbridge/apps.h>
#include <pcbridge/link.h>
#include <wincompat/programs.h>
#include <unistd.h>

namespace luma
{
static vector<string> storedPins()
{
    base::Prefs pref("desktop");
    if (pref.has("dock_items")) return pref.getList("dock_items");
#ifdef MINIOS_X11
    return {"files", "codexvm", "telegramvm", "steamvm", "terminal", "editor", "calculator", "settings"};
#else
    return {"files", "browser", "editor", "terminal", "paint", "calculator", "settings"};
#endif
}

vector<string> pinnedApps()
{
    vector<string> out;
    for (auto& id : storedPins())
        if (installedApp(id) && std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
    return out;
}

void pinApp(const string& id, bool pin)
{
    // Temporarily disabling a helper should not unpin its client next time
    // the user edits an unrelated pin.
    auto pins = storedPins();
    std::erase(pins, id);
    if (pin && installedApp(id)) pins.push_back(id);
    if (!base::Prefs("desktop").setList("dock_items", pins))
        message("Dock", "Не вдалося зберегти список програм.");
    else if (ui.loadPins)
        ui.loadPins();
}

void showSettings()
{
    if (installedApp("settings"))
        launch("settings");
    else
        showControls();
}

void runInput(string input)
{
    input = base::trim(input);
    if (input.empty()) return;
    dismissOverlay();
    if (input.size() > 2048 || input.find('\n') != string::npos || input.find('\r') != string::npos) {
        message("Виконати", "Введіть одну команду.");
        return;
    }
    if (base::startsWith(input, "https://") || base::startsWith(input, "http://")) {
        launch("browser", {input});
        return;
    }
    if (input == "~") input = base::homeDir();
    if (base::startsWith(input, "~/")) input = base::pathJoin(base::homeDir(), input.substr(2));
    string file = input.front() == '/' ? input : base::pathJoin(base::homeDir(), input);
    if (access(file.c_str(), F_OK) == 0) {
        open(base::pathNormalize(file));
        return;
    }
    string key = base::lower(input);
    if (base::endsWith(key, ".exe") || base::endsWith(key, ".zip")) {
        string exe = wincompat::resolve(input);
        if (base::exists(exe)) {
            if (base::endsWith(key, ".zip")) base::launchApp("winexe", {exe});
            else open(exe);
            return;
        }
    }
    if (key == "tgweb" || key == "telegram web" || key == "telegramweb") {
        launch("browser", {"https://web.telegram.org/k/"});
        return;
    }
    if (key == "steamweb" || key == "steam store") {
        launch("browser", {"https://store.steampowered.com/"});
        return;
    }
    if (key == "dev" && pcbridge::codexAvailable()) {
        launch("terminal", {"--command=codex --dev"});
        return;
    }
    if (key == "codex --projects" && installedApp("codexvm")) {
        launch("codexvm", {"--projects"});
        return;
    }
    if ((key == "codex" || key == "codex-cli" || key == "кодекс") && installedApp("codexvm")) {
        launch("codexvm");
        return;
    }
    if (int client = pcbridge::find(key); client >= 0) {
        string id = pcbridge::clients[client].id;
        if (!base::endsWith(key, ".exe") && (id == "telegram" || id == "steam") && installedApp(id + "vm")) {
            launch(id + "vm");
            return;
        }
        launch("pcapps", {"--open=" + id});
        return;
    }
    if (key == "wine") {
        if (installedApp("winevm")) launch("winevm");
        else launch("pcapps", {"--linux=wine"});
        return;
    }
    if (key == "pc" || key == "pc apps") {
        launch("pcapps");
        return;
    }
    for (const char* folder : {"Desktop", "Documents", "Downloads", "Pictures", "Music", "Videos"})
        if (key == base::lower(folder)) {
            auto dir = base::userDir(folder);
            if (base::makeDirs(dir)) open(dir);
            else message("Не вдалося відкрити", dir);
            return;
        }
    if (key == "control" || key == "settings") {
        showSettings();
        return;
    }
    if (key == "snip" || key == "snippingtool") {
        takeScreenshot(Shot::Area);
        return;
    }
    if (key == "trash") {
        base::makeDirs(base::trashDir(), 0700);
        open(base::trashDir());
        return;
    }
    static const std::map<string, string> aliases = {
        {"taskmgr", "activity"}, {"cmd", "terminal"}, {"explorer", "files"}, {"notepad", "editor"},
        {"calc", "calculator"}, {"mspaint", "paint"}, {"ripple", "browser"}, {"exe", "winexe"}};
    auto match = aliases.find(key);
    if (match != aliases.end()) key = match->second;
    for (auto& a : ui.installed)
        if (a.id == key || base::lower(a.name) == key) {
            launch(a.id);
            return;
        }
    // Only the explicit Run field can start a shell command. Searching the
    // Start menu or opening a document never passes a string to the shell.
    string name = input.substr(0, input.find(' '));
    if (name.find('/') == string::npos && access(("/System/Commands/" + name).c_str(), X_OK) == 0) {
        launch("terminal", {"--command=" + input});
        return;
    }
    message("Не знайдено", input + "\nПеревірте назву програми або шлях.");
}
}
