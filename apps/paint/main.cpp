#include "studio.h"
#include <cerrno>
#include <cstdlib>
#include <cstdio>

namespace paint
{
namespace
{
const vector<string> formats = {"png", "jpg", "jpeg", "bmp"};
string encode(const gfx_surface* s, const string& extension)
{
    void* bytes = nullptr;
    size_t n = 0;
    bool ok = false;
    if (extension == "jpg" || extension == "jpeg") ok = gfx_image_encode_jpeg(s, 93, &bytes, &n);
    if (extension == "png") ok = gfx_image_encode_png(s, &bytes, &n);
    if (extension == "bmp") ok = gfx_image_encode_bmp(s, &bytes, &n);
    string data;
    if (ok) data.assign(static_cast<char*>(bytes), n);
    free(bytes);
    return data;
}
bool unchanged(const string& file, const struct stat& stamp)
{
    struct stat now{};
    return stat(file.c_str(), &now) == 0 && now.st_dev == stamp.st_dev && now.st_ino == stamp.st_ino &&
           now.st_size == stamp.st_size && now.st_mtim.tv_sec == stamp.st_mtim.tv_sec &&
           now.st_mtim.tv_nsec == stamp.st_mtim.tv_nsec;
}
}

void Studio::problem()
{
    showError(host, "Paint", "Не вистачає пам’яті для цієї дії. Спробуйте менше зображення.");
}
void Studio::update(bool fit)
{
    if (fit) {
        zoom = 0;
        pan = {};
        resetSelection();
    }
    constrain();
    auto title = path.empty() ? "Малюнок" : base::pathName(path);
    host->setTitle(saving ? title + "  ·  Збереження…" : title);
    host->setModified(doc.changed() || bool(floating));
    undoButton->setEnabled(doc.canUndo() || bool(floating));
    redoButton->setEnabled(doc.canRedo() && !floating);
    cropButton->setEnabled(!gfx_rect_empty(selection));
    invalidate();
}

void Studio::load(const string& file)
{
    string bytes;
    if (!base::readFile(file, &bytes, 40 << 20)) {
        showError(host, "Не вдалося прочитати файл", base::errorText(errno));
        return;
    }
    if (!doc.decode(bytes.data(), bytes.size(), true)) {
        showError(host, "Не вдалося відкрити", "Виберіть зображення PNG, JPEG або BMP до 8 мегапікселів.");
        return;
    }
    path = file;
    stat(path.c_str(), &stamp);
    base::addRecent(path);
    update(true);
}

void Studio::write(const string& file, bool close)
{
    if (saving || !doc.image()) return;
    string ext = base::pathExtension(file);
    if (std::find(formats.begin(), formats.end(), ext) == formats.end()) {
        showError(host, "Невідомий формат", "Вкажіть розширення .png, .jpg або .bmp.");
        return;
    }
    saving = true;
    closeAfter = close;
    update();
    auto error = std::make_shared<string>();
    std::weak_ptr<int> guard = life;
    // Editing starts a new surface, so even a long export cannot race a brush.
    runAsync([file, ext, error, image = doc.snapshot()] {
        string data = encode(image.get(), ext);
        if (data.empty()) *error = "Не вдалося закодувати зображення.";
        else if (!base::writeFile(file, data)) *error = base::errorText(errno);
    }, [this, guard, error, file, version = doc.revision()] {
        if (guard.expired()) return;
        saving = false;
        if (error->empty()) {
            path = file;
            stat(file.c_str(), &stamp);
            base::addRecent(file);
            doc.markSaved(version);
        }
        update();
        if (!error->empty()) showError(host, "Не вдалося зберегти", *error);
        else if (closeAfter) host->close();
    });
}

void Studio::save(bool as, bool close)
{
    if (drawing || saving || !place()) return;
    if (!as && !path.empty()) {
        if (unchanged(path, stamp)) {
            write(path, close);
            return;
        }
        showAlert(host, {.title = "Файл змінився на диску",
                         .message = "Можна зберегти окрему копію або замінити файл.",
                         .buttons = {"Скасувати", "Зберегти як…", "Замінити"}, .cancel = 0, .destructive = true},
                  [this, close](int n, bool) {
                      if (n == 1) save(true, close);
                      if (n == 2) write(path, close);
                  });
        return;
    }
    string where = path.empty() ? base::userDir("Pictures") : base::pathParent(path);
    base::makeDirs(where);
    string name = path.empty() ? base::uniqueName(where, "Малюнок.png") : base::pathName(path);
    showFileDialog(host, {.title = "Зберегти зображення", .directory = where, .name = name,
                          .extensions = formats, .save = true}, [this, close](const vector<string>& files) {
        if (!files.empty()) write(files.front(), close);
    });
}

bool Studio::close()
{
    if (saving) {
        closeAfter = true;
        return false;
    }
    if (discard || (!doc.changed() && !floating)) return true;
    if (question) return false;
    drawing = false;
    question = true;
    showAlert(host, {.title = "Зберегти зміни?",
                     .message = path.empty() ? "Малюнок" : base::pathName(path),
                     .buttons = {"Скасувати", "Не зберігати", "Зберегти"}, .cancel = 0},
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

void Studio::spawn(const vector<string>& files)
{
    auto result = base::launchApp("paint", files);
    if (!result.ok) showError(host, "Paint", result.error);
}
void Studio::choose()
{
    showFileDialog(host, {.directory = path.empty() ? base::userDir("Pictures") : base::pathParent(path),
                          .extensions = formats}, [this](const vector<string>& files) {
        if (files.empty()) return;
        if (path.empty() && !doc.changed() && !floating && !saving) load(files.front());
        else spawn(files);
    });
}
void Studio::resizePicture(bool scale)
{
    if (drawing || !place()) return;
    askText(host, scale ? "Змінити розмір зображення" : "Розмір полотна", "Ширина x висота у пікселях",
            base::format("%d x %d", doc.width(), doc.height()), [this, scale](bool ok, const string& value) {
                if (!ok) return;
                int w = 0, h = 0;
                char tail;
                if (sscanf(value.c_str(), " %5d x %5d %c", &w, &h, &tail) != 2 || !Document::accepts(w, h)) {
                    showError(host, "Перевірте розмір", "Наприклад, 1024 x 768. Максимум 8 мегапікселів.");
                    return;
                }
                if (!doc.resize(w, h, scale)) problem();
                update(true);
            });
}
void Studio::colors()
{
    showColorPicker(host, color, [this](Color c) {
        color = c | 0xff000000;
        if (tool == Erase || tool == Picker) tool = Pen;
        invalidate();
    });
}

void Studio::resetSelection()
{
    selection = {};
    floating = {};
    origin = {};
    moving = false;
}
Image Studio::extract() const
{
    if (floating) return floating;
    auto r = selection;
    if (gfx_rect_empty(r)) r = {0, 0, doc.width(), doc.height()};
    auto* s = gfx_surface_create(r.w, r.h);
    if (s) gfx_copy(s, 0, 0, doc.image(), r);
    return Image(s);
}
bool Studio::place()
{
    if (floating) {
        if (!doc.begin()) {
            problem();
            return false;
        }
        if (!gfx_rect_empty(origin)) gfx_clear(doc.surface(), origin, 0xffffffff);
        gfx_over(doc.surface(), selection.x, selection.y, floating.surface(),
                 {0, 0, floating.width(), floating.height()}, 255);
    }
    resetSelection();
    return true;
}
void Studio::copy(bool cut)
{
    if (drawing) return;
    auto image = extract();
    if (!image) return problem();
    auto bytes = encode(image.surface(), "png");
    if (bytes.empty()) return problem();
    DataBundle data;
    data.set("image/png", std::move(bytes));
    clipboard::set(std::move(data));
    if (cut) clear();
}
void Studio::paste()
{
    if (drawing || !place()) return;
    if (!clipboard::has("image/png")) {
        showError(host, "Немає зображення", "Скопіюйте ділянку в Paint або зробіть знімок екрана.");
        return;
    }
    std::weak_ptr<int> guard = life;
    clipboard::get("image/png", [guard, this](string data) {
        if (guard.expired() || drawing) return;
        const char* type = nullptr;
        int w = 0, h = 0;
        if (!gfx_image_info(data.data(), data.size(), &w, &h, &type) || !Document::accepts(w, h)) {
            showError(host, "Paint", "У буфері немає підтримуваного зображення до 8 мегапікселів.");
            return;
        }
        if (path.empty() && !doc.changed() && !saving) {
            if (!doc.decode(data.data(), data.size(), false)) return problem();
            update(true);
            return;
        }
        auto pic = Image::decode(data.data(), data.size());
        if (!pic || pic.width() != w || pic.height() != h) return problem();
        floating = pic;
        selection = {std::max(0, (doc.width() - w) / 2), std::max(0, (doc.height() - h) / 2), w, h};
        tool = Select;
        update();
    });
}
void Studio::clear()
{
    if (drawing) return;
    if (!floating || !gfx_rect_empty(origin)) {
        if (!doc.begin()) return problem();
        auto r = floating ? origin : selection;
        if (gfx_rect_empty(r)) r = {0, 0, doc.width(), doc.height()};
        gfx_clear(doc.surface(), r, 0xffffffff);
    }
    resetSelection();
    update();
}
void Studio::crop()
{
    if (drawing || gfx_rect_empty(selection)) return;
    auto r = selection;
    if (!place()) return;
    if (!doc.crop(r)) return problem();
    update(true);
}
void Studio::history(bool redo)
{
    if (drawing) return;
    int w = doc.width(), h = doc.height();
    if (!floating) {
        if (redo) doc.redo();
        else doc.undo();
    }
    resetSelection();
    update(w != doc.width() || h != doc.height());
}

void Studio::menus()
{
    auto transform = [this](bool rotate) {
        if (drawing || !place()) return;
        if (!doc.transform(rotate)) problem();
        update(true);
    };
    Application::get().setMenus({
        {"Файл", vector<MenuItem>{{"Створити", [this] { spawn(); }, "Ctrl+N"},
                                   {"Відкрити…", [this] { choose(); }, "Ctrl+O"},
                                   {"Зберегти", [this] { save(); }, "Ctrl+S"},
                                   {"Зберегти як…", [this] { save(true); }, "Ctrl+Shift+S"},
                                   MenuItem::line(), {"Закрити", [this] { host->close(); }, "Ctrl+W"}}},
        {"Редагування", vector<MenuItem>{
            MenuItem("Скасувати", [this] { history(false); }, "Ctrl+Z")
                .enableIf([this] { return doc.canUndo() || bool(floating); }),
            MenuItem("Повторити", [this] { history(true); }, "Ctrl+Y")
                .enableIf([this] { return doc.canRedo() && !floating; }),
            MenuItem::line(),
            {"Вирізати", [this] { copy(true); }, "Ctrl+X"},
            {"Скопіювати", [this] { copy(false); }, "Ctrl+C"},
            {"Вставити", [this] { paste(); }, "Ctrl+V"},
            {"Виділити все", [this] {
                if (drawing || !place()) return;
                tool = Select;
                selection = {0, 0, doc.width(), doc.height()};
                update();
            }, "Ctrl+A"},
            {"Очистити", [this] { clear(); }, "Delete"}}},
        {"Зображення", vector<MenuItem>{
            MenuItem("Обрізати до виділення", [this] { crop(); }, "Ctrl+Shift+X")
                .enableIf([this] { return !gfx_rect_empty(selection); }),
            {"Змінити розмір…", [this] { resizePicture(true); }, "Ctrl+Alt+I"},
            {"Розмір полотна…", [this] { resizePicture(false); }, "Ctrl+E"},
            {"Повернути на 90°", [transform] { transform(true); }, "Ctrl+R"},
            {"Віддзеркалити", [transform] { transform(false); }},
            {"Вибрати колір…", [this] { colors(); }, "Ctrl+K"}}},
        {"Вигляд", vector<MenuItem>{{"Збільшити", [this] { magnify(1, work().center()); }, "Ctrl+="},
                                    {"Зменшити", [this] { magnify(-1, work().center()); }, "Ctrl+-"},
                                    {"Умістити у вікні", [this] { magnify(0, {}); }, "Ctrl+0"},
                                    {"Справжній розмір", [this] { zoom = 1; pan = {}; update(); }, "Ctrl+1"}}}});
}

Studio::Studio(Window* w) : host(w)
{
    focusable = true;
    host->onClose = [this] { return close(); };
    auto* left = host->toolbarLeft();
    left->add<Button>(Icon("symbols/folder-open"), "Відкрити", [this] { choose(); });
    left->add<Button>(Icon("symbols/save"), "Зберегти", [this] { save(); });
    auto* right = host->toolbarRight();
    cropButton = right->add<Button>(Icon("symbols/crop"), "Обрізати виділене", [this] { crop(); });
    undoButton = right->add<Button>(Icon("symbols/undo"), "Скасувати", [this] { history(false); });
    redoButton = right->add<Button>(Icon("symbols/redo"), "Повторити", [this] { history(true); });
    menus();
}

void Studio::show(const string& file)
{
    host->show();
    host->setFocus(this);
    if (!file.empty()) load(file);
    if (!doc.image()) problem();
    update();
}

int Studio::dragOver(const DragEvent& e)
{
    return e.data && e.data->has("text/uri-list") && (e.offered & DropCopy) ? DropCopy : DropNone;
}
int Studio::dropped(const DragEvent& e)
{
    if (!dragOver(e)) return DropNone;
    auto paths = e.data->filePaths();
    if (paths.empty()) return DropNone;
    if (path.empty() && !doc.changed() && !floating && !saving) load(paths.front());
    else spawn({paths.front()});
    return DropCopy;
}
}  // namespace paint

int main(int argc, char** argv)
{
    using namespace mk;
    Application app("paint", argc, argv);
    auto start = [&app](const std::vector<std::string>& files) {
        auto area = app.workArea();
        auto* w = Window::create({.title = "Paint",
                                  .size = {std::min(area.w - 48, 956.f), std::min(area.h - 36, 618.f)},
                                  .minSize = {520, 310}, .style = WindowStyle::Unified, .autosave = "paint"});
        w->setContent<paint::Studio>(w)->show(files.empty() ? "" : files.front());
    };
    app.onLaunch = [start] { start({}); };
    app.onOpen = start;
    return app.run();
}
