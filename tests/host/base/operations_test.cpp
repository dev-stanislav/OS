#include "test.h"

#include <base/files.h>
#include <base/json.h>
#include <base/strings.h>
#include <base/system.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace base;

// "a.txt=text dir/ dir/link@target ..." below a directory, with every hidden file.
static std::string listing(const std::string& root, const std::string& below = "")
{
    std::vector<DirEntry> entries;
    std::string out;
    listDir(root + below, &entries, true, false);
    for (const DirEntry& e : entries) {
        std::string path = below + "/" + e.name, full = root + path;
        if (!out.empty()) out += " ";
        if (e.link) {
            char target[1024];
            ssize_t n = readlink(full.c_str(), target, sizeof(target));
            out += path + "@" + std::string(target, static_cast<size_t>(std::max<ssize_t>(n, 0)));
        } else if (S_ISDIR(e.st.st_mode)) {
            std::string inner = listing(root, path);
            out += path + "/" + (inner.empty() ? "" : " ") + inner;
        } else {
            out += path + "=" + slurp(full);
        }
    }
    return out;
}

static std::string fresh(const char* name)
{
    std::string dir = testRoot + "/" + name;
    runCommand({"rm", "-rf", dir});
    makeDirs(dir + "/from");
    makeDirs(dir + "/to");
    return dir;
}

static void sampleTree(const std::string& dir)
{
    put(dir + "/tree/a.txt", "A", 0640);
    put(dir + "/tree/sub/b.sh", "B", 0755);
    makeDirs(dir + "/tree/empty");
    symlink("../outside", (dir + "/tree/sub/link").c_str());
    symlink("/etc", (dir + "/tree/etc").c_str());
    put(dir + "/outside", "O");
    struct timespec times[2] = {{1000000000, 5}, {1100000000, 7}};
    utimensat(AT_FDCWD, (dir + "/tree/a.txt").c_str(), times, 0);
    utimensat(AT_FDCWD, (dir + "/tree").c_str(), times, 0);
    chmod((dir + "/tree/empty").c_str(), 0555);
}
static const char kTree[] = "/tree/ /tree/a.txt=A /tree/empty/ /tree/etc@/etc /tree/sub/ /tree/sub/b.sh=B /tree/sub/link@../outside";

TEST(ops_copy_tree)
{
    std::string dir = fresh("copy");
    sampleTree(dir + "/from");
    FileOperation op;
    Progress last;
    int calls = 0;
    op.onProgress = [&](const Progress& p) {
        CHECK(p.bytesDone >= last.bytesDone && p.filesDone >= last.filesDone);
        last = p;
        calls++;
        return true;
    };
    CHECK(op.copy({dir + "/from/tree/", dir + "/from/outside"}, dir + "/to"));
    EQ(op.error, "");
    EQ(listing(dir + "/to"), std::string("/outside=O ") + kTree);
    CHECK(calls > 0);
    EQ(last.filesDone, last.filesTotal);
    EQ(last.filesDone, uint64_t{8});
    EQ(last.bytesDone, uint64_t{3});
    struct stat st;
    stat((dir + "/to/tree/a.txt").c_str(), &st);
    EQ(static_cast<int>(st.st_mode & 07777), 0640);
    EQ(st.st_mtim.tv_sec, 1100000000);
    EQ(st.st_mtim.tv_nsec, 7);
    stat((dir + "/to/tree").c_str(), &st);
    EQ(st.st_mtim.tv_sec, 1100000000);
    stat((dir + "/to/tree/empty").c_str(), &st);
    EQ(static_cast<int>(st.st_mode & 07777), 0555);
    EQ(treeSize(dir + "/to"), uint64_t{3});
    EQ(treeSize(dir + "/to", [] { return true; }), uint64_t{0});
}

TEST(ops_conflicts)
{
    std::string dir = fresh("conflict");
    put(dir + "/from/a.txt", "new");
    put(dir + "/to/a.txt", "old");
    FileOperation op;
    CHECK(op.copy({dir + "/from/a.txt"}, dir + "/to"));         // default: keep both
    EQ(listing(dir + "/to"), "/a 2.txt=new /a.txt=old");
    CHECK(op.copy({dir + "/to/a.txt"}, dir + "/to"));           // duplicate, without asking
    EQ(listing(dir + "/to"), "/a 2.txt=new /a 3.txt=old /a.txt=old");
    std::string asked;
    op.onConflict = [&](const std::string& p) { return asked = p, Conflict::Skip; };
    CHECK(op.copy({dir + "/from/a.txt"}, dir + "/to"));
    EQ(asked, dir + "/to/a.txt");
    EQ(slurp(dir + "/to/a.txt"), "old");
    op.onConflict = [](const std::string&) { return Conflict::Replace; };
    CHECK(op.copy({dir + "/from/a.txt"}, dir + "/to"));
    EQ(slurp(dir + "/to/a.txt"), "new");
    op.onConflict = [](const std::string&) { return Conflict::Cancel; };
    CHECK(!op.move({dir + "/from/a.txt"}, dir + "/to"));
    CHECK(op.cancelled && op.error.empty());
    CHECK(exists(dir + "/from/a.txt"));
    // A folder replaces a folder as a whole; a link to a folder is only the link.
    put(dir + "/from/f/new", "1");
    put(dir + "/to/f/old", "2");
    put(dir + "/keep/x", "3");
    op.onConflict = [](const std::string&) { return Conflict::Replace; };
    CHECK(op.move({dir + "/from/f"}, dir + "/to"));
    EQ(listing(dir + "/to/f"), "/new=1");
    CHECK(!exists(dir + "/from/f"));
    put(dir + "/from/keep", "file");
    symlink("../keep", (dir + "/to/keep").c_str());
    CHECK(op.copy({dir + "/from/keep"}, dir + "/to"));
    EQ(slurp(dir + "/to/keep"), "file");
    EQ(slurp(dir + "/keep/x"), "3");
}

TEST(ops_refusals)
{
    std::string dir = fresh("refuse");
    put(dir + "/from/f/g/x", "x");
    symlink("from/f", (dir + "/alias").c_str());
    FileOperation op;
    CHECK(!op.copy({dir + "/from/f"}, dir + "/from/f/g"));
    CHECK(contains(op.error, "itself"));
    CHECK(!op.copy({dir + "/from/f"}, dir + "/from/f"));
    CHECK(!op.move({dir + "/from/f"}, dir + "/alias/g"));       // through a link as well
    CHECK(contains(op.error, "itself"));
    EQ(listing(dir + "/from"), "/f/ /f/g/ /f/g/x=x");
    // Moving "f/g/f" up beside "f" and replacing "f" would destroy the source.
    put(dir + "/from/f/g/f/y", "y");
    op.onConflict = [](const std::string&) { return Conflict::Replace; };
    CHECK(!op.move({dir + "/from/f/g/f"}, dir + "/from"));
    CHECK(exists(dir + "/from/f/g/f/y") && exists(dir + "/from/f/g/x"));
    // One failure does not stop the others.
    put(dir + "/from/ok", "ok");
    CHECK(!op.copy({dir + "/from/missing", dir + "/from/ok"}, dir + "/to"));
    CHECK(contains(op.error, "missing") && contains(op.error, "does not exist"));
    EQ(listing(dir + "/to"), "/ok=ok");
    CHECK(!op.copy({dir + "/from/ok"}, dir + "/nowhere"));
    CHECK(!op.remove({"/"}) && !op.remove({""}) && !op.remove({dir + "/.."}) && !op.copy({"/"}, dir + "/to"));
    CHECK(op.move({dir + "/from/ok"}, dir + "/from"));          // where it is already
    CHECK(exists(dir + "/from/ok"));
}

TEST(ops_cancel_cleans_up)
{
    std::string dir = fresh("cancel");
    for (int i = 0; i < 20; i++) put(dir + format("/from/tree/%d", i), std::string(3000000, 'x'));
    FileOperation op;
    op.onProgress = [&](const Progress& p) { return p.bytesDone < 9000000; };
    CHECK(!op.copy({dir + "/from/tree"}, dir + "/to"));
    CHECK(op.cancelled);
    EQ(listing(dir + "/to"), "");
    op.onProgress = [&](const Progress&) { return false; };
    CHECK(!op.remove({dir + "/from/tree"}));
    CHECK(exists(dir + "/from/tree/19"));
    op.onProgress = {};
    CHECK(op.remove({dir + "/from/tree"}) && !exists(dir + "/from/tree"));
}

TEST(ops_remove)
{
    std::string dir = fresh("remove");
    sampleTree(dir + "/from");
    put(dir + "/from/tree/empty2/deep/file", "x");
    chmod((dir + "/from/tree/empty2").c_str(), 0500);
    FileOperation op;
    CHECK(op.remove({dir + "/from/tree"}));
    EQ(listing(dir + "/from"), "/outside=O");
    CHECK(exists("/etc"));
    symlink("/tmp", (dir + "/from/link").c_str());
    CHECK(op.remove({dir + "/from/link/"}));                    // the link, not its target
    CHECK(exists("/tmp") && !exists(dir + "/from/link"));
    CHECK(!op.remove({dir + "/none"}));
}

// Ordinary users: permissions matter (the container runs the tests as root).
TEST(ops_permissions)
{
    if (geteuid() != 0) return;
    std::string dir = fresh("perm");
    put(dir + "/from/locked/x", "x", 0600);
    put(dir + "/from/mine", "m");
    put(dir + "/from/setid", "s", 04755);
    chmod(testRoot.c_str(), 0755);
    chmod((dir + "/to").c_str(), 0777);
    pid_t pid = fork();
    if (!pid) {
        failures = 0;
        if (setgid(65534) || setuid(65534)) _exit(99);
        if (access(dir.c_str(), X_OK) < 0) _exit(77);
        FileOperation op;
        CHECK(!op.copy({dir + "/from/locked"}, dir + "/to"));
        CHECK(contains(op.error, "“x”") && contains(op.error, "permission"));
        EQ(listing(dir + "/to"), "");
        CHECK(op.copy({dir + "/from/mine", dir + "/from/setid"}, dir + "/to"));
        struct stat st;
        stat((dir + "/to/setid").c_str(), &st);
        EQ(static_cast<int>(st.st_mode & 07777), 0755);
        EQ(static_cast<int>(st.st_uid), 65534);
        CHECK(!op.move({dir + "/from/mine"}, dir + "/to"));
        CHECK(!op.remove({dir + "/from/mine"}));
        _exit(failures ? 1 : 0);
    }
    int status;
    waitpid(pid, &status, 0);
    if (WEXITSTATUS(status) == 77) {
        std::printf("skipped: other users cannot reach the temporary directory\n");
        return;
    }
    EQ(status, 0);
    CHECK(exists(dir + "/from/mine"));
    FileOperation op;                   // root keeps owners
    CHECK(op.copy({dir + "/to/setid"}, dir + "/from"));
    struct stat st;
    stat((dir + "/from/setid 2").c_str(), &st);
    EQ(static_cast<int>(st.st_uid), 65534);
}

TEST(ops_other_file_system)
{
    char other[] = "/dev/shm/base-XXXXXX";
    struct stat a, b;
    std::string dir = fresh("device");
    if (!mkdtemp(other) || stat(other, &a) || stat(dir.c_str(), &b) || a.st_dev == b.st_dev) {
        std::printf("skipped: no second file system\n");
        return;
    }
    sampleTree(dir + "/from");
    FileOperation op;
    CHECK(op.move({dir + "/from/tree"}, other));
    EQ(op.error, "");
    EQ(listing(other), kTree);
    CHECK(!exists(dir + "/from/tree"));
    put(std::string(other) + "/tree 9/z", "z");
    std::string error;
    CHECK(moveToTrash({std::string(other) + "/tree 9"}, &error));
    CHECK(!exists(std::string(other) + "/tree 9") && exists(trashDir() + "/tree 9/z"));
    CHECK(restoreFromTrash("tree 9", &error));
    EQ(slurp(std::string(other) + "/tree 9/z"), "z");
    op.remove({other});
}

TEST(ops_unique_names)
{
    std::string dir = fresh("unique") + "/to";
    auto next = [&](const std::string& name) {
        put(dir + "/" + name, "");
        return uniqueName(dir, name);
    };
    EQ(uniqueName(dir, "x"), "x");
    EQ(next("Report.txt"), "Report 2.txt");
    EQ(next("Report 2.txt"), "Report 3.txt");
    EQ(uniqueName(dir, "Report.txt"), "Report 3.txt");
    EQ(next("a.tar.gz"), "a 2.tar.gz");
    EQ(next(".profile"), ".profile 2");
    EQ(next("Photo 2024.jpg"), "Photo 2024 2.jpg");
    EQ(next("Mr. Smith"), "Mr. Smith 2");
    makeDirs(dir + "/v1.2");
    EQ(uniqueName(dir, "v1.2"), "v1.2 2");
    std::string longName;
    while (longName.size() < 250) longName += "ї";
    std::string got = next(longName + ".txt");
    CHECK(got.size() <= 255 && utf8Valid(got) && endsWith(got, " 2.txt"));
}

TEST(trash)
{
    std::string dir = fresh("trash"), error;
    runCommand({"rm", "-rf", trashDir()});
    CHECK(trashItems().empty() && emptyTrash(&error));
    put(dir + "/from/a.txt", "1");
    CHECK(moveToTrash({dir + "/from/a.txt"}, &error));
    put(dir + "/from/a.txt", "2");
    put(dir + "/from/sub/.index.json", "evil");
    CHECK(moveToTrash({dir + "/from/../from/a.txt", dir + "/from/sub/.index.json", dir + "/from/sub"}, &error));
    std::vector<TrashItem> items = trashItems();
    EQ(items.size(), size_t{4});
    std::string names;
    for (const TrashItem& i : items) {
        names += i.name + ";";
        CHECK(i.deletedAt > 0 && startsWith(i.original, dir));
    }
    CHECK(contains(names, "a.txt;") && contains(names, "a 2.txt;") && contains(names, "Deleted index.json;"));

    CHECK(restoreFromTrash("a 2.txt", &error));
    EQ(slurp(dir + "/from/a.txt"), "2");
    CHECK(restoreFromTrash("a.txt", &error));                   // the place is taken
    EQ(slurp(dir + "/from/a 2.txt"), "1");
    runCommand({"rm", "-rf", dir + "/from"});
    CHECK(restoreFromTrash("sub", &error));                     // the folder is gone
    CHECK(isDirectory(dir + "/from/sub"));
    CHECK(!restoreFromTrash("sub", &error) && !error.empty());
    CHECK(!restoreFromTrash("../x", &error) && !restoreFromTrash(".index.json", &error));

    CHECK(!moveToTrash({homeDir()}, &error) && contains(error, "contains"));
    CHECK(!moveToTrash({trashDir()}, &error) && !moveToTrash({trashDir() + "/Deleted index.json"}, &error));
    CHECK(!moveToTrash({dir + "/none"}, &error));
    put(trashDir() + "/stranger", "?");                         // put there by hand
    CHECK(!restoreFromTrash("stranger", &error));
    put(trashDir() + "/.index.json", "{broken");                // a damaged index loses origins only
    EQ(trashItems().size(), size_t{2});
    CHECK(emptyTrash(&error) && trashItems().empty());
}

TEST(trash_concurrent)
{
    std::string dir = fresh("trashrace");
    runCommand({"rm", "-rf", trashDir()});
    pid_t pids[4];
    for (int i = 0; i < 4; i++) {
        for (int k = 0; k < 15; k++) put(dir + format("/from/%d/same %d.txt", i, k), format("%d.%d", i, k));
        pids[i] = fork();
        if (pids[i]) continue;
        bool ok = true;
        for (int k = 0; k < 15; k++) ok = moveToTrash({dir + format("/from/%d/same %d.txt", i, k)}, nullptr) && ok;
        _exit(!ok);
    }
    for (pid_t pid : pids) {
        int status;
        waitpid(pid, &status, 0);
        EQ(status, 0);
    }
    std::vector<TrashItem> items = trashItems();
    EQ(items.size(), size_t{60});
    for (const TrashItem& item : items) {
        std::string text = slurp(trashDir() + "/" + item.name);     // "i.k" matches its origin
        CHECK(item.original == dir + "/from/" + text.substr(0, 1) + "/same " + text.substr(2) + ".txt");
    }
}
