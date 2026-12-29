#include "archiveview.h"
#include <minikit/minikit.h>
#include <minikit/fileactions.h>
#include <atomic>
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
    FileActions actions;
    TextField* address;
    Button *favorite, *previewBtn, *cancelBtn;
    struct Crumb {
        string path;
        Rect rect;
    };
    vector<Crumb> crumbs;
    bool inspector = false;
    static constexpr float trail = 42;
    float previewWidth() const
    {
        return inspector ? std::clamp((bounds().w - side) * .44f, 0.f, 215.f) : 0;
    }
    Rect inspectorBounds() const
    {
        float width = previewWidth();
        return {bounds().w - width, trail, width, bounds().h - trail - bottom};
    }
    vector<Item> results;
    bool deep = false, pendingSearch = false, limited = false;
    std::shared_ptr<std::atomic_bool> searchTask;
    int prefWatch = 0;
    ListView* places;
    GridView* grid;
    TableView* table;
    TextField* filter;
    Button *backBtn, *nextBtn, *upBtn, *gridBtn, *listBtn, *folderBtn, *newBtn;
    vector<Place> pins;
    vector<Item> all, shown;
    Paths stack, cut;
    string directory, query;
    int index = -1;
    bool asGrid = true, hidden = false, sync = false;
    std::unique_ptr<FileWatch> watcher;
    struct Thumb {
        int64_t modified, size;
        Image image;
        int row;
        uint64_t used, request;
    };
    std::map<string, Thumb> thumbs;
    uint64_t thumbClock = 0;
    bool decoding = false;
    bool inInspector(int row) const
    {
        return previewWidth() && list()->current() == row && list()->selected().count(row);
    }
    bool needsImage(const string& file, int row) const
    {
        if (!inside(row) || shown[row].path != file) return false;
        return inInspector(row) || (asGrid && grid->itemRect(row).intersects(grid->bounds()));
    }
    void decodeNext()
    {
        if (decoding) return;
        // The bounded cache doubles as the work list. Scrolling past a
        // hundred JPEGs should never queue a hundred offscreen decodes.
        auto next = thumbs.end();
        for (auto it = thumbs.begin(); it != thumbs.end(); ++it) {
            const auto& job = it->second;
            if (!job.request || !needsImage(it->first, job.row)) continue;
            if (inInspector(job.row)) {
                next = it;
                break;
            }
            if (next == thumbs.end() || job.request < next->second.request) next = it;
        }
        if (next == thumbs.end()) return;
        string file = next->first;
        auto ticket = next->second.request;
        auto result = std::make_shared<Image>();
        std::weak_ptr<int> guard = alive;
        decoding = true;
        runAsync([file, result] { *result = thumbnail(file); },
                 [this, guard, file, result, ticket] {
                     if (guard.expired()) return;
                     auto current = thumbs.find(file);
                     // A refresh, directory change or edit supersedes this request.
                     if (current != thumbs.end() && current->second.request == ticket) {
                         auto& thumb = current->second;
                         thumb.request = 0;
                         thumb.image = *result;
                         if (*result && needsImage(file, thumb.row)) {
                             if (asGrid) grid->invalidate(grid->itemRect(thumb.row).inset(-4));
                             if (inInspector(thumb.row)) invalidate(inspectorBounds());
                         }
                     }
                     decoding = false;
                     decodeNext();
                 });
    }
    Image preview(int row)
    {
        const auto& item = shown[row];
        if (item.kind != "image" || item.size > 6 * 1024 * 1024) return {};
        if (!needsImage(item.path, row)) return {};
        auto found = thumbs.find(item.path);
        if (found != thumbs.end() && found->second.modified == item.modified && found->second.size == item.size) {
            found->second.row = row;
            found->second.used = ++thumbClock;
            if (found->second.request) decodeNext();
            return found->second.image;
        }
        if (found == thumbs.end() && thumbs.size() >= 128) {
            auto victim = thumbs.end();
            for (auto it = thumbs.begin(); it != thumbs.end(); ++it) {
                if (needsImage(it->first, it->second.row)) continue;
                if (victim == thumbs.end() || it->second.used < victim->second.used) victim = it;
            }
            if (victim == thumbs.end()) return {};
            thumbs.erase(victim);
        }
        ++thumbClock;
        thumbs[item.path] = {item.modified, item.size, {}, row, thumbClock, thumbClock};
        decodeNext();
        return {};
    }
    std::shared_ptr<int> alive = std::make_shared<int>(1);
    string textPath, textPreview;
    uint64_t listingGeneration = 0;
    bool readingText = false;
    void requestText(const string& file)
    {
        // At most one read at a time. If selection moves while it is in
        // flight, the next paint requests only the final selection.
        if (readingText || file == textPath) return;
        readingText = true;
        auto result = std::make_shared<string>();
        auto generation = listingGeneration;
        std::weak_ptr<int> guard = alive;
        runAsync(
            [file, result] {
                struct stat st{};
                if (lstat(file.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > 65536 ||
                    !base::readFile(file, result.get(), 65536) || !base::utf8Valid(*result))
                    result->clear();
            },
            [this, file, result, guard, generation] {
                if (guard.expired()) return;
                readingText = false;
                if (generation == listingGeneration) {
                    textPath = file;
                    textPreview = std::move(*result);
                }
                if (previewWidth()) invalidate(inspectorBounds());
            });
    }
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
        ++listingGeneration;
        textPath.clear();
        textPreview.clear();
        std::set<string> old;
        if (keep)
            for (int row : list()->selected())
                if (inside(row)) old.insert(shown[row].path);
        list()->clearSelection();
        shown.clear();
        for (auto& item : deep ? results : all)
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
                if (old.count(shown[i].path)) retained.insert(i);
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
            address->setVisible(false);
            stopSearch();
            query.clear();
            filter->setText("");
        }
        if (path != directory) thumbs.clear();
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
        if (actions.busy() || list()->editing()) return;
        if (deep)
            findBelow();
        else
            read(directory, true);
    }
    void go(string path, int position = -1)
    {
        if (actions.busy()) return;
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
        favorite->setEnabled(!trash());
        updateStar();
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
    void create(bool folder) { actions.create(directory, folder); }
    void renameSelected()
    {
        auto paths = selected();
        if (!trash() && paths.size() == 1) actions.renameItem(paths.front());
    }
    void transfer(const Paths& sources, const string& destination, bool move)
    {
        if (move) cut.clear();
        actions.transfer(sources, destination, move);
    }
    void copy(bool move)
    {
        auto paths = selected();
        if (paths.empty() || (move && trash())) return;
        cut = move ? paths : Paths{};
        actions.copy(paths, move);
        grid->invalidate();
    }
    void paste() { actions.paste(directory); }
    void toTrash(const Paths& paths) { if (!trash()) actions.recycle(paths); }
    void restore() { if (trash()) actions.restore(selected()); }
    void empty() { if (trash()) actions.empty(); }
    void another(const string& path)
    {
        auto r = base::launchApp("files", {path});
        if (!r.ok) error(r.error);
    }
    void console(const string& here)
    {
        auto r = base::launchApp("terminal", {"--cwd=" + here});
        if (!r.ok) error(r.error);
    }
    bool canUnpack() const
    {
        auto paths = selected();
        return !trash() && paths.size() == 1 && !base::isDirectory(paths.front()) && FileActions::isArchive(paths.front());
    }
    void compress()
    {
        if (!trash()) actions.compress(selected(), directory);
    }
    void unpack()
    {
        if (canUnpack()) actions.unpack(selected().front(), directory);
    }
    void open(int i)
    {
        if (!inside(i) || actions.busy()) return;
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
        item.path = resolveShortcut(item.path);
        if (item.dir && !item.app && !base::endsWith(item.path, ".miniapp")) {
            go(item.path);
            return;
        }
        if (FileActions::isArchive(item.path)) {
            inspectArchive(host, item.path, actions);
            return;
        }
        if (item.kind == "image") {
            picture(host, item.path);
            base::addRecent(item.path);
            return;
        }
        auto r = base::openPath(item.path);
        if (!r.ok) error(r.error);
    }
    void info(int i)
    {
        if (!inside(i)) return;
        actions.properties(shown[i].path);
    }
    Menu menu(int i)
    {
        Menu m;
        if (inside(i)) {
            m.items.emplace_back("Відкрити", [this, i] { open(i); });
            auto entry = shown[i];
            auto path = entry.path;
            if (entry.dir && !entry.app && !trash()) {
                m.items.emplace_back("Відкрити в новому вікні", [this, path] { another(path); });
                m.items.emplace_back("Відкрити в терміналі", [this, path] { console(path); });
            }
            if (deep)
                m.items.emplace_back("Показати в папці", [this, path] {
                    go(pathParent(path));
                    select(path);
                });
            if (!entry.dir && !trash()) {
                vector<MenuItem> apps;
                for (auto& a : base::appsForFile(path))
                    apps.emplace_back(a.name, [this, path, id = a.id] {
                        auto r = base::launchApp(id, {resolveShortcut(path)});
                        if (!r.ok) error(r.error);
                    }, Shortcut(), Icon(a.icon));
                if (!apps.empty()) m.items.emplace_back("Відкрити за допомогою", apps);
            }
            m.items.emplace_back("Властивості", [this, path] { actions.properties(path); }, "Alt+Enter");
            m.items.emplace_back("Скопіювати шлях", [path] { clipboard::setText(path); });
            if (!trash())
                m.items.emplace_back("Ярлик на робочому столі", [this, entry] {
                    actions.shortcut(entry.path, entry.title);
                });
            if (!trash()) {
                m.items.emplace_back("Стиснути в ZIP", [this] { compress(); }, "Ctrl+Alt+Z");
                if (canUnpack()) m.items.emplace_back("Розпакувати сюди", [this] { unpack(); }, "Ctrl+Alt+X");
            }
            if (shown[i].kind == "image" && !trash()) {
                string file = shown[i].path;
                m.items.emplace_back("Редагувати в Paint", [this, file] {
                    auto result = base::launchApp("paint", {resolveShortcut(file)});
                    if (!result.ok) error(result.error);
                });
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
            if (actions.canUndo()) m.items.emplace_back("Скасувати дію", [this] { actions.undo(); }, "Ctrl+Z");
            m.items.emplace_back("Термінал у цій папці", [this] { console(directory); }, "Ctrl+Shift+T");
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
        c->onSelect = [this] {
            invalidate({0, bounds().h - bottom, bounds().w, bottom});
            if (previewWidth()) invalidate({bounds().w - previewWidth(), 0, previewWidth(), bounds().h});
        };
        c->onKey = [this](const KeyEvent& e) {
            if (e.is(KEY_ESC) && actions.cancellable())
                actions.cancel();
            else if (e.is(KEY_ESC) && !query.empty())
                clearQuery();
            else if (e.is(KEY_Z, {.ctrl = true}))
                actions.undo();
            else if (e.is(KEY_ENTER, {.alt = true}))
                info(list()->current());
            else if (e.is(KEY_BACKSPACE)) {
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
        c->dragActions = DropCopy | DropMove;
        c->canDrop = [this](int i, const DragEvent& e) {
            if (actions.busy() || trash() || !e.data || !e.data->has("text/uri-list") ||
                (inside(i) && (!shown[i].dir || shown[i].app)))
                return DropNone;
            return e.mods.shift && (e.offered & DropMove) ? DropMove : DropCopy;
        };
        c->onDrop = [this](int i, const DragEvent& e) {
            bool move = e.mods.shift && (e.offered & DropMove);
            if (e.data) transfer(e.data->filePaths(), inside(i) ? shown[i].path : directory, move);
            return move ? DropMove : DropCopy;
        };
    }
    void updateStar()
    {
        auto paths = base::Prefs("files").getList("favorites");
        favorite->toggled = std::find(paths.begin(), paths.end(), directory) != paths.end();
        favorite->tooltip = favorite->toggled ? "Прибрати з обраного" : "Додати до обраного";
        favorite->invalidate();
    }
    void toggleFavorite(const string& path)
    {
        if (path == base::trashDir()) return;
        bool changed = base::Prefs("files").update("favorites", [path](string* value) {
            auto paths = base::Prefs::parseList(*value);
            auto it = std::find(paths.begin(), paths.end(), path);
            if (it == paths.end()) paths.push_back(path);
            else paths.erase(it);
            *value = base::Prefs::formatList(paths);
            return true;
        });
        if (!changed) error("Не вдалося зберегти обране.");
        loadPlaces();
    }
    void loadPlaces()
    {
        sync = true;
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
        auto saved = base::Prefs("files").getList("favorites");
        if (!saved.empty()) {
            pins.push_back({"", "Закріплені папки", ""});
            for (auto& path : saved)
                if (!path.empty() && path[0] == '/') pins.push_back({path, label(path), "star"});
        }
        vector<ListItem> items;
        for (auto& pin : pins) {
            ListItem row;
            row.header = pin.path.empty();
            row.title = pin.title;
            if (!row.header) row.icon = Icon("symbols/" + pin.icon);
            items.push_back(row);
        }
        places->setItems(std::move(items));
        places->clearSelection();
        for (int i = 0; i < int(pins.size()); i++)
            if (!directory.empty() && pins[i].path == directory) places->select(i);
        sync = false;
        updateStar();
    }
    void sidebar()
    {
        places = add<ListView>();
        places->sidebar = true;
        places->rowHeight = 34;
        places->iconSize = 19;
        loadPlaces();
        auto prefs = std::make_shared<base::Prefs>("files");
        if (int fd = prefs->watchFd(); fd >= 0)
            prefWatch = watchFd(fd, true, false, [this, prefs] {
                if (prefs->reload()) loadPlaces();
            });
        places->itemMenu = [this](int i) {
            Menu m;
            if (i < 0 || i >= int(pins.size()) || pins[i].path.empty()) return m;
            string path = pins[i].path;
            m.items.emplace_back("Відкрити в новому вікні", [this, path] { another(path); });
            if (pins[i].icon == "star")
                m.items.emplace_back("Відкріпити", [this, path] { toggleFavorite(path); });
            m.items.emplace_back("Властивості", [this, path] { actions.properties(path); });
            return m;
        };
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
        address->setText(directory);
        address->setVisible(true);
        address->focus();
        address->selectAll();
        invalidate();
    }
    void leaveAddress()
    {
        address->setVisible(false);
        host->setFocus(list());
        invalidate();
    }
    void openAddress(string path)
    {
        if (path.empty()) return leaveAddress();
        if (path == "~") path = base::homeDir();
        if (base::startsWith(path, "~/")) path = pathJoin(base::homeDir(), path.substr(2));
        if (path[0] != '/') path = pathJoin(directory, path);
        path = base::pathNormalize(path);
        if (!base::exists(path)) return error("Об’єкт не знайдено.\n" + path);
        leaveAddress();
        revealPath(path);
    }
    void stopSearch()
    {
        if (searchTask) searchTask->store(true);
        searchTask.reset();
        results.clear();
        pendingSearch = limited = deep = false;
        cancelBtn->setVisible(actions.cancellable());
    }
    void clearQuery()
    {
        stopSearch();
        query.clear();
        filter->setText("");
        read(directory, true);
        list()->focus();
    }
    void findBelow()
    {
        if (query.empty() || trash()) {
            if (!shown.empty()) {
                list()->focus();
                list()->select(0);
            }
            return;
        }
        stopSearch();
        deep = pendingSearch = true;
        cancelBtn->setVisible(true);
        show();
        auto stop = searchTask = std::make_shared<std::atomic_bool>(false);
        auto matches = std::make_shared<vector<Item>>();
        auto truncated = std::make_shared<bool>(false);
        std::weak_ptr<int> guard = alive;
        // Never walk through shortcuts or into device nodes. The next
        // keystroke cancels the worker, including a stale completion.
        runAsync([matches, stop, truncated, dir = directory, key = query, hidden = hidden] {
            Paths dirs{dir};
            int count = 0;
            for (size_t k = 0; k < dirs.size() && !stop->load(); k++) {
                string here = dirs[k];
                vector<base::DirEntry> entries;
                if (!base::listDir(here, &entries, hidden)) continue;
                for (auto& e : entries) {
                    if (stop->load()) return;
                    if (++count > 16000 || matches->size() >= 500) {
                        *truncated = true;
                        return;
                    }
                    string path = e.path(here);
                    bool app = e.directory && base::endsWith(path, ".miniapp");
                    if (e.directory && !app && !e.link && path != "/dev" && path != base::trashDir())
                        dirs.push_back(path);
                    if (!base::matches(e.name, key) && !(e.directory && base::matches(label(path), key))) continue;
                    Item item;
                    item.title = e.directory ? label(path) : e.name;
                    item.path = path;
                    item.dir = e.directory;
                    item.modified = e.st.st_mtime;
                    item.size = e.st.st_size;
                    item.app = app;
                    item.kind = e.directory ? "folder" : base::fileType(path, false).kind;
                    matches->push_back(std::move(item));
                }
            }
        }, [this, matches, guard, stop, truncated] {
            if (guard.expired() || stop->load()) return;
            pendingSearch = false;
            limited = *truncated;
            results = std::move(*matches);
            for (auto& item : results) item.icon = Icon::forFile(item.path, item.dir);
            show();
            if (!shown.empty()) list()->select(0);
            list()->focus();
        });
    }
    void togglePreview()
    {
        inspector = !inspector;
        previewBtn->toggled = inspector;
        previewBtn->invalidate();
        base::Prefs("files").set("preview", inspector);
        relayout();
        invalidate();
    }
    void breadcrumbs(Painter& p)
    {
        crumbs.clear();
        auto& t = theme();
        float right = bounds().w - 92;
        Rect area{side + 10, 6, right - side - 10, trail - 12};
        p.fill(area, 10, t.field);
        p.stroke(area, 10, 1, t.separator);
        if (address->visible()) return;
        auto font = t.bodyStrong;
        vector<string> paths;
        for (string path = directory; !path.empty() && paths.size() < 64; path = pathParent(path)) {
            paths.push_back(path);
            if (path == "/") break;
        }
        float space = area.w - 14;
        for (auto& path : paths) {
            float width = std::min(172.f, font.width(label(path)) + 21);
            if (!crumbs.empty() && space < width) break;
            width = std::min(width, space);
            crumbs.push_back({path, {0, area.y + 1, width, area.h - 2}});
            space -= width + 13;
        }
        float x = area.x + 5;
        for (int i = int(crumbs.size()) - 1; i >= 0; i--) {
            auto& c = crumbs[i];
            c.rect.x = x;
            p.text(label(c.path), c.rect.inset({3, 0}), font, i ? t.textSecondary : t.text, TextAlign::Center);
            if (i) p.icon("symbols/chevron-right", {c.rect.right(), 15, 12, 12}, t.textTertiary);
            x = c.rect.right() + 13;
        }
    }
    void details(Painter& p)
    {
        Rect area = inspectorBounds();
        if (!p.visible(area)) return;
        auto& t = theme();
        p.vline(area.x, area.y, area.h, t.separator);
        int i = list()->current();
        if (!inside(i) || !list()->selected().count(i)) {
            p.text("Виберіть об’єкт", area, t.body, t.textSecondary, TextAlign::Center);
            return;
        }
        auto& item = shown[i];
        Rect box{area.x + 16, area.y + 12, area.w - 32, std::min(142.f, area.h * .35f)};
        if (auto image = preview(i))
            p.imageFit(image, box, 9);
        else
            p.icon(item.icon, box.centered({std::min(92.f, box.h), std::min(92.f, box.h)}));
        Rect line{box.x, box.bottom() + 9, box.w, 24};
        p.text(item.title, line, t.bodyStrong, t.text, TextAlign::Center, true);
        string detail = item.dir ? (item.app ? "Програма" : "Папка") : base::humanSize(item.size);
        p.text(detail, line.offset(0, 25), t.body, t.textSecondary, TextAlign::Center);
        p.text(base::formatDateShort(item.modified), line.offset(0, 48), t.body, t.textSecondary, TextAlign::Center);
        p.text(base::pathDisplay(pathParent(item.path)), line.offset(0, 71), t.caption,
               t.textSecondary, TextAlign::Center, true);
        if ((item.kind == "text" || item.kind == "code") && item.size <= 65536) {
            Rect excerpt{box.x, line.y + 110, box.w, area.bottom() - line.y - 119};
            if (excerpt.h < 32 || !p.visible(excerpt)) return;
            requestText(item.path);
            if (textPath == item.path && !textPreview.empty()) {
                p.clip(excerpt);
                p.textBox(textPreview, excerpt, t.body, t.textSecondary, TextAlign::Left, 8);
            }
        }
    }

public:
    explicit Files(Window* w) : host(w), actions(w)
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
            stopSearch();
            query = s;
            show();
        };
        filter->onCancel = [this] { clearQuery(); };
        filter->onSubmit = [this](const string&) { findBelow(); };
        filter->tooltip = "Enter шукає також у підпапках";
        address = add<TextField>();
        address->setVisible(false);
        address->onSubmit = [this](const string& s) { openAddress(s); };
        address->onCancel = [this] { leaveAddress(); };
        favorite = add<Button>(Icon("symbols/star"), "Додати до обраного", [this] { toggleFavorite(directory); });
        inspector = base::Prefs("files").getBool("preview", false);
        previewBtn = add<Button>(Icon("symbols/sidebar-right"), "Перегляд  Alt+P", [this] { togglePreview(); });
        previewBtn->toggled = inspector;
        cancelBtn = add<Button>(Icon("symbols/close-circle"), "Скасувати", [this] {
            if (actions.cancellable()) actions.cancel();
            else if (deep) clearQuery();
        });
        cancelBtn->setVisible(false);
        actions.onChange = [this](const string& path) {
            if (!path.empty() && pathParent(path) == directory && !query.empty()) clearQuery();
            else refresh();
            if (!path.empty()) {
                select(path);
                host->setFocus(list());
            }
        };
        actions.onProgress = [this] {
            cancelBtn->setVisible(deep || actions.cancellable());
            invalidate({0, bounds().h - bottom, bounds().w, bottom});
        };
        clipboard::onChange = [this] {
            if (!clipboard::has("application/x-minios-cut-files")) {
                cut.clear();
                grid->invalidate();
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
        grid->info = [this](int i) {
            return deep ? base::pathName(pathParent(shown[i].path)) : string();
        };
        grid->iconSize = 70;
        grid->cell = {116, 115};
        grid->item = [this](int i) {
            auto& item = shown[i];
            bool dim = std::find(cut.begin(), cut.end(), item.path) != cut.end() || pathName(item.path)[0] == '.';
            return GridView::Item{item.title, item.icon, preview(i), dim};
        };
        setGrid(base::Prefs("files").getBool("grid", true));
        w->addShortcut("Alt+Left", [this] { history(-1); });
        w->addShortcut("Alt+Right", [this] { history(1); });
        w->addShortcut("Alt+Up", [this] { go(pathParent(directory)); });
        w->addShortcut("Ctrl+L", [this] { switchTo(); });
        w->addShortcut("Alt+D", [this] { switchTo(); });
        w->addShortcut("Ctrl+D", [this] { toggleFavorite(directory); });
        w->addShortcut("Alt+P", [this] { togglePreview(); });
        w->addShortcut("Ctrl+Shift+E", [this] { another(directory); });
        w->addShortcut("Ctrl+Shift+T", [this] { console(directory); });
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
            refresh();
        });
        w->addShortcut("Ctrl+Shift+N", [this] { create(true); });
        w->addShortcut("Ctrl+N", [this] { create(false); });
        w->onClose = [this] { return !actions.busy(); };
        Application::get().setMenus(
            {{"Файл",
              vector<MenuItem>{
                  {"Нове вікно", [this] { another(directory); }, "Ctrl+Shift+E"},
                  {"Нова папка…", [this] { create(true); }, "Ctrl+Shift+N"},
                  {"Новий документ…", [this] { create(false); }, "Ctrl+N"},
                  MenuItem::line(),
                  {"Відкрити", [this] { open(list()->current()); }},
                  MenuItem("Стиснути в ZIP", [this] { compress(); }, "Ctrl+Alt+Z")
                      .enableIf([this] { return !trash() && !list()->selected().empty(); }),
                  MenuItem("Розпакувати сюди", [this] { unpack(); }, "Ctrl+Alt+X")
                      .enableIf([this] { return canUnpack(); }),
                  {"Перейменувати…", [this] { renameSelected(); }, "F2"},
                  {"Властивості", [this] { info(list()->current()); }},
                  {"До кошика", [this] { toTrash(selected()); }, "Delete"},
                  MenuItem("Відновити", [this] { restore(); }).enableIf([this] { return trash(); }),
                  MenuItem("Спорожнити кошик…", [this] { empty(); }).enableIf([this] { return trash(); })}},
             {"Редагування", vector<MenuItem>{MenuItem("Скасувати дію", [this] { actions.undo(); })
                                                  .enableIf([this] { return actions.canUndo(); }),
                                              {"Скопіювати", [this] { copy(false); }, "Ctrl+C"},
                                              {"Вирізати", [this] { copy(true); }, "Ctrl+X"},
                                              {"Вставити", [this] { paste(); }, "Ctrl+V"}}},
             {"Перехід", vector<MenuItem>{{"Перейти до папки…", [this] { switchTo(); }, "Ctrl+L"},
                                          {"Термінал у цій папці", [this] { console(directory); }, "Ctrl+Shift+T"},
                                          {"Додати до обраного", [this] { toggleFavorite(directory); }, "Ctrl+D"},
                                          {"Панель перегляду", [this] { togglePreview(); }, "Alt+P"},
                                          {"Домівка", [this] { go(base::homeDir()); }},
                                          {"Кошик", [this] { go(base::trashDir()); }}}}});
    }
    ~Files() override
    {
        alive.reset();
        if (searchTask) searchTask->store(true);
        if (prefWatch) unwatchFd(prefWatch);
        clipboard::onChange = {};
    }
    void revealPath(const string& path)
    {
        if (base::isDirectory(path))
            go(path);
        else {
            go(pathParent(path));
            select(path);
            if (base::fileType(path, false).kind == "image") picture(host, path);
            else if (FileActions::isArchive(path)) inspectArchive(host, path, actions);
        }
        if (directory.empty()) go(base::homeDir());
    }
    void arrange() override
    {
        auto b = bounds();
        places->setFrame({8, 9, side - 16, b.h - 18});
        Rect content{side, trail, b.w - side - previewWidth(), b.h - bottom - trail};
        address->setFrame({side + 10, 6, b.w - side - 102, 30});
        favorite->setFrame({b.w - 86, 5, 36, 32});
        previewBtn->setFrame({b.w - 46, 5, 36, 32});
        cancelBtn->setFrame({b.w - 39, b.h - bottom + 1, 31, bottom - 2});
        grid->setFrame(content);
        table->setFrame(content);
    }
    void paint(Painter& p) override
    {
        auto b = bounds();
        p.fill({side, 0, b.w - side, b.h}, theme().content);
        if (p.visible({side, 0, b.w - side, trail})) breadcrumbs(p);
        p.save();
        details(p);
        p.restore();
        p.hline(side, trail - 1, b.w - side, theme().separator);
        p.hline(side, b.h - bottom, b.w - side, theme().separator);
        if (!p.visible({side, b.h - bottom, b.w - side, bottom})) return;
        string n = std::to_string(shown.size());
        string summary = "Об’єктів  " + n;
        if (!list()->selected().empty())
            summary = "Вибрано  " + std::to_string(list()->selected().size()) + " / " + n;
        if (deep) summary = pendingSearch ? "Пошук…" : "Збігів  " + n + (limited ? " +" : "");
        if (actions.busy()) summary = actions.status();
        float end = b.w - (cancelBtn->visible() ? 44 : 15);
        float width = std::min((b.w - side) * .65f, theme().body.width(summary) + 8);
        string path = base::pathDisplay(directory);
        if (deep) path = "Усі підпапки  ·  " + path;
        p.text(path, {side + 16, b.h - bottom, end - width - side - 24, bottom}, theme().body,
               theme().textSecondary, TextAlign::Left, true);
        p.text(summary, {end - width, b.h - bottom, width, bottom}, theme().body, theme().textSecondary,
               TextAlign::Right);
    }
    bool mouseDown(const MouseEvent& e) override
    {
        if (e.button == 4 || e.button == 5) {
            history(e.button == 4 ? -1 : 1);
            return true;
        }
        if (e.pos.x < side || e.pos.y >= trail || e.button != 1) return false;
        for (auto& step : crumbs)
            if (step.rect.contains(e.pos) && step.path != directory) {
                go(step.path);
                return true;
            }
        switchTo();
        return true;
    }
    Cursor cursorAt(Point p) override
    {
        if (p.y < trail && p.x > side) return Cursor::Hand;
        return Cursor::Arrow;
    }
    void paintOver(Painter& p) override
    {
        if (!shown.empty()) return;
        auto area = grid->frame();
        p.icon(query.empty() ? "symbols/folder" : "symbols/search", area.centered({46, 46}).offset(0, -30),
               theme().textTertiary);
        p.text(pendingSearch ? "Пошук у підпапках…" :
               query.empty() ? (trash() ? "Кошик порожній" : "Папка порожня") : "Нічого не знайдено",
               area.offset(0, 15), theme().headline, theme().textSecondary, TextAlign::Center);
    }
};
}
void install(Application& app)
{
    auto area = app.workArea();
    auto* w = Window::create({.title = "Файли",
                              .size = {std::min(960.f, area.w - 60), std::min(600.f, area.h - 42)},
                              .minSize = {612, 365},
                              .style = WindowStyle::Unified,
                              .autosave = "files"});
    auto* view = w->setContent<Files>(w);
    auto open = [w, view](const Paths& paths) {
        // A modal archive inspector must have a registered parent on launch.
        w->show();
        w->activate();
        view->revealPath(paths.empty() ? base::homeDir() : paths.front());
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
