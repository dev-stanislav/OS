#include <minikit/minikit.h>
#include <cerrno>
#include <sys/stat.h>

namespace
{
using namespace mk;
using std::string;

class Editor final : public View
{
    Window* host;
    TextView* text;
    string path, needle, original;
    bool discard = false, question = false;
    string title() const { return path.empty() ? "Без назви" : base::pathName(path); }
    void updated()
    {
        host->setTitle(title());
        host->setModified(text->document().modified());
        invalidate();
    }
    bool load(const string& file)
    {
        if (!base::readFile(file, &original, 4 << 20)) {
            showError(host, "Не вдалося відкрити", base::errorText(errno));
            return false;
        }
        if (original.find('\0') != string::npos || !base::utf8Valid(original)) {
            showError(host, "Це не текстовий файл", "Редактор підтримує файли UTF-8 до 4 МБ.");
            original.clear();
            return false;
        }
        path = file;
        text->setText(original);
        text->document().markSaved();
        text->select(0, 0);
        auto ext = base::pathExtension(path);
        text->lineNumbers = ext != "txt" && ext != "md" && !ext.empty();
        if (text->lineNumbers) text->font = theme().mono.sized(14);
        updated();
        return true;
    }
    void write(const string& file, bool close)
    {
        auto body = text->text();
        if (!base::writeFile(file, body, 0644)) {
            showError(host, "Не вдалося зберегти", base::errorText(errno));
            return;
        }
        path = file;
        original = std::move(body);
        base::addRecent(file);
        text->document().markSaved();
        updated();
        if (close) host->close();
    }
    void save(bool as = false, bool close = false)
    {
        if (as || path.empty()) {
            FileDialogOptions options;
            options.directory = path.empty() ? base::userDir("Documents") : base::pathParent(path);
            options.name = path.empty() ? "Нотатка.txt" : base::pathName(path);
            options.save = true;
            showFileDialog(host, options, [this, close](const std::vector<string>& files) {
                if (!files.empty()) write(files.front(), close);
            });
            return;
        }
        string current;
        if (!base::readFile(path, &current, 4 << 20) || current != original) {
            showAlert(host,
                      {.title = "Файл змінився на диску",
                       .message = "Збережіть документ під іншою назвою або замініть файл.",
                       .buttons = {"Скасувати", "Зберегти як…", "Замінити"},
                       .cancel = 0,
                       .destructive = true},
                      [this, close](int n, bool) {
                          if (n == 1) save(true, close);
                          if (n == 2) write(path, close);
                      });
            return;
        }
        write(path, close);
    }
    bool close()
    {
        if (discard || !text->document().modified()) return true;
        if (question) return false;
        question = true;
        showAlert(host,
                  {.title = "Зберегти зміни?",
                   .message = title(),
                   .buttons = {"Скасувати", "Не зберігати", "Зберегти"},
                   .cancel = 0},
                  [this](int i, bool) {
                      question = false;
                      if (i == 1) {
                          discard = true;
                          host->close();
                      }
                      if (i == 2) save(false, true);
                  });
        return false;
    }
    void spawn(const std::vector<string>& files = {})
    {
        auto result = base::launchApp("editor", files);
        if (!result.ok) showError(host, "Редактор", result.error);
    }
    void choose()
    {
        showFileDialog(host, {.directory = base::userDir("Documents")}, [this](const std::vector<string>& files) {
            if (files.empty()) return;
            if (path.empty() && !text->document().modified())
                load(files.front());
            else
                spawn(files);
        });
    }
    void search()
    {
        askText(host, "Знайти", "Текст", needle, [this](bool ok, const string& value) {
            if (!ok) return;
            needle = value;
            text->setHighlight(needle);
            if (!needle.empty()) text->findNext(needle, {});
            text->focus();
        });
    }

public:
    explicit Editor(Window* w) : host(w)
    {
        text = add<TextView>();
        text->font = {16};
        text->padding = {24, 20};
        text->placeholder = "Почніть писати…";
        text->onChange = [this] { updated(); };
        text->onSelectionChange = [this] { invalidate({0, bounds().h - 28, bounds().w, 28}); };
        host->onClose = [this] { return close(); };
        auto* left = w->toolbarLeft();
        left->add<Button>(Icon("symbols/folder-open"), "Відкрити", [this] { choose(); });
        left->add<Button>(Icon("symbols/save"), "Зберегти", [this] { save(); });
        auto* right = w->toolbarRight();
        right->add<Button>(Icon("symbols/undo"), "Скасувати", [this] { text->undo(); });
        right->add<Button>(Icon("symbols/redo"), "Повторити", [this] { text->redo(); });
        right->add<Button>(Icon("symbols/search"), "Знайти", [this] { search(); });
        Application::get().setMenus(
            {{"Файл", std::vector<MenuItem>{{"Створити", [this] { spawn(); }, "Ctrl+N"},
                                            {"Відкрити…", [this] { choose(); }, "Ctrl+O"},
                                            MenuItem::line(),
                                            {"Зберегти", [this] { save(); }, "Ctrl+S"},
                                            {"Зберегти як…", [this] { save(true); }, "Ctrl+Shift+S"}}},
             {"Редагування", standardEditItems()},
             {"Вигляд", std::vector<MenuItem>{{"Знайти…", [this] { search(); }, "Ctrl+F"},
                                              {"Наступний збіг",
                                               [this] {
                                                   if (!needle.empty()) text->findNext(needle, {});
                                               },
                                               "Ctrl+G"},
                                              MenuItem("Перенесення рядків",
                                                       [this] {
                                                           text->wrap = !text->wrap;
                                                           text->relayout();
                                                           text->invalidate();
                                                       })
                                                  .checkIf([this] { return text->wrap; }),
                                              MenuItem("Номери рядків", [this] {
                                                  text->lineNumbers = !text->lineNumbers;
                                                  text->relayout();
                                                  text->invalidate();
                                              }).checkIf([this] { return text->lineNumbers; })}}});
    }
    void show(const string& file)
    {
        host->show();
        host->setFocus(text);
        if (!file.empty()) load(file);
        updated();
    }
    void arrange() override { text->setFrame(bounds().inset({0, 0, 0, 28})); }
    void paint(Painter& p) override
    {
        Rect b = bounds();
        Rect r{0, b.h - 28, b.w, 28};
        p.hline(0, r.y, b.w, theme().separator);
        auto& doc = text->document();
        int row = doc.lineAt(text->caret());
        p.text("Рядок " + std::to_string(row + 1) + " з " + std::to_string(doc.lineCount()), r.inset({16, 0}),
               theme().caption, theme().textSecondary);
        p.text("UTF-8    •    " + base::humanSize(doc.length()), r.inset({16, 0}), theme().caption,
               theme().textSecondary, TextAlign::Right);
    }
};
}
int main(int argc, char** argv)
{
    Application app("editor", argc, argv);
    auto start = [&app](const std::vector<string>& files) {
        auto area = app.workArea();
        auto* w = Window::create({.title = "Редактор",
                                  .size = {std::min(area.w - 60, 760.f), std::min(area.h - 50, 520.f)},
                                  .minSize = {480, 260},
                                  .style = WindowStyle::Unified,
                                  .autosave = "editor"});
        w->setContent<Editor>(w)->show(files.empty() ? "" : files[0]);
    };
    app.onOpen = start;
    app.onLaunch = [start] { start({}); };
    return app.run();
}
