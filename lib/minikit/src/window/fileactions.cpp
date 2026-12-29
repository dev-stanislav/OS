#include <minikit/fileactions.h>
#include <archive/archive.h>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

namespace mk
{
using std::string;
using base::pathName;
using base::pathJoin;
using base::pathParent;
namespace
{
constexpr const char* cutType = "application/x-minios-cut-files";
bool valid(const string& name)
{
    return !name.empty() && name != "." && name != ".." && name.size() <= 255 &&
           name.find('/') == string::npos && name.find('\0') == string::npos;
}

bool unchanged(const struct stat& a, const struct stat& b)
{
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size &&
           a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec;
}

string vacant(const string& path)
{
    struct stat st{};
    if (lstat(path.c_str(), &st) == 0) return "Таке ім’я вже використовується.";
    if (errno != ENOENT) return base::errorText(errno);
    return "";
}
}

string resolveShortcut(const string& path)
{
    struct stat st{};
    char resolved[PATH_MAX];
    if (!lstat(path.c_str(), &st) && S_ISLNK(st.st_mode) && realpath(path.c_str(), resolved)) return resolved;
    return path;
}

struct FileActions::Job {
    History undo;
    std::atomic_bool stop{false};
    bool canCancel = false, clearHistory = false;
    string error, focus;
    base::FileOperation operation;
    bool archiveProgress(const archive::Progress& p)
    {
        return operation.onProgress({p.bytesDone, p.bytesTotal, p.filesDone, p.filesTotal, p.current});
    }
    void track(Entry::Action kind, const string& path, const string& original = {})
    {
        struct stat stamp{};
        if (!lstat(path.c_str(), &stamp)) undo.push_back({kind, path, original, stamp});
    }
};

FileActions::~FileActions()
{
    life_.reset();
    if (job_) job_->stop = true;
}
void FileActions::fail(string message)
{
    showError(parent_, "Файли", std::move(message));
}
void FileActions::done(const string& path)
{
    if (onChange) onChange(path);
}
void FileActions::remember(History batch)
{
    if (batch.empty()) return;
    if (history_.size() >= 24) history_.erase(history_.begin());
    history_.push_back(std::move(batch));
}
bool FileActions::cancellable() const
{
    return job_ && job_->canCancel;
}
void FileActions::cancel()
{
    if (!cancellable()) return;
    job_->stop = true;
    status_ = "Зупиняємо…";
    if (onProgress) onProgress();
}
void FileActions::perform(string label, bool cancellable, std::function<void(Job&)> action)
{
    if (busy()) return;
    auto job = job_ = std::make_shared<Job>();
    job->canCancel = cancellable;
    status_ = label;
    if (onProgress) onProgress();
    std::weak_ptr<int> guard = life_;
    // The worker owns the results until its completion is delivered. Only
    // cancellation crosses in the other direction.
    runAsync([this, guard, job, label, action] {
        uint64_t last = base::nowMs();
        job->operation.onProgress = [&, this](const base::Progress& p) {
            if (job->stop.load()) return false;
            if (base::nowMs() - last >= 125) {
                last = base::nowMs();
                string progress = label + "  " + std::to_string(p.filesDone);
                if (p.filesTotal) progress += " / " + std::to_string(p.filesTotal);
                else if (p.bytesDone) progress += "  " + base::humanSize(p.bytesDone);
                if (p.bytesTotal) progress += base::format("  %.0f%%", 100.*p.bytesDone / p.bytesTotal);
                post([this, guard, job, progress] {
                    if (guard.expired() || job != job_ || job->stop.load()) return;
                    status_ = progress;
                    if (onProgress) onProgress();
                });
            }
            return true;
        };
        action(*job);
        job->operation.onProgress = {};
    }, [this, guard, job] {
        if (guard.expired()) return;
        job_.reset();
        status_.clear();
        if (job->clearHistory) history_.clear();
        remember(std::move(job->undo));
        if (!job->error.empty()) fail(job->error);
        if (onProgress) onProgress();
        done(job->focus);
    });
}

void FileActions::create(const string& directory, bool folder)
{
    if (busy() || directory == base::trashDir()) return;
    auto suggestion = base::uniqueName(directory, folder ? "Нова папка" : "Текст.txt");
    std::weak_ptr<int> guard = life_;
    askText(parent_, folder ? "Нова папка" : "Новий документ", "Назва", suggestion,
            [this, guard, directory, folder](bool ok, const string& name) {
                if (guard.expired() || !ok || busy()) return;
                if (!valid(name)) return fail("Виберіть іншу назву.");
                string file = pathJoin(directory, name);
                if (folder) {
                    if (mkdir(file.c_str(), 0755)) return fail(base::errorText(errno));
                } else {
                    int fd = ::open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
                    if (fd < 0) return fail(base::errorText(errno));
                    close(fd);
                }
                struct stat stamp{};
                if (!lstat(file.c_str(), &stamp)) remember({{Entry::Trash, file, {}, stamp}});
                done(file);
                if (!folder) {
                    auto result = base::launchApp("editor", {file});
                    if (!result.ok) fail(result.error);
                }
            });
}

void FileActions::renameItem(const string& source)
{
    if (busy() || pathParent(source) == base::trashDir()) return;
    std::weak_ptr<int> guard = life_;
    struct stat stamp{};
    if (lstat(source.c_str(), &stamp)) return fail(base::errorText(errno));
    askText(parent_, "Перейменувати", "Нова назва", pathName(source),
            [this, source, guard, stamp](bool ok, const string& value) {
                if (guard.expired() || !ok || busy() || pathName(source) == value) return;
                if (!valid(value)) return fail("Виберіть іншу назву.");
                auto target = pathJoin(pathParent(source), value);
                string why = vacant(target);
                if (!why.empty()) return fail(why);
                struct stat st{};
                if (lstat(source.c_str(), &st) || !unchanged(stamp, st)) return fail("Об’єкт змінився.");
                if (rename(source.c_str(), target.c_str())) return fail(base::errorText(errno));
                if (!lstat(target.c_str(), &st)) remember({{Entry::Rename, target, source, st}});
                done(target);
            });
}

void FileActions::copy(const Paths& sources, bool move)
{
    if (sources.empty()) return;
    auto data = DataBundle::files(sources);
    // Keep standard URIs for drag and drop. Carry the requested action and
    // the exact paths in one clipboard reply, including across app instances.
    if (move) data.set(cutType, *data.get("text/uri-list"));
    clipboard::set(std::move(data));
}
void FileActions::paste(const string& directory)
{
    if (busy() || directory == base::trashDir()) return;
    bool move = clipboard::has(cutType);
    std::weak_ptr<int> guard = life_;
    clipboard::get(move ? cutType : "text/uri-list", [this, directory, guard, move](string data) {
        if (guard.expired() || busy()) return;
        DataBundle raw;
        raw.set("text/uri-list", std::move(data));
        auto paths = raw.filePaths();
        if (paths.empty()) return;
        transfer(std::move(paths), directory, move);
    });
}

void FileActions::transfer(Paths sources, string destination, bool move)
{
    if (sources.empty() || busy()) return;
    if (destination == base::trashDir()) {
        recycle(std::move(sources));
        return;
    }
    for (auto& source : sources) {
        if (source == destination || base::startsWith(destination, source + "/"))
            return fail("Папку не можна перенести всередину себе.");
        if (move && pathParent(source) == base::trashDir()) return fail("Спочатку відновіть об’єкт із кошика.");
    }
    perform(move ? "Переміщення" : "Копіювання", true, [sources, destination, move](Job& job) {
        auto& op = job.operation;
        op.onCommitted = [&](const string& from, const string& to) {
            job.track(move ? Entry::Rename : Entry::Trash, to, from);
            job.focus = to;
        };
        op.onConflict = [](const string&) { return base::Conflict::KeepBoth; };
        bool ok = move ? op.move(sources, destination) : op.copy(sources, destination);
        op.onCommitted = {};
        if (!ok) job.error = op.error;
        if (move && ok) {
            // Clear only this cut, never something copied during the transfer.
            post([sources] {
                if (!clipboard::has(cutType)) return;
                clipboard::get(cutType, [sources](string bytes) {
                    DataBundle actual;
                    actual.set("text/uri-list", std::move(bytes));
                    if (actual.filePaths() == sources) clipboard::setText("");
                });
            });
        }
    });
}

void FileActions::recycle(Paths paths)
{
    if (paths.empty() || busy()) return;
    perform("Переміщення в кошик…", false, [paths](Job& job) {
        Paths moved;
        base::moveToTrash(paths, &job.error, &moved);
        for (auto& name : moved)
            job.track(Entry::Restore, pathJoin(base::trashDir(), name));
    });
}
void FileActions::restore(Paths paths)
{
    if (busy() || paths.empty()) return;
    perform("Відновлення…", false, [paths](Job& job) {
        for (auto& path : paths)
            if (pathParent(path) == base::trashDir() && !base::restoreFromTrash(pathName(path), &job.error)) break;
    });
}
void FileActions::empty()
{
    if (busy()) return;
    std::weak_ptr<int> guard = life_;
    showAlert(parent_, {.title = "Спорожнити кошик?",
                        .message = "Усі файли в кошику буде видалено назавжди.",
                        .buttons = {"Скасувати", "Видалити"}, .cancel = 0, .destructive = true},
              [this, guard](int i, bool) {
                  if (guard.expired() || i != 1) return;
                  perform("Очищення кошика…", false, [](Job& job) {
                      job.clearHistory = true;
                      base::emptyTrash(&job.error);
                  });
              });
}

void FileActions::undo()
{
    if (!canUndo()) return;
    History batch = std::move(history_.back());
    history_.pop_back();
    perform("Скасування…", false, [batch](Job& job) {
        for (size_t i = batch.size(); i-- > 0;) {
            const auto& entry = batch[i];
            struct stat now{};
            if (lstat(entry.path.c_str(), &now) || !unchanged(entry.stamp, now)) {
                job.error = "Об’єкт вже змінено або переміщено.\n" + entry.path;
                break;
            }
            if (entry.action == Entry::Trash) {
                if (!base::moveToTrash({entry.path}, &job.error)) break;
            } else if (entry.action == Entry::Restore) {
                if (!base::restoreFromTrash(pathName(entry.path), &job.error)) break;
            } else {
                job.error = vacant(entry.original);
                if (!job.error.empty()) break;
                if (rename(entry.path.c_str(), entry.original.c_str())) {
                    if (errno == EXDEV && pathName(entry.path) == pathName(entry.original)) {
                        if (!job.operation.move({entry.path}, pathParent(entry.original))) {
                            job.error = job.operation.error;
                            break;
                        }
                    } else {
                        job.error = base::errorText(errno);
                        break;
                    }
                }
                job.focus = entry.original;
            }
        }
    });
}

bool FileActions::isArchive(const string& path)
{
    string ext = base::pathExtension(path);
    return ext == "zip" || ext == "tar" || ext == "gz" || ext == "tgz";
}
void FileActions::compress(Paths items, const string& directory)
{
    if (busy() || items.empty() || directory == base::trashDir()) return;
    perform("Створення ZIP", true, [items, directory](Job& job) {
        string name = items.size() == 1 ? base::pathStem(items.front()) : "Архів";
        if (!valid(name) || name.size() > 210) name = "Архів";
        auto path = pathJoin(directory, base::uniqueName(directory, name + ".zip"));
        auto zip = archive::Writer::create(path, archive::Format::Zip, &job.error);
        if (!zip) return;
        zip->onProgress = [&](const archive::Progress& p) { return job.archiveProgress(p); };
        std::set<string> seen;
        for (auto& source : items) {
            if (job.stop.load()) return;
            string leaf = pathName(source);
            // A recursive search can return equal names from different places.
            for (int n = 2; seen.count(leaf); n++) leaf = std::to_string(n) + "-" + pathName(source);
            seen.insert(leaf);
            if (!zip->addTree(source, leaf)) {
                if (!job.stop.load()) job.error = zip->error();
                return;
            }
        }
        if (job.stop.load()) return;
        job.error = vacant(path);
        if (!job.error.empty() || !zip->finish(&job.error)) return;
        job.track(Entry::Trash, path);
        job.focus = path;
    });
}
void FileActions::unpack(const string& file, const string& directory, Paths only)
{
    if (busy() || directory == base::trashDir()) return;
    perform("Розпакування", true, [file, directory, only](Job& job) {
        auto reader = archive::Reader::open(file, &job.error);
        if (!reader || job.stop.load()) return;
        string name = base::pathStem(file);
        if (base::pathExtension(name) == "tar") name = base::pathStem(name);
        if (!valid(name) || name.size() > 230) name = "Архів";
        auto path = pathJoin(directory, base::uniqueName(directory, name));
        // Always extract into a new directory. Never merge with an existing tree.
        if (mkdir(path.c_str(), 0755)) {
            job.error = base::errorText(errno);
            return;
        }
        archive::ExtractOptions options;
        options.only = only;
        options.onProgress = [&](const archive::Progress& p) { return job.archiveProgress(p); };
        if (!archive::extract(*reader, path, options, &job.error)) {
            rmdir(path.c_str());  // the archive library rolls back the children
            if (job.stop.load()) job.error.clear();
            return;
        }
        job.track(Entry::Trash, path);
        job.focus = path;
    });
}

void FileActions::shortcut(const string& source, const string& title)
{
    if (busy() || source.empty() || !valid(title)) return;
    string desktop = base::userDir("Desktop");
    if (!base::makeDirs(desktop)) return fail(base::errorText(errno));
    auto path = pathJoin(desktop, base::uniqueName(desktop, title));
    if (symlink(source.c_str(), path.c_str())) return fail(base::errorText(errno));
    struct stat st{};
    if (!lstat(path.c_str(), &st)) remember({{Entry::Trash, path, {}, st}});
    done(path);
}

namespace
{
class Properties final : public View
{
    std::vector<std::pair<string, string>> lines;
    std::shared_ptr<int> life = std::make_shared<int>(1);
    string path;
    Icon icon;
    Button *copy, *close;

public:
    Properties(Window* sheet, const string& file, const struct stat& st) : path(file)
    {
        bool link = S_ISLNK(st.st_mode), directory = S_ISDIR(st.st_mode);
        icon = Icon::forFile(path, directory);
        lines.emplace_back("Розташування", pathParent(path));
        lines.emplace_back("Тип", link ? "Ярлик" : directory ? "Папка" : base::fileType(path, false).description);
        lines.emplace_back("Розмір", directory ? "Обчислення…" : base::humanSize(st.st_size));
        lines.emplace_back("Змінено", base::formatDate(st.st_mtime) + "   " + base::formatTime(st.st_mtime, true));
        if (link) {
            char target[PATH_MAX];
            auto n = readlink(path.c_str(), target, sizeof(target));
            lines.emplace_back("Вказує на", n > 0 ? string(target, n) : "—");
        } else {
            auto rw = access(path.c_str(), W_OK) == 0 ? "Читання і запис" : "Лише читання";
            lines.emplace_back("Доступ", string(rw) + base::format("    ·    %04o", unsigned(st.st_mode & 0777)));
        }
        if (directory) {
            std::weak_ptr<int> guard = life;
            auto bytes = std::make_shared<uint64_t>(0);
            runAsync([guard, bytes, file] {
                *bytes = base::treeSize(file, [guard] { return guard.expired(); });
            }, [this, guard, bytes] {
                if (guard.expired()) return;
                lines[2].second = base::humanSize(*bytes);
                invalidate();
            });
        }
        close = add<Button>("Гаразд", [sheet] { sheet->close(); }, ButtonStyle::Primary);
        copy = add<Button>("Скопіювати шлях", [this] { clipboard::setText(path); copy->setTitle("Скопійовано"); });
        sheet->setDefaultButton(close);
        sheet->setCancelButton(close);
    }
    void arrange() override
    {
        copy->setFrame({18, bounds().h - 50, 166, 32});
        close->setFrame({bounds().w - 118, bounds().h - 50, 100, 32});
    }
    void paint(Painter& p) override
    {
        auto& t = theme();
        float width = bounds().w;
        p.icon(icon, {13, 7, 60, 60});
        p.text(pathName(path), {82, 11, width - 100, 51}, {17, Weight::Bold}, t.text);
        p.fill({16, 75, width - 32, 196}, 13, t.card);
        for (int i = 0; i < int(lines.size()); i++) {
            float y = 78.f + 38 * i;
            p.text(lines[i].first, {29, y, 116, 38}, t.body, t.textSecondary);
            p.text(lines[i].second, {148, y, width - 177, 38}, t.bodyStrong, t.text, TextAlign::Right, true);
            if (i < int(lines.size()) - 1) p.hline(29, y + 38, width - 58, t.separator);
        }
    }
};
}
void FileActions::properties(const string& path)
{
    struct stat st{};
    if (lstat(path.c_str(), &st)) return fail(base::errorText(errno));
    auto* w = Window::create({.title = "Властивості", .size = {486, 384},
                              .style = WindowStyle::Dialog, .resizable = false});
    w->setContent<Properties>(w, path, st);
    if (parent_) parent_->presentSheet(w);
    else w->show();
}
}  // namespace mk
