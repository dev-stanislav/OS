// minipkg: installs, updates and removes packages.  With --json every line of the
// output is one JSON document, made for authd and the App Center.
#include <base/files.h>
#include <base/json.h>
#include <base/strings.h>
#include <base/system.h>
#include <pkg/pkg.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>

using base::Json;
using namespace pkg;

static bool json, yes;

static void usage(FILE* f)
{
    fputs("usage: minipkg [options] command\n"
          "\n"
          "  search [word ...]      packages in the repositories\n"
          "  info <package|file>    description, version, dependencies\n"
          "  install <package[@version]|file.mpk> ...\n"
          "  upgrade [package ...]  install newer versions (default: of everything)\n"
          "  remove <package> ...\n"
          "  rollback <package>     back to the version before the last upgrade\n"
          "  list [--updates]       installed packages, or available updates\n"
          "  files <package>        files that belong to a package\n"
          "  verify [package ...]   compare files with their checksums\n"
          "  update                 fetch the package lists again\n"
          "  repo                   list repositories\n"
          "  repo add <name> <url>  | remove <name> | enable <name> | disable <name>\n"
          "  clean                  delete downloaded packages\n"
          "  recover                finish or undo an interrupted installation\n"
          "\n"
          "  -y, --yes              do not ask\n"
          "  -n, --dry-run          only show what would be done\n"
          "  --json                 machine-readable output\n"
          "  --allow-downgrade      permit older versions\n"
          "  --allow-unsigned       install a local file without a trusted signature.\n"
          "                         Such a package can contain anything: be sure of its origin.\n", f);
}

static void line(const Json& j)
{
    puts(j.dump().c_str());
    fflush(stdout);
}
static int fail(const std::string& error)
{
    if (json) line(Json::object({{"event", "result"}, {"ok", false}, {"error", error}}));
    else fprintf(stderr, "minipkg: %s\n", error.c_str());
    return 1;
}
static void warn(const Manager& m)
{
    for (const std::string& w : m.warnings()) {
        if (json) line(Json::object({{"event", "warning"}, {"text", w}}));
        else fprintf(stderr, "minipkg: warning: %s\n", w.c_str());
    }
}

static Json describe(const Manifest& m)
{
    std::vector<base::Json::Member> dependencies;
    for (const Dependency& d : m.dependencies) dependencies.push_back({d.id, d.range.str()});
    std::vector<Json> commands;
    for (const Command& c : m.commands) commands.push_back(c.name);
    return Json::object({{"id", m.id}, {"name", m.name}, {"version", m.version}, {"type", m.type},
                         {"architecture", m.architecture}, {"minimumSystem", m.minimumSystem},
                         {"summary", m.summary}, {"description", m.description},
                         {"developer", m.developer}, {"licence", m.licence}, {"category", m.category},
                         {"homepage", m.homepage}, {"dependencies", Json::object(dependencies)},
                         {"commands", Json::array(commands)},
                         {"installedSize", static_cast<int64_t>(m.installedSize)}});
}
static Json describe(const Installed& i)
{
    Json j = describe(i.manifest);
    j.set("installed", i.manifest.version);
    j.set("installedAt", i.installedAt);
    j.set("source", i.source);
    j.set("trust", i.trust);
    j.set("signedBy", i.keyName);
    j.set("requested", i.requested);
    j.set("previousVersion", i.previousVersion);
    j.set("path", i.path);
    return j;
}
static Json describe(const Available& a, const Manager& m)
{
    Json j = describe(a.manifest);
    Installed now;
    bool installed = m.find(a.manifest.id, &now);
    j.set("repository", a.repository);
    j.set("size", static_cast<int64_t>(a.size));
    j.set("icon", a.icon);
    j.set("installed", installed ? Json(now.manifest.version) : Json());
    return j;
}
static Json describe(const Change& c)
{
    return Json::object({{"action", changeText(c.kind)}, {"id", c.id}, {"name", c.name}, {"from", c.from},
                         {"to", c.to}, {"download", static_cast<int64_t>(c.download)},
                         {"installedSize", static_cast<int64_t>(c.installedSize)},
                         {"automatic", c.automatic}, {"trust", c.trust}});
}
static Json changesJson(const std::vector<Change>& changes)
{
    std::vector<Json> list;
    for (const Change& c : changes) list.push_back(describe(c));
    return Json::array(list);
}

static void table(const std::vector<std::vector<std::string>>& rows)
{
    std::vector<size_t> width;
    for (const auto& row : rows)
        for (size_t i = 0; i < row.size(); i++) {
            if (i == width.size()) width.push_back(0);
            width[i] = std::max(width[i], base::utf8Length(row[i]));
        }
    for (const auto& row : rows) {
        std::string text;
        for (size_t i = 0; i < row.size(); i++) {
            text += row[i];
            if (i + 1 < row.size()) text.append(width[i] - base::utf8Length(row[i]) + 2, ' ');
        }
        puts(text.c_str());
    }
}

static void showChanges(const std::vector<Change>& changes)
{
    uint64_t download = 0;
    for (const Change& c : changes) {
        std::string versions = c.from.empty() ? c.to : c.to.empty() || c.to == c.from ? c.from : c.from + " -> " + c.to;
        std::string notes = c.automatic ? "  (needed by another package)" : "";
        if (c.trust != trustText(Trust::Trusted) && c.kind != Change::Remove) notes += "  WARNING: " + c.trust;
        printf("  %-10s %s %s%s\n", changeText(c.kind), c.id.c_str(), versions.c_str(), notes.c_str());
        download += c.download;
    }
    if (download) printf("Download size: %s\n", base::humanSize(download).c_str());
}

static std::function<bool(const Event&)> progress()
{
    struct State { std::string stage, id; uint64_t shown = 0; };
    auto state = std::make_shared<State>();
    bool terminal = isatty(STDOUT_FILENO);
    return [=](const Event& e) {
        bool fresh = state->stage != e.stage || state->id != e.id, last = e.total && e.done >= e.total;
        uint64_t now = base::nowMs();
        if (!fresh && !last && now - state->shown < 100) return true;
        state->stage = e.stage;
        state->id = e.id;
        state->shown = now;
        if (json) {
            line(Json::object({{"event", "progress"}, {"stage", e.stage}, {"package", e.id},
                               {"done", static_cast<int64_t>(e.done)}, {"total", static_cast<int64_t>(e.total)}}));
        } else if (terminal && e.total) {
            printf("\r\033[K%s %s: %d%%%s", e.stage, e.id.c_str(), static_cast<int>(e.done * 100 / e.total),
                   last ? "\n" : "");
            fflush(stdout);
        }
        return true;
    };
}

// Shows the plan, asks when a person is there, and runs the operation.
template <class F> static int change(Manager& m, Options options, F operation)
{
    std::vector<Change> changes;
    std::string error;
    bool dryRun = options.dryRun, ask = !json && !yes && !dryRun && isatty(STDIN_FILENO);
    if (!json && !dryRun && !m.canModify())
        return fail("only the administrator (root) can change packages");
    if (!json) {
        options.dryRun = true;
        bool ok = operation(options, &changes, &error);
        warn(m);
        if (!ok) return fail(error);
        if (changes.empty()) return puts("Nothing to do."), 0;
        showChanges(changes);
        options.dryRun = dryRun;
        options.refresh = false;
        if (dryRun) return 0;
        if (ask) {
            char answer[8] = "";
            fputs("Continue? [Y/n] ", stdout);
            fflush(stdout);
            if (!fgets(answer, sizeof(answer), stdin) || !strchr("yY\n", answer[0])) return puts("Cancelled."), 1;
        }
    }
    options.onProgress = progress();
    bool ok = operation(options, &changes, &error);
    if (json) warn(m);
    if (!ok) return fail(error);
    if (json) line(Json::object({{"event", "result"}, {"ok", true}, {"changes", changesJson(changes)}}));
    else puts("Done.");
    return 0;
}

static int search(Manager& m, const std::vector<std::string>& words)
{
    m.load();
    warn(m);
    std::vector<Available> found = m.search(base::join(words, " "));
    if (json) {
        std::vector<Json> list;
        for (const Available& a : found) list.push_back(describe(a, m));
        line(Json::object({{"event", "result"}, {"ok", true}, {"packages", Json::array(list)}}));
        return 0;
    }
    std::vector<std::vector<std::string>> rows;
    for (const Available& a : found) {
        Installed now;
        std::string state = m.find(a.manifest.id, &now) ? "[installed " + now.manifest.version + "]" : "";
        rows.push_back({a.manifest.id, a.manifest.version, a.manifest.summary + (state.empty() ? "" : " " + state)});
    }
    table(rows);
    if (rows.empty()) puts("Nothing found.");
    return 0;
}

static int info(Manager& m, const std::string& what)
{
    Manifest manifest;
    std::vector<std::vector<std::string>> rows;
    Json document;
    std::string error, extra;
    Installed now;
    Available a;
    if (what.find('/') != std::string::npos || base::endsWith(what, ".mpk")) {
        Package p;
        if (!openPackage(what, &p, &error)) return fail(error);
        manifest = p.manifest;
        document = describe(manifest);
        document.set("trust", trustText(p.trust));
        document.set("signedBy", p.keyName);
        extra = std::string(trustText(p.trust)) + (p.keyName.empty() ? "" : " by " + p.keyName);
    } else {
        m.load();
        warn(m);
        bool installed = m.find(what, &now), known = m.newest(what, &a);
        if (!installed && !known) return fail(what + ": no such package");
        manifest = known ? a.manifest : now.manifest;
        document = known ? describe(a, m) : describe(now);
        if (known && installed) {
            document.set("trust", now.trust);
            document.set("previousVersion", now.previousVersion);
            document.set("path", now.path);
        }
        std::vector<Json> dependents;
        for (const std::string& id : m.requiredBy(what)) dependents.push_back(id);
        document.set("requiredBy", Json::array(dependents));
        if (installed)
            extra = now.manifest.version + ", " + base::formatDate(now.installedAt) + ", " + now.trust +
                    (now.keyName.empty() ? "" : " by " + now.keyName) +
                    (now.previousVersion.empty() ? "" : ", rollback to " + now.previousVersion + " possible");
        else extra = "no";
    }
    if (json) {
        line(Json::object({{"event", "result"}, {"ok", true}, {"package", document}}));
        return 0;
    }
    printf("%s %s - %s\n\n", manifest.name.c_str(), manifest.version.c_str(), manifest.summary.c_str());
    if (!manifest.description.empty()) printf("%s\n\n", manifest.description.c_str());
    rows.push_back({"Package", manifest.id + " (" + manifest.type + ", " + manifest.architecture + ")"});
    if (!manifest.developer.empty()) rows.push_back({"Developer", manifest.developer});
    if (!manifest.licence.empty()) rows.push_back({"Licence", manifest.licence});
    if (!manifest.homepage.empty()) rows.push_back({"Homepage", manifest.homepage});
    if (a.size) rows.push_back({"Download", base::humanSize(a.size) + " from " + a.repository});
    rows.push_back({"Size", base::humanSize(manifest.installedSize)});
    std::vector<std::string> list;
    for (const Dependency& d : manifest.dependencies) list.push_back(d.id + " " + d.range.str());
    if (!list.empty()) rows.push_back({"Needs", base::join(list, ", ")});
    list.clear();
    for (const Command& c : manifest.commands) list.push_back(c.name);
    if (!list.empty()) rows.push_back({"Commands", base::join(list, ", ")});
    rows.push_back({base::endsWith(what, ".mpk") ? "Signature" : "Installed", extra});
    table(rows);
    return 0;
}

static int list(Manager& m, bool updates)
{
    if (updates) {
        m.load();
        warn(m);
        std::vector<Change> changes = m.updates();
        if (json) line(Json::object({{"event", "result"}, {"ok", true}, {"updates", changesJson(changes)}}));
        else if (changes.empty()) puts("Everything is up to date.");
        else showChanges(changes);
        return 0;
    }
    std::vector<Json> documents;
    std::vector<std::vector<std::string>> rows;
    for (const Installed& i : m.installed()) {
        documents.push_back(describe(i));
        rows.push_back({i.manifest.id, i.manifest.version, i.manifest.summary +
                        (i.trust == trustText(Trust::Trusted) ? "" : " [" + i.trust + "]")});
    }
    if (json) line(Json::object({{"event", "result"}, {"ok", true}, {"packages", Json::array(documents)}}));
    else if (rows.empty()) puts("No packages are installed.");
    else table(rows);
    return 0;
}

static int files(Manager& m, const std::string& id)
{
    Installed i;
    if (!m.find(id, &i)) return fail(id + ": is not installed");
    std::vector<Json> paths;
    for (const PackageFile& f : i.manifest.files) paths.push_back(i.path + "/" + f.path);
    for (const Command& c : i.manifest.commands)
        paths.push_back(base::rootPath("/Library/Commands/" + c.name));
    if (json) line(Json::object({{"event", "result"}, {"ok", true}, {"files", Json::array(paths)}}));
    else for (const Json& p : paths) puts(p.asString().c_str());
    return 0;
}

static int verify(Manager& m, std::vector<std::string> ids)
{
    std::string error;
    bool intact = true;
    std::vector<Json> report;
    if (ids.empty())
        for (const Installed& i : m.installed()) ids.push_back(i.manifest.id);
    for (const std::string& id : ids) {
        std::vector<std::string> problems;
        if (!m.verify(id, &problems, &error)) return fail(error);
        intact = intact && problems.empty();
        std::vector<Json> texts;
        for (const std::string& p : problems) {
            texts.push_back(p);
            if (!json) printf("%s: %s\n", id.c_str(), p.c_str());
        }
        if (!json && problems.empty()) printf("%s: intact\n", id.c_str());
        report.push_back(Json::object({{"id", id}, {"problems", Json::array(texts)}}));
    }
    if (json) line(Json::object({{"event", "result"}, {"ok", true}, {"intact", intact}, {"packages", Json::array(report)}}));
    return intact ? 0 : 1;
}

static int repo(Manager& m, const std::vector<std::string>& args)
{
    std::vector<Repository> all = m.repositories();
    std::string error;
    if (args.empty() || args[0] == "list") {
        std::vector<Json> list;
        std::vector<std::vector<std::string>> rows;
        for (const Repository& r : all) {
            list.push_back(Json::object({{"name", r.name}, {"url", r.url}, {"enabled", r.enabled}}));
            rows.push_back({r.name, r.url, r.enabled ? "" : "(disabled)"});
        }
        if (json) line(Json::object({{"event", "result"}, {"ok", true}, {"repositories", Json::array(list)}}));
        else if (rows.empty()) puts("No repositories are configured.");
        else table(rows);
        return 0;
    }
    if (!m.canModify()) return fail("only the administrator (root) can change repositories");
    if (args[0] == "add" && args.size() == 3) {
        all.push_back({args[1], args[2], true});
    } else if (args.size() == 2 && (args[0] == "remove" || args[0] == "enable" || args[0] == "disable")) {
        auto r = std::find_if(all.begin(), all.end(), [&](const Repository& x) { return x.name == args[1]; });
        if (r == all.end()) return fail(args[1] + ": no such repository");
        if (args[0] == "remove") all.erase(r);
        else r->enabled = args[0] == "enable";
    } else {
        return usage(stderr), 2;
    }
    if (!m.setRepositories(all, &error)) return fail(error);
    if (json) line(Json::object({{"event", "result"}, {"ok", true}}));
    return 0;
}

int main(int argc, char** argv)
{
    Options options;
    bool updates = false;
    std::vector<std::string> args;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "-y" || a == "--yes") yes = true;
        else if (a == "-n" || a == "--dry-run") options.dryRun = true;
        else if (a == "--json") json = true;
        else if (a == "--allow-unsigned") options.allowUnsigned = true;
        else if (a == "--allow-downgrade") options.allowDowngrade = true;
        else if (a == "--updates") updates = true;
        else if (a == "-h" || a == "--help") return usage(stdout), 0;
        else if (a.size() > 1 && a[0] == '-') {
            fprintf(stderr, "minipkg: unknown option %s\n", a.c_str());
            return 2;
        } else args.push_back(a);
    }
    if (args.empty()) return usage(stderr), 2;
    std::string command = args[0], error;
    args.erase(args.begin());
    Manager m;

    if (command == "help") return usage(stdout), 0;
    if (command == "search") return search(m, args);
    if (command == "list") return list(m, updates);
    if (command == "verify") return verify(m, args);
    if (command == "repo") return repo(m, args);
    if (command == "info" && args.size() == 1) return info(m, args[0]);
    if (command == "files" && args.size() == 1) return files(m, args[0]);
    if (command == "install" && !args.empty())
        return change(m, options, [&](const Options& o, std::vector<Change>* c, std::string* e) {
            return m.install(args, o, c, e); });
    if (command == "upgrade") {
        return change(m, options, [&](const Options& o, std::vector<Change>* c, std::string* e) {
            return m.upgrade(args, o, c, e); });
    }
    if (command == "remove" && !args.empty())
        return change(m, options, [&](const Options& o, std::vector<Change>* c, std::string* e) {
            return m.remove(args, o, c, e); });
    if (command == "rollback" && args.size() == 1)
        return change(m, options, [&](const Options& o, std::vector<Change>* c, std::string* e) {
            return m.rollback(args[0], o, c, e); });
    if (command == "update") {
        if (!m.canModify()) return fail("only the administrator (root) can update the package lists");
        bool ok = m.load(true);
        warn(m);
        size_t n = m.available().size();
        if (json) line(Json::object({{"event", "result"}, {"ok", ok}, {"packages", static_cast<int64_t>(n)}}));
        else printf("%zu packages available.\n", n);
        return ok ? 0 : 1;
    }
    if (command == "clean") {
        uint64_t freed = m.clean(&error);
        if (!error.empty()) return fail(error);
        if (json) line(Json::object({{"event", "result"}, {"ok", true}, {"freed", static_cast<int64_t>(freed)}}));
        else printf("%s freed.\n", base::humanSize(freed).c_str());
        return 0;
    }
    if (command == "recover") {
        std::string what;
        if (!m.recover(&what, &error)) return fail(error);
        if (json) line(Json::object({{"event", "result"}, {"ok", true}, {"text", what}}));
        else if (!what.empty()) printf("minipkg: %s\n", what.c_str());
        return 0;
    }
    usage(stderr);
    return 2;
}
