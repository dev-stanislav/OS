#include <minikit/minikit.h>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <ctime>

namespace files
{
using namespace mk;
using std::string;
using std::vector;
using Paths = vector<string>;
using base::pathJoin;
using base::pathName;
using base::pathParent;

namespace
{
constexpr float side = 198;
constexpr float bottom = 34;
struct Item {
    string path, title, kind;
    Icon icon;
    bool dir = false, app = false;
    int64_t size = 0, modified = 0;
};
struct Place {
    string path, title, icon;
};
string label(const string& path)
{
    if (path == "/") return "MiniOS";
    if (path == base::homeDir()) return "Домівка";
    if (path == base::trashDir()) return "Кошик";
    if (path == "/Applications") return "Програми";
    if (path == "/Users/Shared") return "Спільні";
    if (path == "/System/Library/Wallpapers") return "Шпалери";
    if (pathParent(path) == base::homeDir()) {
        auto n = pathName(path);
        if (n == "Desktop") return "Робочий стіл";
        if (n == "Documents") return "Документи";
        if (n == "Pictures") return "Зображення";
        if (n == "Downloads") return "Завантаження";
        if (n == "Music") return "Музика";
    }
    return pathName(path);
}
bool valid(const string& name)
{
    return !name.empty() && name != "." && name != ".." && name.size() <= 255 && name.find('/') == string::npos;
}
struct Preview final : View {
    Image image;
    string text;
    explicit Preview(Image im, string info) : image(std::move(im)), text(std::move(info)) {}
    void paint(Painter& p) override
    {
        Rect b = bounds();
        p.fill(b, 0xff181b24);
        p.imageFit(image, b.inset({14, 14, 14, 42}), 6);
        p.text(text, {12, b.h - 38, b.w - 24, 30}, {13}, 0xffe4e9fa, TextAlign::Center);
    }
};
void picture(Window* parent, const string& path)
{
    string raw;
    int w = 0, h = 0;
    const char* format = nullptr;
    if (!base::readFile(path, &raw, 16 << 20) || !gfx_image_info(raw.data(), raw.size(), &w, &h, &format) ||
        w <= 0 || h <= 0 || int64_t(w) * h > 16000000) {
        showError(parent, "Перегляд", "Непідтримуваний формат або завелике зображення.");
        return;
    }
    Image image = Image::decode(raw.data(), raw.size());
    if (!image) {
        showError(parent, "Не вдалося відкрити", path);
        return;
    }
    auto area = Application::get().workArea();
    auto* win = Window::create(
        {.title = pathName(path), .size = {std::min(780.f, area.w - 36), std::min(560.f, area.h - 36)}});
    win->setContent<Preview>(image, base::format("%d × %d   •   ", w, h) + base::humanSize(raw.size()));
    win->show();
}
// Read only bounded, regular image files. System wallpapers also ship tiny
// previews, so browsing them never needs nine full-size image buffers.
Image thumbnail(const string& file)
{
    string path = file;
    if (pathParent(file) == "/System/Library/Wallpapers")
        path = pathJoin(pathParent(file), "thumbnails/" + pathName(file));
    struct stat st;
    if (lstat(path.c_str(), &st) || !S_ISREG(st.st_mode) || st.st_size > 6 * 1024 * 1024) return {};
    string bytes;
    int w = 0, h = 0;
    const char* format = nullptr;
    if (!base::readFile(path, &bytes, 6 << 20) || !gfx_image_info(bytes.data(), bytes.size(), &w, &h, &format) ||
        w < 1 || h < 1 || int64_t(w) * h > 8000000)
        return {};
    Image source = Image::decode(bytes.data(), bytes.size());
    if (!source || std::max(w, h) <= 160) return source;
    float factor = 160.f / std::max(w, h);
    int tw = std::max(1, int(w * factor)), th = std::max(1, int(h * factor));
    auto* small = gfx_surface_create(tw, th);
    if (!small) return {};
    gfx_canvas canvas;
    gfx_canvas_init(&canvas, small);
    Painter(&canvas).image(source, {0, 0, float(tw), float(th)});
    gfx_canvas_finish(&canvas);
    return Image(small);
}
class Files final : public View
{
    Window* host;
    ListView* places;
    GridView* grid;
    TableView* table;
    TextField* filter;
    Button *backBtn, *nextBtn, *upBtn, *gridBtn, *listBtn, *folderBtn, *newBtn;
    vector<Place> pins;
    vector<Item> all, shown;
    Paths stack, cut;
    string directory, query, notice;
    int index = -1;
    bool asGrid = true, hidden = false, sync = false, busy = false;
    std::unique_ptr<FileWatch> watcher;
    struct Thumb {
        int64_t modified, size;
        Image image;
    };
    std::map<string, Thumb> thumbs;
    vector<string> waiting;
    bool decoding = false;
    void decodeNext()
    {
        if (decoding || waiting.empty()) return;
        string file = waiting.back();
        waiting.pop_back();
        auto it = thumbs.find(file);
        if (it == thumbs.end()) return;
        auto stamp = it->second.modified, size = it->second.size;
        auto result = std::make_shared<Image>();
        std::weak_ptr<int> guard = alive;
        decoding = true;
        runAsync([file, result] { *result = thumbnail(file); },
                 [this, guard, file, result, stamp, size] {
                     if (guard.expired()) return;
                     auto current = thumbs.find(file);
                     if (current != thumbs.end() && current->second.modified == stamp &&
                         current->second.size == size) {
                         current->second.image = *result;
                         grid->invalidate();
                     }
                     decoding = false;
                     decodeNext();
                 });
    }
    Image preview(const Item& item)
    {
        if (item.kind != "image" || item.size > 6 * 1024 * 1024) return {};
        auto found = thumbs.find(item.path);
        if (found != thumbs.end() && found->second.modified == item.modified && found->second.size == item.size)
            return found->second.image;
        if (thumbs.size() >= 96 || waiting.size() >= 24) return {};
        thumbs[item.path] = {item.modified, item.size, {}};
        waiting.push_back(item.path);
        decodeNext();
        return {};
    }
    std::shared_ptr<int> alive = std::make_shared<int>(1);
    Collection* list() const { return asGrid ? static_cast<Collection*>(grid) : static_cast<Collection*>(table); }
    bool trash() const { return directory == base::trashDir(); }
    void error(const string& why) { showError(host, "Файли", why); }
    bool inside(int row) const { return row >= 0 && row < int(shown.size()); }
    Paths selected() const
    {
        Paths result;
        for (auto i : list()->selected())
            if (inside(i)) result.push_back(shown[i].path);
        return result;
    }
    void select(const string& path)
    {
        for (int i = 0; i < int(shown.size()); i++)
            if (shown[i].path == path) {
                list()->select(i);
                list()->scrollToItem(i);
                break;
            }
    }
    void show(bool keep = false)
    {
        Paths old = keep ? selected() : Paths{};
        list()->clearSelection();
        shown.clear();
        for (auto& item : all)
            if (query.empty() || base::matches(item.title, query) || base::matches(pathName(item.path), query))
                shown.push_back(item);
        bool asc = table->sortAscending();
        int column = table->sortColumn();
        std::stable_sort(shown.begin(), shown.end(), [=](const Item& a, const Item& b) {
            if (a.dir != b.dir) return a.dir;
            if (column == 1 && a.modified != b.modified)
                return asc ? a.modified < b.modified : a.modified > b.modified;
            if (column == 2 && a.size != b.size) return asc ? a.size < b.size : a.size > b.size;
            int cmp = base::naturalCompare(a.title, b.title);
            return asc ? cmp < 0 : cmp > 0;
        });
        grid->reload();
        table->reload();
        std::set<int> retained;
        if (!old.empty())
            for (int i = 0; i < int(shown.size()); i++)
                if (std::find(old.begin(), old.end(), shown[i].path) != old.end()) retained.insert(i);
        if (!retained.empty()) list()->setSelection(retained);
        invalidate();
    }
    bool read(const string& path, bool keep)
    {
        vector<base::DirEntry> entries;
        if (!base::listDir(path, &entries, hidden || path == base::trashDir())) {
            error(path + "\n" + base::errorText(errno));
            return false;
        }
        if (!keep) {
            query.clear();
            filter->setText("");
        }
        if (path != directory) {
            thumbs.clear();
            waiting.clear();
        }
        directory = path;
        all.clear();
        for (auto& e : entries) {
            if (trash() && (e.name == ".lock" || e.name == ".index.json" ||
                            base::startsWith(e.name, ".index.json.") || base::startsWith(e.name, "..index.json")))
                continue;
            Item item;
            item.path = e.path(directory);
            item.title = e.directory ? label(item.path) : e.name;
            item.dir = e.directory;
            item.modified = e.st.st_mtime;
            item.size = e.st.st_size;
            if (item.dir && base::endsWith(e.name, ".miniapp")) {
                base::AppInfo info;
                if (base::loadApp(item.path, &info)) {
                    if (info.hidden) continue;
                    item.app = true;
                    item.title = info.name;
                    item.icon = Icon(info.icon);
                    if (info.id == "gallery") item.icon = Icon("apps/studio");
                    if (info.id == "hello") item.icon = Icon("apps/users");
                    item.kind = "app";
                }
            }
            if (!item.app) {
                item.icon = Icon::forFile(item.path, item.dir);
                item.kind = item.dir ? "folder" : base::fileType(item.path, false).kind;
            }
            all.push_back(std::move(item));
        }
        show(keep);
        if (!keep && !shown.empty()) list()->scrollToItem(0);
        return true;
    }
    void refresh()
    {
        if (!busy && !list()->editing()) read(directory, true);
    }
    void go(string path, int position = -1)
    {
        if (busy) return;
        path = base::pathNormalize(path);
        if (!read(path, false)) return;
        if (position != -1)
            index = position;
        else if (index < 0 || stack[index] != path) {
            stack.resize(index + 1);
            stack.push_back(path);
            index++;
        }
        host->setTitle(label(directory));
        backBtn->setEnabled(index > 0);
        nextBtn->setEnabled(index + 1 < int(stack.size()));
        upBtn->setEnabled(directory != "/");
        folderBtn->setEnabled(!trash());
        newBtn->setEnabled(!trash());
        sync = true;
        places->clearSelection();
        for (int i = 0; i < int(pins.size()); i++)
            if (pins[i].path == path) {
                places->select(i);
                break;
            }
        sync = false;
        watcher = std::make_unique<FileWatch>(directory, [this] { refresh(); });
        host->setFocus(list());
        invalidate();
    }
    void history(int d)
    {
        int i = index + d;
        if (i >= 0 && i < int(stack.size())) go(stack[i], i);
    }
    void setGrid(bool on)
    {
        auto selection = list()->selected();
        if (!directory.empty() && asGrid != on) base::Prefs("files").set("grid", on);
        asGrid = on;
        grid->setVisible(on);
        table->setVisible(!on);
        list()->setSelection(selection);
        gridBtn->toggled = on;
        listBtn->toggled = !on;
        gridBtn->invalidate();
        listBtn->invalidate();
        host->setFocus(list());
        invalidate();
    }
    void create(bool folder)
    {
        if (trash() || busy) return;
        string here = directory;
        string suggestion = base::uniqueName(here, folder ? "Нова папка" : "Текст.txt");
        askText(host, folder ? "Нова папка" : "Новий документ", "Назва", suggestion,
                [this, here, folder](bool ok, const string& name) {
                    if (!ok) return;
                    if (!valid(name)) {
                        error("Виберіть іншу назву.");
                        return;
                    }
                    string path = pathJoin(here, name);
                    if (folder) {
                        if (mkdir(path.c_str(), 0755) < 0) {
                            error(base::errorText(errno));
                            return;
                        }
                    } else {
                        int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
                        if (fd < 0) {
                            error(base::errorText(errno));
                            return;
                        }
                        close(fd);
                    }
                    if (here == directory) {
                        query.clear();
                        filter->setText("");
                        refresh();
                        select(path);
                    }
                    if (!folder) {
                        auto result = base::launchApp("editor", {path});
                        if (!result.ok) error(result.error);
                    }
                });
    }
    void renameSelected()
    {
        auto paths = selected();
        if (paths.size() != 1 || busy || trash()) return;
        auto source = paths.front();
        askText(host, "Перейменувати", "Нова назва", pathName(source),
                [this, source](bool ok, const string& value) {
                    if (!ok || pathName(source) == value) return;
                    if (!valid(value)) {
                        error("Виберіть іншу назву.");
                        return;
                    }
                    string next = pathJoin(pathParent(source), value);
                    struct stat st;
                    if (lstat(next.c_str(), &st) == 0 || errno != ENOENT) {
                        error("Така назва вже зайнята.");
                        return;
                    }
                    if (rename(source.c_str(), next.c_str())) {
                        error(base::errorText(errno));
                        return;
                    }
                    refresh();
                    select(next);
                });
    }
    void operation(string label, std::function<string()> task)
    {
        if (busy) return;
        busy = true;
        notice = std::move(label);
        invalidate();
        auto result = std::make_shared<string>();
        std::weak_ptr<int> guard = alive;
        runAsync([result, task] { *result = task(); },
                 [this, result, guard] {
                     if (guard.expired()) return;
                     busy = false;
                     notice.clear();
                     refresh();
                     if (!result->empty()) error(*result);
                 });
    }
    void transfer(Paths sources, string destination, bool move)
    {
        if (sources.empty() || busy) return;
        if (destination == base::trashDir()) {
            toTrash(sources);
            return;
        }
        for (auto& p : sources) {
            if (p == destination || base::startsWith(destination, p + "/")) {
                error("Папку не можна перенести всередину себе.");
                return;
            }
        }
        if (move) cut.clear();
        operation(move ? "Переміщення…" : "Копіювання…", [sources, destination, move] {
            base::FileOperation op;
            op.onConflict = [](const string&) { return base::Conflict::KeepBoth; };
            bool ok = move ? op.move(sources, destination) : op.copy(sources, destination);
            return ok ? string() : op.error;
        });
    }
    void copy(bool move)
    {
        auto paths = selected();
        if (paths.empty() || (move && trash())) return;
        cut = move ? paths : Paths{};
        clipboard::set(DataBundle::files(paths));
        invalidate();
    }
    void paste()
    {
        if (busy || trash()) return;
        string here = directory;
        std::weak_ptr<int> guard = alive;
        clipboard::get("text/uri-list", [this, here, guard](string data) {
            if (guard.expired()) return;
            DataBundle b;
            b.set("text/uri-list", std::move(data));
            auto paths = b.filePaths();
            transfer(paths, here, paths == cut);
        });
    }
    void toTrash(const Paths& paths)
    {
        if (paths.empty() || busy || trash()) return;
        operation("Переміщення в кошик…", [paths] {
            string why;
            base::moveToTrash(paths, &why);
            return why;
        });
    }
    void restore()
    {
        if (!trash()) return;
        auto paths = selected();
        operation("Відновлення…", [paths] {
            string why;
            for (auto& p : paths)
                if (!base::restoreFromTrash(pathName(p), &why)) break;
            return why;
        });
    }
    void empty()
    {
        if (!trash() || busy) return;
        showAlert(host,
                  {.title = "Спорожнити кошик?",
                   .message = "Усі файли в кошику буде видалено назавжди.",
                   .buttons = {"Скасувати", "Видалити"},
                   .cancel = 0,
                   .destructive = true},
                  [this](int n, bool) {
                      if (n == 1)
                          operation("Очищення кошика…", [] {
                              string reason;
                              base::emptyTrash(&reason);
                              return reason;
                          });
                  });
    }
    void open(int i)
    {
        if (!inside(i) || busy) return;
        auto item = shown[i];
        if (trash() && item.kind != "image") {
            showAlert(host,
                      {.title = "Відновити вибрані об’єкти?",
                       .message = "Щоб відкрити об’єкти, поверніть їх із кошика.",
                       .buttons = {"Скасувати", "Відновити"},
                       .cancel = 0},
                      [this](int n, bool) {
                          if (n == 1) restore();
                      });
            return;
        }
        if (item.dir && !item.app) {
            go(item.path);
            return;
        }
        if (item.kind == "image") {
            picture(host, item.path);
            return;
        }
        auto r = base::openPath(item.path);
        if (!r.ok) error(r.error);
    }
    void info(int i)
    {
        if (!inside(i)) return;
        auto& item = shown[i];
        string detail = item.path + "\n" + base::formatDateShort(item.modified);
        if (!item.dir) detail += "   •   " + base::humanSize(item.size);
        showAlert(host, {.title = item.title, .message = detail, .buttons = {"Гаразд"}}, [](int, bool) {});
    }
    Menu menu(int i)
    {
        Menu m;
        if (inside(i)) {
            m.items.emplace_back("Відкрити", [this, i] { open(i); });
            m.items.emplace_back("Властивості", [this, i] { info(i); });
            if (shown[i].kind == "image" && !trash()) {
                string file = shown[i].path;
                m.items.emplace_back("Зробити тлом робочого столу", [this, file] {
                    string data;
                    int w = 0, h = 0;
                    const char* type = nullptr;
                    struct stat st{};
                    if (lstat(file.c_str(), &st) || !S_ISREG(st.st_mode) ||
                        !base::readFile(file, &data, 16 << 20) ||
                        !gfx_image_info(data.data(), data.size(), &w, &h, &type) ||
                        w <= 0 || h <= 0 || int64_t(w) * h > 16000000) {
                        error("Непідтримуваний формат або завелике зображення.");
                        return;
                    }
                    if (!base::Prefs("desktop").set("wallpaper", file))
                        error("Не вдалося встановити шпалери.");
                });
            }
            m.items.push_back(MenuItem::line());
            if (trash())
                m.items.emplace_back("Відновити", [this] { restore(); });
            else {
                m.items.emplace_back("Перейменувати…", [this] { renameSelected(); }, "F2");
                m.items.emplace_back("Скопіювати", [this] { copy(false); }, "Ctrl+C");
                m.items.emplace_back("Вирізати", [this] { copy(true); }, "Ctrl+X");
                m.items.emplace_back("До кошика", [this] { toTrash(selected()); }, "Delete");
            }
        } else if (trash())
            m.items.emplace_back("Спорожнити кошик…", [this] { empty(); });
        else {
            m.items.emplace_back("Нова папка…", [this] { create(true); }, "Ctrl+Shift+N");
            m.items.emplace_back("Новий документ…", [this] { create(false); }, "Ctrl+N");
            m.items.emplace_back("Вставити", [this] { paste(); }, "Ctrl+V");
            m.items.push_back(MenuItem::line());
            m.items.emplace_back(
                hidden ? "Сховати приховані" : "Показати приховані",
                [this] {
                    hidden = !hidden;
                    refresh();
                },
                "Ctrl+H");
            m.items.emplace_back("Оновити", [this] { refresh(); }, "F5");
        }
        return m;
    }
    void configure(Collection* c)
    {
        c->selectionMode = Selection::Multiple;
        c->searchText = [this](int i) { return shown[i].title; };
        c->onActivate = [this](int i) { open(i); };
        c->itemMenu = [this](int i) { return menu(i); };
        c->onSelect = [this] { invalidate({0, bounds().h - bottom, bounds().w, bottom}); };
        c->onKey = [this](const KeyEvent& e) {
            if (e.is(KEY_BACKSPACE)) {
                if (directory != "/") go(pathParent(directory));
            } else if (e.is(KEY_DELETE))
                toTrash(selected());
            else if (e.is(KEY_F2))
                renameSelected();
            else if (e.is(KEY_C, {.ctrl = true}))
                copy(false);
            else if (e.is(KEY_X, {.ctrl = true}))
                copy(true);
            else if (e.is(KEY_V, {.ctrl = true}))
                paste();
            else if (e.is(KEY_SPACE)) {
                int i = list()->current();
                if (inside(i) && shown[i].kind == "image")
                    picture(host, shown[i].path);
                else
                    info(i);
            } else
                return false;
            return true;
        };
        c->dragData = [this](const std::set<int>&) { return DataBundle::files(selected()); };
        c->dragActions = DropCopy;
        c->canDrop = [this](int i, const DragEvent& e) {
            if (busy || trash() || !e.data || !e.data->has("text/uri-list") || (inside(i) && !shown[i].dir))
                return DropNone;
            return DropCopy;
        };
        c->onDrop = [this](int i, const DragEvent& e) {
            if (e.data) transfer(e.data->filePaths(), inside(i) ? shown[i].path : directory, false);
            return DropCopy;
        };
    }
    void sidebar()
    {
        places = add<ListView>();
        places->sidebar = true;
        places->rowHeight = 34;
        places->iconSize = 19;
        pins = {{"", "Обране", ""},
                {base::homeDir(), "Домівка", "home"},
                {base::userDir("Desktop"), "Робочий стіл", "desktop"},
                {base::userDir("Documents"), "Документи", "documents"},
                {base::userDir("Downloads"), "Завантаження", "download"},
                {base::userDir("Pictures"), "Зображення", "pictures"},
                {base::userDir("Music"), "Музика", "music"},
                {"/Applications", "Програми", "apps"},
                {"", "Розташування", ""},
                {"/", "MiniOS", "disk"},
                {"/Users/Shared", "Спільні", "folder-shared"},
                {"/System/Library/Wallpapers", "Шпалери", "wallpaper"},
                {base::trashDir(), "Кошик", "trash"}};
        vector<ListItem> items;
        for (auto& pin : pins) {
            ListItem row;
            row.header = pin.path.empty();
            row.title = pin.title;
            if (!row.header) row.icon = Icon("symbols/" + pin.icon);
            items.push_back(row);
        }
        places->setItems(std::move(items));
        places->onSelect = [this] {
            int i = places->current();
            if (!sync && i >= 0 && !pins[i].path.empty()) go(pins[i].path);
        };
        places->canDrop = [this](int i, const DragEvent& e) {
            return i >= 0 && i < int(pins.size()) && !pins[i].path.empty() && e.data &&
                           e.data->has("text/uri-list")
                       ? DropCopy
                       : DropNone;
        };
        places->onDrop = [this](int i, const DragEvent& e) {
            if (e.data && i >= 0 && i < int(pins.size())) transfer(e.data->filePaths(), pins[i].path, false);
            return DropCopy;
        };
    }
    void switchTo()
    {
        askText(host, "Перейти до папки", "Шлях", directory, [this](bool ok, const string& input) {
            if (!ok || input.empty()) return;
            string path = input;
            if (path == "~") path = base::homeDir();
            if (base::startsWith(path, "~/")) path = pathJoin(base::homeDir(), path.substr(2));
            if (path[0] != '/') path = pathJoin(directory, path);
            revealPath(base::pathNormalize(path));
        });
    }

public:
    explicit Files(Window* w) : host(w)
    {
        base::makeDirs(base::trashDir(), 0700);
        w->setSidebarWidth(side);
        auto* l = w->toolbarLeft();
        backBtn = l->add<Button>(Icon("symbols/chevron-left"), "Назад", [this] { history(-1); });
        nextBtn = l->add<Button>(Icon("symbols/chevron-right"), "Вперед", [this] { history(1); });
        upBtn =
            l->add<Button>(Icon("symbols/chevron-up"), "На рівень вище", [this] { go(pathParent(directory)); });
        folderBtn = l->add<Button>(Icon("symbols/folder-new"), "Нова папка", [this] { create(true); });
        newBtn = l->add<Button>(Icon("symbols/file-new"), "Новий документ", [this] { create(false); });
        auto* r = w->toolbarRight();
        gridBtn = r->add<Button>(Icon("symbols/view-icons"), "Значки", [this] { setGrid(true); });
        listBtn = r->add<Button>(Icon("symbols/view-list"), "Список", [this] { setGrid(false); });
        filter = r->add<TextField>("", "Пошук у папці");
        filter->layout.width = 165;
        filter->toolbar = true;
        filter->clearButton = true;
        filter->icon = "symbols/search";
        filter->onChange = [this](const string& s) {
            query = s;
            show();
        };
        filter->onCancel = [this] {
            query.clear();
            filter->setText("");
            show();
            list()->focus();
        };
        filter->onSubmit = [this](const string&) {
            if (!shown.empty()) {
                list()->focus();
                list()->select(0);
            }
        };
        sidebar();
        grid = add<GridView>();
        table = add<TableView>();
        configure(grid);
        configure(table);
        table->setColumns({{"Назва", 215, 110, TextAlign::Left, true, true},
                           {"Змінено", 156, 90},
                           {"Розмір", 99, 65, TextAlign::Right}});
        table->setSort(0, true);
        grid->count = table->count = [this] { return int(shown.size()); };
        table->text = [this](int i, int column) {
            auto& item = shown[i];
            if (column == 0) return item.title;
            if (column == 1) return base::formatDateShort(item.modified);
            return item.dir ? string("—") : base::humanSize(item.size);
        };
        table->icon = [this](int i, int column) { return column == 0 ? shown[i].icon : Icon{}; };
        table->onSort = [this](int, bool) { show(true); };
        grid->iconSize = 70;
        grid->cell = {116, 115};
        grid->item = [this](int i) {
            auto& item = shown[i];
            bool dim = std::find(cut.begin(), cut.end(), item.path) != cut.end() || pathName(item.path)[0] == '.';
            return GridView::Item{item.title, item.icon, preview(item), dim};
        };
        setGrid(base::Prefs("files").getBool("grid", true));
        w->addShortcut("Alt+Left", [this] { history(-1); });
        w->addShortcut("Alt+Right", [this] { history(1); });
        w->addShortcut("Alt+Up", [this] { go(pathParent(directory)); });
        w->addShortcut("Ctrl+L", [this] { switchTo(); });
        w->addShortcut("Ctrl+F", [this] {
            filter->focus();
            filter->selectAll();
        });
        w->addShortcut("Ctrl+H", [this] {
            hidden = !hidden;
            refresh();
        });
        w->addShortcut("Ctrl+1", [this] { setGrid(true); });
        w->addShortcut("Ctrl+2", [this] { setGrid(false); });
        w->addShortcut("F5", [this] {
            thumbs.clear();
            waiting.clear();
            refresh();
        });
        w->addShortcut("Ctrl+Shift+N", [this] { create(true); });
        w->addShortcut("Ctrl+N", [this] { create(false); });
        w->onClose = [this] { return !busy; };
        Application::get().setMenus(
            {{"Файл",
              vector<MenuItem>{
                  {"Нова папка…", [this] { create(true); }, "Ctrl+Shift+N"},
                  {"Новий документ…", [this] { create(false); }, "Ctrl+N"},
                  MenuItem::line(),
                  {"Відкрити", [this] { open(list()->current()); }},
                  {"Перейменувати…", [this] { renameSelected(); }, "F2"},
                  {"Властивості", [this] { info(list()->current()); }},
                  {"До кошика", [this] { toTrash(selected()); }, "Delete"},
                  MenuItem("Відновити", [this] { restore(); }).enableIf([this] { return trash(); }),
                  MenuItem("Спорожнити кошик…", [this] { empty(); }).enableIf([this] { return trash(); })}},
             {"Редагування", vector<MenuItem>{{"Скопіювати", [this] { copy(false); }, "Ctrl+C"},
                                              {"Вирізати", [this] { copy(true); }, "Ctrl+X"},
                                              {"Вставити", [this] { paste(); }, "Ctrl+V"}}},
             {"Перехід", vector<MenuItem>{{"Перейти до папки…", [this] { switchTo(); }, "Ctrl+L"},
                                          {"Домівка", [this] { go(base::homeDir()); }},
                                          {"Кошик", [this] { go(base::trashDir()); }}}}});
    }
    ~Files() override { alive.reset(); }
    void revealPath(const string& path)
    {
        if (base::isDirectory(path))
            go(path);
        else {
            go(pathParent(path));
            select(path);
            if (base::fileType(path, false).kind == "image") picture(host, path);
        }
        if (directory.empty()) go(base::homeDir());
    }
    void arrange() override
    {
        auto b = bounds();
        places->setFrame({8, 9, side - 16, b.h - 18});
        Rect content{side, 0, b.w - side, b.h - bottom};
        grid->setFrame(content);
        table->setFrame(content);
    }
    void paint(Painter& p) override
    {
        auto b = bounds();
        p.fill({side, 0, b.w - side, b.h}, theme().content);
        p.hline(side, b.h - bottom, b.w - side, theme().separator);
        string n = std::to_string(shown.size());
        string summary = notice.empty() ? ("Об’єктів  " + n) : notice;
        if (!list()->selected().empty() && !busy)
            summary = "Вибрано  " + std::to_string(list()->selected().size()) + " / " + n;
        p.text(base::pathDisplay(directory), {side + 16, b.h - bottom, b.w - side - 197, bottom}, theme().body,
               theme().textSecondary, TextAlign::Left, true);
        p.text(summary, {b.w - 175, b.h - bottom, 157, bottom}, theme().body, theme().textSecondary,
               TextAlign::Right);
    }
    void paintOver(Painter& p) override
    {
        if (!shown.empty()) return;
        auto area = grid->frame();
        p.icon(query.empty() ? "symbols/folder" : "symbols/search", area.centered({46, 46}).offset(0, -30),
               theme().textTertiary);
        p.text(query.empty() ? (trash() ? "Кошик порожній" : "Папка порожня") : "Нічого не знайдено",
               area.offset(0, 15), theme().headline, theme().textSecondary, TextAlign::Center);
    }
};
}
void install(Application& app)
{
    auto area = app.workArea();
    auto* w = Window::create({.title = "Файли",
                              .size = {std::min(960.f, area.w - 60), std::min(600.f, area.h - 42)},
                              .minSize = {644, 370},
                              .style = WindowStyle::Unified,
                              .autosave = "files"});
    auto* view = w->setContent<Files>(w);
    auto open = [w, view](const Paths& paths) {
        view->revealPath(paths.empty() ? base::homeDir() : paths.front());
        w->show();
        w->activate();
    };
    app.onLaunch = [open] { open({}); };
    app.onOpen = open;
    app.onActivate = [w] { w->activate(); };
    w->onClosed = [&app] { app.quit(); };
}
}
int main(int argc, char** argv)
{
    mk::Application app("files", argc, argv);
    files::install(app);
    return app.run();
}
