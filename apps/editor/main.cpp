#include <minikit/minikit.h>
#include <cerrno>
#include <ctime>
#include <sys/stat.h>

namespace
{
using namespace mk;
using std::string;

class Editor final : public View
{
    Window* host;
    TextView* text;
    TextField *find, *replacement;
    Button *previous, *next, *once, *all, *done, *exact;
    static constexpr size_t limit = 4 << 20;
    string path, hint, original;
    bool crlf = false, bom = false;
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
        bom = base::startsWith(original, "\xef\xbb\xbf");
        auto content = original.substr(bom ? 3 : 0);
        auto normalized = base::replaceAll(content, "\r\n", "\n");
        crlf = normalized != content && base::replaceAll(normalized, "\n", "\r\n") == content;
        text->setText(crlf ? normalized : content);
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
        if (crlf) body = base::replaceAll(base::replaceAll(body, "\r\n", "\n"), "\n", "\r\n");
        if (bom) body.insert(0, "\xef\xbb\xbf");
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
    int findHeight() const { return !find->visible() ? 0 : replacement->visible() ? 91 : 52; }
    void result(string value)
    {
        hint = std::move(value);
        invalidate({0, bounds().h - 28, bounds().w, 28});
    }
    void hideSearch()
    {
        host->setFocus(text);
        for (auto* field : {find, replacement}) field->setVisible(false);
        for (auto* b : {previous, next, exact, done, once, all}) b->setVisible(false);
        text->setHighlight("");
        result("");
        relayout();
        invalidate();
    }
    void search(bool replace = false)
    {
        auto selected = text->selectedText();
        if (!selected.empty() && selected.size() < 400 && selected.find('\n') == string::npos)
            find->setText(selected);
        find->setVisible(true);
        for (auto* b : {previous, next, exact, done}) b->setVisible(true);
        replacement->setVisible(replace);
        once->setVisible(replace);
        all->setVisible(replace);
        relayout();
        arrange();
        host->setFocus(find);
        find->selectAll();
        text->setHighlight(find->text(), exact->toggled);
        result("");
        invalidate();
    }
    void match(bool backwards)
    {
        if (find->text().empty()) {
            search(replacement->visible());
            return;
        }
        bool ok = text->findNext(find->text(), {.matchCase = exact->toggled, .backwards = backwards});
        result(ok ? "" : "Збігів немає");
    }
    void replace(bool every)
    {
        auto needle = find->text(), value = replacement->text();
        if (needle.empty()) {
            host->setFocus(find);
            return;
        }
        TextDocument::FindOptions options{.matchCase = exact->toggled, .wrap = false};
        if (every) {
            int n = text->replaceAll(needle, value, options, limit);
            if (n < 0) {
                showError(host, "Заміну скасовано", "Результат перевищує 4 МБ. Змініть текст заміни.");
                return;
            }
            result(n ? "Замінено " + std::to_string(n) : "Збігів немає");
            return;
        }
        auto first = text->selectionStart();
        if (text->selectionEnd() != first && text->document().find(needle, first, options) == first &&
            base::utf8Length(text->selectedText()) == base::utf8Length(needle)) {
            text->insert(value);
            match(false);
            result("Замінено 1");
        } else match(false);
    }
    void goTo()
    {
        auto& doc = text->document();
        askText(host, "Перейти до рядка", "Номер від 1 до " + std::to_string(doc.lineCount()),
                std::to_string(doc.lineAt(text->caret()) + 1), [this](bool ok, const string& value) {
                    if (!ok) return;
                    int64_t number;
                    if (!base::parseInt(base::trim(value), &number) || number <= 0 || number > text->document().lineCount()) {
                        showError(host, "Немає такого рядка", "Вкажіть номер рядка в межах документа.");
                        return;
                    }
                    auto pos = text->document().lineStart(int(number - 1));
                    hideSearch();
                    text->select(pos, pos);
                    text->scrollToLine(int(number - 1));
                });
    }
    void timestamp()
    {
        time_t now = time(nullptr);
        tm t{};
        localtime_r(&now, &t);
        text->insert(base::format("%02d:%02d %02d.%02d.%04d", t.tm_hour, t.tm_min, t.tm_mday, t.tm_mon + 1,
                                  t.tm_year + 1900));
        host->setFocus(text);
    }
    void scale(int step)
    {
        text->font.size = step ? std::clamp(text->font.size + step * 2, 9.f, 48.f) : (text->font.mono ? 14 : 16);
        text->relayout();
        text->invalidate();
        result("Шрифт " + std::to_string(int(text->font.size)) + " px");
    }

    void addSearch()
    {
        find = add<TextField>("", "Знайти");
        replacement = add<TextField>("", "Замінити на");
        find->clearButton = replacement->clearButton = true;
        find->maxLength = replacement->maxLength = 1024;
        find->icon = Icon("symbols/search");
        replacement->icon = Icon("symbols/replace");
        previous = add<Button>(Icon("symbols/chevron-up"), "Попередній збіг", [this] { match(true); });
        next = add<Button>(Icon("symbols/chevron-down"), "Наступний збіг", [this] { match(false); });
        exact = add<Button>("Аа", [this] {
            exact->toggled = !exact->toggled;
            exact->invalidate();
            text->setHighlight(find->text(), exact->toggled);
            result(exact->toggled ? "З урахуванням регістру" : "Без урахування регістру");
        });
        exact->tooltip = "Враховувати регістр";
        once = add<Button>("Замінити", [this] { replace(false); });
        all = add<Button>("Замінити все", [this] { replace(true); }, ButtonStyle::Primary);
        done = add<Button>(Icon("symbols/close"), "Закрити", [this] { hideSearch(); });
        find->onChange = [this](const string& value) {
            text->setHighlight(value, exact->toggled);
            result("");
        };
        find->onSubmit = [this](const string&) { match(false); };
        find->onKey = [this](const KeyEvent& e) {
            if (e.is(KEY_ENTER, {.shift = true})) match(true);
            else if (e.is(KEY_TAB) && replacement->visible()) {
                host->setFocus(replacement);
                replacement->selectAll();
            } else return false;
            return true;
        };
        replacement->onSubmit = [this](const string&) { replace(false); };
        replacement->onKey = [this](const KeyEvent& e) {
            if (!e.is(KEY_ENTER, {.ctrl = true})) return false;
            replace(true);
            return true;
        };
        find->onCancel = replacement->onCancel = [this] { hideSearch(); };
        for (auto* f : {find, replacement}) f->setVisible(false);
        for (auto* b : {previous, next, exact, done, once, all}) b->setVisible(false);
    }

public:
    explicit Editor(Window* w) : host(w)
    {
        text = add<TextView>();
        addSearch();
        host->onKey = [this](const KeyEvent& e) {
            if (!e.is(KEY_ESC) || !find->visible()) return false;
            hideSearch();
            return true;
        };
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
        right->add<Button>(Icon("symbols/replace"), "Замінити", [this] { search(true); });
        right->add<Button>(Icon("symbols/search"), "Знайти", [this] { search(); });
        Application::get().setMenus(
            {{"Файл", std::vector<MenuItem>{{"Створити", [this] { spawn(); }, "Ctrl+N"},
                                            {"Відкрити…", [this] { choose(); }, "Ctrl+O"},
                                            MenuItem::line(),
                                            {"Зберегти", [this] { save(); }, "Ctrl+S"},
                                            {"Зберегти як…", [this] { save(true); }, "Ctrl+Shift+S"}}},
             {"Редагування", standardEditItems()},
             {"Пошук", std::vector<MenuItem>{{"Знайти…", [this] { search(); }, "Ctrl+F"},
                                            {"Замінити…", [this] { search(true); }, "Ctrl+H"},
                                            {"Наступний збіг", [this] { match(false); }, "Ctrl+J"},
                                            {"Попередній збіг", [this] { match(true); }, "Ctrl+Shift+J"},
                                            {"Перейти до рядка…", [this] { goTo(); }, "Ctrl+G"},
                                            {"Вставити час і дату", [this] { timestamp(); }, "F5"}}},
             {"Вигляд", std::vector<MenuItem>{{"Збільшити", [this] { scale(1); }, "Ctrl+="},
                                              {"Зменшити", [this] { scale(-1); }, "Ctrl+-"},
                                              {"Звичайний розмір", [this] { scale(0); }, "Ctrl+0"},
                                              MenuItem::line(),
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
    void arrange() override
    {
        auto b = bounds();
        text->setFrame(b.inset({0, float(findHeight()), 0, 28}));
        if (!find->visible()) return;
        float w = b.w - 252;
        find->setFrame({12, 10, w, 32});
        previous->setFrame({w + 19, 10, 35, 32});
        next->setFrame({w + 57, 10, 35, 32});
        exact->setFrame({w + 102, 10, 53, 32});
        done->setFrame({b.w - 48, 10, 36, 32});
        replacement->setFrame({12, 49, w, 32});
        once->setFrame({w + 20, 49, 92, 32});
        all->setFrame({w + 119, 49, 121, 32});
    }
    void paint(Painter& p) override
    {
        Rect b = bounds();
        if (find->visible()) {
            p.fill({0, 0, b.w, float(findHeight())}, theme().toolbar);
            p.hline(0, findHeight() - 1, b.w, theme().separator);
        }
        Rect r{0, b.h - 28, b.w, 28};
        p.hline(0, r.y, b.w, theme().separator);
        auto& doc = text->document();
        int row = doc.lineAt(text->caret());
        auto first = doc.lineStart(row);
        string position = base::format("Рядок %d з %d", row + 1, doc.lineCount());
        if (text->caret() - first < 65536)
            position += "    Стовпець " + std::to_string(1 + base::utf8Length(doc.text(first, text->caret())));
        p.text(position, r.inset({16, 0, 155, 0}), theme().caption, theme().textSecondary);
        if (r.w > 600)
            p.text(hint, r.inset({183, 0}), theme().caption, theme().accentText, TextAlign::Center);
        string type = crlf ? "CRLF" : "LF";
        auto label = !hint.empty() && r.w <= 600 ? hint : "UTF-8    •    " + type + "    •    " + base::humanSize(doc.length());
        p.text(label, r.inset({195, 0, 16, 0}), theme().caption, theme().textSecondary, TextAlign::Right);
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
