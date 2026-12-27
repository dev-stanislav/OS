// The open and save panels: places at the left, a sortable list of the
// directory, a path control, new folder, file type filter.
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>

#include "dialogs.h"

namespace mk {

namespace {

// Breadcrumbs: every part of the path is a button.
class PathBar : public View {
public:
    std::function<void(const std::string&)> onOpen;
    void setPath(const std::string& path)
    {
        parts_.clear();
        std::string home = base::homeDir(), at = path;
        while (!at.empty()) {
            bool isHome = at == home;
            parts_.insert(parts_.begin(), {at == "/" ? "MiniOS" : isHome ? base::pathName(home) : base::pathName(at), at,
                                           at == "/" ? "symbols/disk" : isHome ? "symbols/home" : ""});
            if (at == "/" || isHome) break;
            at = base::pathParent(at);
        }
        hot_ = -1;
        invalidate();
    }
    Size measure(Size available) override { return {std::min(available.w, 400.0f), theme().controlHeight}; }
    void paint(Painter& p) override
    {
        const Theme& t = theme();
        place();
        for (size_t i = first_; i < parts_.size(); i++) {
            const Part& part = parts_[i];
            bool last = i + 1 == parts_.size();
            if (static_cast<int>(i) == hot_) p.fill(part.rect, t.radius, pressed_ == hot_ ? t.pressed : t.hover);
            float x = part.rect.x + 7;
            if (part.icon[0]) {
                p.icon(part.icon, {x, part.rect.y + (part.rect.h - 14) / 2, 14, 14}, t.textSecondary);
                x += 14 + 6;
            }
            p.text(part.name, {x, part.rect.y, part.rect.right() - x - 6, part.rect.h},
                   last ? t.body.with(Weight::Medium) : t.body,
                   last ? t.text : t.textSecondary);
            if (!last)
                p.icon("symbols/chevron-right", {part.rect.right() + 1, part.rect.y + (part.rect.h - 12) / 2, 12, 12},
                       t.textTertiary);
        }
    }
    void mouseMove(const MouseEvent& e) override { setHot(partAt(e.pos)); }
    void mouseLeave() override { setHot(-1); }
    bool mouseDown(const MouseEvent& e) override
    {
        pressed_ = e.button == 1 ? partAt(e.pos) : -1;
        invalidate();
        return pressed_ >= 0;
    }
    void mouseUp(const MouseEvent& e) override
    {
        int was = pressed_;
        pressed_ = -1;
        invalidate();
        if (was >= 0 && partAt(e.pos) == was && was + 1 < static_cast<int>(parts_.size()) && onOpen)
            onOpen(std::string(parts_[static_cast<size_t>(was)].path));
    }
private:
    struct Part {
        std::string name, path;
        const char* icon;
        Rect rect = {};
    };
    void place()
    {
        // The end of the path is what matters: parts at the front are left out.
        const Theme& t = theme();
        float room = bounds().w;
        first_ = parts_.size();
        std::vector<float> widths(parts_.size());
        while (first_ > 0) {
            const Part& part = parts_[first_ - 1];
            float w = std::min(t.body.with(Weight::Medium).width(part.name), 200.0f) + 14 + (part.icon[0] ? 20 : 0);
            if (first_ < parts_.size() && w + 14 > room) break;
            widths[first_ - 1] = std::min(w, bounds().w);
            room -= w + 14;
            first_--;
        }
        float x = 0;
        for (size_t i = first_; i < parts_.size(); i++) {
            parts_[i].rect = {x, 0, widths[i], bounds().h};
            x += widths[i] + 14;
        }
    }
    int partAt(Point p) const
    {
        for (size_t i = first_; i < parts_.size(); i++)
            if (parts_[i].rect.contains(p)) return static_cast<int>(i);
        return -1;
    }
    void setHot(int i)
    {
        if (i == hot_) return;
        hot_ = i;
        invalidate();
    }
    std::vector<Part> parts_;
    size_t first_ = 0;
    int hot_ = -1, pressed_ = -1;
};

// The panel; owned by its window.
class FilePanel : public VStack {
public:
    FilePanel(Window* window, FileDialogOptions options);
    void start();
    bool shortcut(const KeyEvent& e);
    std::shared_ptr<std::vector<std::string>> result = std::make_shared<std::vector<std::string>>();
private:
    struct Place { std::string name, path, icon; };
    void buildPlaces();
    void go(const std::string& path, bool remember = true);
    void read();
    void show(std::vector<base::DirEntry> entries);
    void sort();
    void updateButton();
    bool accepted(const base::DirEntry& e) const;
    bool usable(int row) const;
    void accept();
    void finish(std::vector<std::string> paths);
    void newFolder();
    void trySave(std::string name);
    std::string selectedName() const;

    Window* window_;
    uint32_t windowId_;
    FileDialogOptions options_;
    std::vector<Place> places_;
    std::string directory_;
    std::vector<std::string> history_;
    std::vector<base::DirEntry> entries_, all_;
    std::string wanted_;                        // name to select after reading
    int generation_ = 0;
    bool hidden_ = false, everything_ = false;
    PathBar* path_ = nullptr;
    Button *back_ = nullptr, *ok_ = nullptr;
    ListView* sidebar_ = nullptr;
    TableView* table_ = nullptr;
    TextField* name_ = nullptr;
    Label* status_ = nullptr;
    std::unique_ptr<FileWatch> watch_;
};

std::string& lastDirectory()
{
    static auto* path = new std::string;
    return *path;
}

FilePanel::FilePanel(Window* window, FileDialogOptions options)
    : VStack(0), window_(window), windowId_(window->d->id), options_(std::move(options))
{
    for (std::string& e : options_.extensions) {
        e = base::lower(e);
        while (!e.empty() && (e[0] == '.' || e[0] == '*')) e.erase(0, 1);
    }
    if (options_.save) {
        auto* row = add<HStack>(8.0f, Insets(16, 14, 16, 0));
        row->add<Label>(tr("Name:"));
        name_ = row->add<TextField>(options_.name);
        name_->layout.grow = 1;
        name_->name = "name";
        name_->onChange = [this](const std::string&) { updateButton(); };
        name_->onSubmit = [this](const std::string&) { accept(); };
        name_->accepts = [](const std::string& s) {
            return s.find('\0') == std::string::npos && s.find('\n') == std::string::npos;
        };
    }
    auto* tools = add<HStack>(6.0f, Insets(16, 12, 16, 10));
    back_ = tools->add<Button>("symbols/chevron-left", tr("Back"), [this] {
        if (history_.empty()) return;
        std::string to = history_.back();
        history_.pop_back();
        go(to, false);
    });
    back_->name = "back";
    path_ = tools->add<PathBar>();
    path_->layout.grow = 1;
    path_->onOpen = [this](const std::string& to) { go(to); };
    auto* folder = tools->add<Button>("symbols/folder-new", tr("New folder"), [this] { newFolder(); });
    folder->name = "newfolder";

    add<Separator>();
    auto* middle = add<HStack>(0.0f);
    middle->align = Align::Stretch;
    middle->layout.grow = 1;
    sidebar_ = middle->add<ListView>();
    sidebar_->sidebar = true;
    sidebar_->layout.width = 172;
    sidebar_->name = "places";
    middle->add<Separator>(Axis::Vertical);
    table_ = middle->add<TableView>();
    table_->layout.grow = 1;
    table_->name = "files";
    table_->selectionMode = options_.multiple && !options_.save ? Selection::Multiple : Selection::Single;
    table_->setColumns({{tr("Name"), 260, 120, TextAlign::Left, true, true},
                        {tr("Size"), 80, 60, TextAlign::Right, true, false},
                        {tr("Modified"), 150, 90, TextAlign::Left, true, false}});
    table_->setSort(0, true);
    table_->count = [this] { return static_cast<int>(entries_.size()); };
    table_->text = [this](int row, int column) -> std::string {
        const base::DirEntry& e = entries_[static_cast<size_t>(row)];
        if (column == 0) return e.name;
        if (column == 1) return e.directory ? "\u2014" : base::humanSize(static_cast<uint64_t>(e.st.st_size));
        return base::formatDateShort(static_cast<int64_t>(e.st.st_mtime));
    };
    table_->icon = [this](int row, int column) -> Icon {
        if (column != 0) return {};
        const base::DirEntry& e = entries_[static_cast<size_t>(row)];
        return Icon::forFile(e.path(directory_), e.directory);
    };
    table_->color = [this](int row, int) -> Color { return usable(row) ? 0 : theme().textDisabled; };
    table_->searchText = [this](int row) { return entries_[static_cast<size_t>(row)].name; };
    table_->onSort = [this](int, bool) {
        wanted_ = selectedName();
        sort();
    };
    table_->onSelect = [this] {
        int row = table_->current();
        if (options_.save && row >= 0 && row < static_cast<int>(entries_.size()) && !entries_[static_cast<size_t>(row)].directory)
            name_->setText(entries_[static_cast<size_t>(row)].name);
        updateButton();
    };
    table_->onActivate = [this](int row) {
        if (row < 0 || row >= static_cast<int>(entries_.size())) return;
        const base::DirEntry& e = entries_[static_cast<size_t>(row)];
        if (e.directory) go(e.path(directory_));
        else if (usable(row)) accept();
    };
    add<Separator>();

    auto* bottom = add<HStack>(8.0f, Insets(16, 12, 16, 16));
    if (!options_.extensions.empty() && !options_.folders) {
        std::string list;
        for (const std::string& e : options_.extensions) list += (list.empty() ? "*." : ", *.") + e;
        auto* filter = bottom->add<ComboBox>(std::vector<std::string>{list, tr("All files")}, 0, [this](int i) {
            everything_ = i == 1;
            wanted_ = selectedName();
            show(all_);
        });
        filter->layout.maxWidth = 200;
        filter->name = "filter";
    }
    status_ = bottom->add<Label>("", theme().caption);
    status_->secondary = true;
    status_->layout.grow = 1;
    status_->layout.shrink = 1;
    status_->name = "status";
    auto* cancel = bottom->add<Button>(tr("Cancel"), [this] { finish({}); });
    cancel->name = "cancel";
    ok_ = bottom->add<Button>(options_.save ? tr("Save") : options_.folders ? tr("Choose") : tr("Open"), [this] { accept(); },
                              ButtonStyle::Primary);
    ok_->layout.minWidth = 72;
    ok_->name = "ok";
    window_->setDefaultButton(ok_);
    window_->setCancelButton(cancel);

    buildPlaces();
}

void FilePanel::buildPlaces()
{
    std::vector<ListItem> items;
    auto header = [&](const char* title) {
        ListItem i;
        i.title = tr(title);
        i.header = true;
        i.tag = -1;
        items.push_back(std::move(i));
    };
    auto place = [&](std::string title, const std::string& path, const char* icon) {
        if (path.empty() || !base::isDirectory(path)) return;
        ListItem i;
        i.title = std::move(title);
        i.icon = icon;
        i.tag = static_cast<int>(places_.size());
        places_.push_back({i.title, path, icon});
        items.push_back(std::move(i));
    };
    header("Places");
    place(tr("Home"), base::homeDir(), "symbols/home");
    place(tr("Desktop"), base::userDir("Desktop"), "symbols/desktop");
    place(tr("Documents"), base::userDir("Documents"), "symbols/documents");
    place(tr("Downloads"), base::userDir("Downloads"), "symbols/download");
    place(tr("Pictures"), base::userDir("Pictures"), "symbols/pictures");
    place(tr("Music"), base::userDir("Music"), "symbols/music");
    header("Volumes");
    place("MiniOS", "/", "symbols/disk");
    std::vector<base::DirEntry> volumes;
    std::string root = base::rootPath("/Volumes");
    if (base::listDir(root, &volumes))
        for (const base::DirEntry& v : volumes)
            if (v.directory) place(v.name, v.path(root), "symbols/disk-external");
    sidebar_->setItems(std::move(items));
    sidebar_->onSelect = [this] {
        int row = sidebar_->current();
        if (row < 0 || row >= static_cast<int>(sidebar_->items().size())) return;
        int tag = sidebar_->items()[static_cast<size_t>(row)].tag;
        if (tag >= 0 && places_[static_cast<size_t>(tag)].path != directory_) go(places_[static_cast<size_t>(tag)].path);
    };
}

void FilePanel::start()
{
    std::string at = options_.directory;
    if (at.empty() || !base::isDirectory(at)) at = lastDirectory();
    if (at.empty() || !base::isDirectory(at)) at = base::userDir("Documents");
    if (!base::isDirectory(at)) at = base::homeDir();
    go(at, false);
    if (name_) {
        window_->setFocus(name_);
        name_->selectStem();
    } else {
        window_->setFocus(table_);
    }
}

void FilePanel::go(const std::string& path, bool remember)
{
    std::string to = base::pathNormalize(path);
    if (remember && to != directory_ && !directory_.empty()) {
        history_.push_back(directory_);
        // Going up selects the folder one came from.
        if (base::pathParent(directory_) == to) wanted_ = base::pathName(directory_);
    }
    directory_ = to;
    back_->setEnabled(!history_.empty());
    path_->setPath(directory_);
    int row = -1;
    for (size_t i = 0; i < sidebar_->items().size(); i++) {
        int tag = sidebar_->items()[i].tag;
        if (tag >= 0 && places_[static_cast<size_t>(tag)].path == directory_) row = static_cast<int>(i);
    }
    if (row >= 0) sidebar_->select(row);
    else sidebar_->clearSelection();
    entries_.clear();
    all_.clear();
    table_->clearSelection();
    table_->reload();
    status_->setText("");
    watch_ = std::make_unique<FileWatch>(directory_, [this] {
        if (wanted_.empty()) wanted_ = selectedName();
        read();
    });
    read();
    updateButton();
}

void FilePanel::read()
{
    // Directories may be on slow media: read in the background.
    struct Answer { std::vector<base::DirEntry> entries; int error = 0; };
    auto answer = std::make_shared<Answer>();
    int generation = ++generation_;
    runAsync([answer, path = directory_, hidden = hidden_] {
        if (!base::listDir(path, &answer->entries, hidden)) answer->error = errno ? errno : EIO;
    }, [this, answer, generation, id = windowId_] {
        Window::Private* w = findWindow(id);
        if (!w || w->closing || generation != generation_) return;
        if (answer->error)
            status_->setText(answer->error == EACCES ? tr("You do not have permission to open this folder.")
                                                     : strerror(answer->error));
        show(std::move(answer->entries));
        if (!answer->error)
            status_->setText(base::trn(tr("%d item|%d items"), static_cast<int64_t>(entries_.size())));
    });
}

bool FilePanel::accepted(const base::DirEntry& e) const
{
    if (e.directory || everything_ || options_.extensions.empty() || options_.folders) return true;
    std::string extension = base::pathExtension(e.name);
    return std::find(options_.extensions.begin(), options_.extensions.end(), extension) != options_.extensions.end();
}
bool FilePanel::usable(int row) const
{
    const base::DirEntry& e = entries_[static_cast<size_t>(row)];
    return e.directory || !options_.folders;
}

void FilePanel::show(std::vector<base::DirEntry> entries)
{
    all_ = std::move(entries);
    entries_.clear();
    for (const base::DirEntry& e : all_)
        if (accepted(e)) entries_.push_back(e);
    sort();
}

void FilePanel::sort()
{
    int column = table_->sortColumn();
    bool up = table_->sortAscending();
    std::stable_sort(entries_.begin(), entries_.end(), [=](const base::DirEntry& a, const base::DirEntry& b) {
        if (a.directory != b.directory) return a.directory;     // folders stay on top
        const base::DirEntry &x = up ? a : b, &y = up ? b : a;
        if (column == 1 && !a.directory && x.st.st_size != y.st.st_size) return x.st.st_size < y.st.st_size;
        if (column == 2 && x.st.st_mtime != y.st.st_mtime) return x.st.st_mtime < y.st.st_mtime;
        return base::naturalCompare(x.name, y.name) < 0;
    });
    table_->clearSelection();
    table_->reload();
    if (!wanted_.empty())
        for (size_t i = 0; i < entries_.size(); i++)
            if (entries_[i].name == wanted_) {
                table_->select(static_cast<int>(i));
                table_->scrollToItem(static_cast<int>(i));
            }
    wanted_.clear();
    updateButton();
}

std::string FilePanel::selectedName() const
{
    int row = table_->current();
    return row >= 0 && row < static_cast<int>(entries_.size()) && !table_->selected().empty()
               ? entries_[static_cast<size_t>(row)].name : "";
}

void FilePanel::updateButton()
{
    bool on = false;
    if (options_.save) {
        on = !base::trim(name_->text()).empty();
    } else {
        for (int i : table_->selected())
            if (i < static_cast<int>(entries_.size()) && usable(i)) on = true;
        if (options_.folders) on = true;                        // this folder itself
    }
    ok_->setEnabled(on);
}

void FilePanel::accept()
{
    if (options_.save) {
        trySave(base::trim(name_->text()));
        return;
    }
    std::vector<std::string> paths;
    for (int i : table_->selected()) {
        if (i >= static_cast<int>(entries_.size()) || !usable(i)) continue;
        const base::DirEntry& e = entries_[static_cast<size_t>(i)];
        if (e.directory && !options_.folders) {
            if (table_->selected().size() == 1) go(e.path(directory_));
            return;
        }
        paths.push_back(e.path(directory_));
    }
    if (paths.empty() && options_.folders) paths.push_back(directory_);
    if (!paths.empty()) finish(std::move(paths));
}

void FilePanel::trySave(std::string name)
{
    if (name.empty()) return;
    // A path may be typed as well; a folder is opened.
    std::string path = name[0] == '~' && (name.size() == 1 || name[1] == '/') ? base::homeDir() + name.substr(1)
                     : base::pathJoin(directory_, name);
    path = base::pathNormalize(path);
    if (base::isDirectory(path)) {
        name_->setText("");
        go(path);
        return;
    }
    if (!options_.extensions.empty() && !everything_ &&
        std::find(options_.extensions.begin(), options_.extensions.end(), base::pathExtension(path)) == options_.extensions.end())
        path += "." + options_.extensions[0];
    std::string parent = base::pathParent(path), file = base::pathName(path);
    if (file.size() > 255) return showError(window_, tr("This name is too long"), tr("Please choose a shorter name."));
    if (!base::isDirectory(parent))
        return showError(window_, tr("The folder does not exist"), base::pathDisplay(parent));
    if (access(parent.c_str(), W_OK) != 0 && !base::exists(path))
        return showError(window_, tr("You cannot save here"),
                         base::format(tr("The folder \"%s\" is read-only for you."), base::pathName(parent).c_str()));
    if (!base::exists(path)) return finish({path});
    AlertOptions o;
    o.title = base::format(tr("Replace \"%s\"?"), file.c_str());
    o.message = tr("A file with this name already exists here. Its contents will be lost.");
    o.kind = AlertOptions::Warning;
    o.buttons = {tr("Cancel"), tr("Replace")};
    o.cancel = 0;
    o.destructive = true;
    showAlert(window_, o, [this, path](int button, bool) {
        if (button == 1) finish({path});
    });
}

void FilePanel::finish(std::vector<std::string> paths)
{
    if (!paths.empty()) lastDirectory() = base::pathParent(paths[0]);
    *result = std::move(paths);
    window_->destroy();
}

void FilePanel::newFolder()
{
    askText(window_, tr("New folder"), tr("Name of the new folder:"), base::uniqueName(directory_, tr("New folder")),
            [this](bool ok, const std::string& raw) {
                std::string name = base::trim(raw);
                if (!ok || name.empty()) return;
                if (name.find('/') != std::string::npos || name == "." || name == "..")
                    return showError(window_, tr("This name cannot be used"), tr("A name must not contain \"/\"."));
                std::string path = base::pathJoin(directory_, name);
                if (mkdir(path.c_str(), 0755) != 0)
                    return showError(window_, tr("The folder could not be created"), strerror(errno));
                go(path);
            });
}

bool FilePanel::shortcut(const KeyEvent& e)
{
    static const Shortcut up("Alt+Up"), back("Alt+Left"), toggle("Ctrl+H"), make("Ctrl+Shift+N"), erase("Backspace");
    if (up.matches(e) || (erase.matches(e) && window_->focusedView() == table_)) {
        if (directory_ != "/") go(base::pathParent(directory_));
        return true;
    }
    if (back.matches(e)) {
        back_->click();
        return true;
    }
    if (toggle.matches(e)) {
        hidden_ = !hidden_;
        wanted_ = selectedName();
        read();
        return true;
    }
    if (make.matches(e)) {
        newFolder();
        return true;
    }
    return false;
}

}  // namespace

void showFileDialog(Window* parent, FileDialogOptions options, std::function<void(const std::vector<std::string>& paths)> done)
{
    WindowOptions o;
    o.title = !options.title.empty() ? options.title : options.save ? tr("Save as") :
              options.folders ? tr("Choose a folder") : tr("Open");
    o.size = {720, 460};
    o.minSize = {520, 340};
    o.style = WindowStyle::Dialog;
    Window* w = Window::create(std::move(o));
    auto* panel = w->setContent<FilePanel>(w, std::move(options));
    w->onKey = [panel](const KeyEvent& e) { return panel->shortcut(e); };
    w->onClosed = [done = std::move(done), result = panel->result] {
        if (done) done(*result);
    };
    openDialog(parent, w);
    panel->start();
}

}  // namespace mk
