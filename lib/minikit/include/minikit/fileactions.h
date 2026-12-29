// File actions shared by the desktop and Files. Each view has independent
// selection and undo history. The clipboard is shared across processes.
#pragma once
#include <base/files.h>
#include <minikit/window.h>

namespace mk
{
class FileActions
{
public:
    using Paths = std::vector<std::string>;
    explicit FileActions(Window* parent = nullptr) : parent_(parent) {}
    ~FileActions();
    FileActions(const FileActions&) = delete;
    FileActions& operator=(const FileActions&) = delete;

    std::function<void(const std::string&)> onChange; // refresh, then select this path if nonempty
    std::function<void()> onProgress;
    bool busy() const { return bool(job_); }
    const std::string& status() const { return status_; }
    bool cancellable() const;
    void cancel();
    bool canUndo() const { return !busy() && !history_.empty(); }
    void undo();

    void create(const std::string& directory, bool folder);
    void renameItem(const std::string& source);
    void copy(const Paths& sources, bool move);
    void paste(const std::string& directory);
    void transfer(Paths sources, std::string destination, bool move);
    void recycle(Paths items);
    void restore(Paths items);
    void empty();
    void shortcut(const std::string& source, const std::string& title);
    void properties(const std::string& path);
    static bool isArchive(const std::string& path);
    void compress(Paths items, const std::string& directory);
    void unpack(const std::string& file, const std::string& directory, Paths only = {});

private:
    struct Entry {
        enum Action { Trash, Restore, Rename } action;
        std::string path, original;
        struct stat stamp;
    };
    struct Job;
    using History = std::vector<Entry>;
    std::vector<History> history_;
    std::shared_ptr<int> life_ = std::make_shared<int>(0);
    std::shared_ptr<Job> job_;
    std::string status_;
    Window* parent_;
    void fail(std::string message);
    void remember(History batch);
    void done(const std::string& path);
    void perform(std::string label, bool cancellable, std::function<void(Job&)> action);
};

std::string resolveShortcut(const std::string& path);
}  // namespace mk
