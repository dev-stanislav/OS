#pragma once

#include <minikit/minikit.h>
#include <minios.h>

namespace settings
{
using namespace mk;
using std::string;
using std::vector;
using Names = vector<string>;

struct Category {
    const char *id, *title, *icon, *hint;
};

inline constexpr Category categories[] = {
    {"appearance", "Оформлення", "palette", "Тема, колір і прозорість вікон"},
    {"desktop", "Робочий стіл", "desktop", "Шпалери, Dock і поведінка вікон"},
    {"input", "Миша й клавіатура", "keyboard", "Вказівник, прокручування та введення"},
    {"sound", "Звук", "volume-3", "Гучність у MiniOS і пристрій виведення"},
    {"network", "Мережа", "globe", "Мережеві адаптери та передавання даних"},
    {"account", "Обліковий запис", "user", "Профіль і пароль поточного користувача"},
    {"system", "Система", "info", "Версія MiniOS, обладнання й диски"},
};
constexpr int count = sizeof(categories) / sizeof(categories[0]);

class Pane final : public View
{
    struct Entry {
        string title, hint;
        View* control;
        float y, h, width;
    };
    vector<Entry> entries;
    float height = 76;
    int page;
    Window* host;
    std::shared_ptr<int> life = std::make_shared<int>(0);
    void error(const string& message);
    void result(bool success);
    void field(string title, View* control, float width, string note = "", float h = 52);
    void line(const string& title, const string& value);
    void section(const string& name);
    void toggle(const string& title, const string& domain, const char* key, bool fallback);
    void options(const string& title, const string& domain, const char* key, const Names& names,
                 const Names& values, const char* fallback);
    void level(const string& title, const string& domain, const char* key, double from, double to,
               double step, double fallback, bool integer = false);
    void appearance();
    void desktop();
    void input();
    void account();
    void sound();
    void network();
    void systemInfo();

public:
    Pane(int index, Window* w);
    Size measure(Size available) override { return {available.w, height + 18}; }
    void arrange() override;
    void paint(Painter& p) override;
};
}
