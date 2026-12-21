#include "solver.h"

#include <algorithm>

namespace pkg {

const Installed* Solver::current(const std::string& id) const
{
    for (const Installed& i : *installed)
        if (i.manifest.id == id) return &i;
    return nullptr;
}

std::string Solver::who(const Request& r) const
{
    if (r.by.empty()) return "you asked for " + r.id + " " + r.range.str();
    auto c = chosen.find(r.by);
    std::string version = c == chosen.end() ? "" : " " + c->second.manifest->version;
    return r.by + version + " needs " + r.id + " " + r.range.str();
}

std::vector<Choice> Solver::candidates(const Request& r) const
{
    std::vector<Choice> list;
    for (size_t i = 0; i < files->size(); i++)
        if ((*files)[i].manifest.id == r.id) return {{Choice::File, &(*files)[i].manifest, i, false}};
    const Installed* now = current(r.id);
    if (now && !r.newest) list.push_back({Choice::Keep, &now->manifest, 0, false});
    for (size_t i = 0; i < available->size(); i++) {
        const Manifest& m = (*available)[i].manifest;
        if (m.id != r.id) continue;
        int order = now ? compare(m.parsedVersion, now->manifest.parsedVersion) : 1;
        if (order > 0 || (order < 0 && allowDowngrade)) list.push_back({Choice::Repository, &m, i, false});
    }
    if (now && r.newest) {              // between the newer and the older versions
        auto older = std::find_if(list.begin(), list.end(), [&](const Choice& c) {
            return compare(c.manifest->parsedVersion, now->manifest.parsedVersion) < 0;
        });
        list.insert(older, {Choice::Keep, &now->manifest, 0, false});
    }
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Choice& c) {
        return !r.range.matches(c.manifest->parsedVersion);
    }), list.end());
    return list;
}

bool Solver::next(std::vector<Request>& agenda, size_t at)
{
    if (++steps_ > 20000 || agenda.size() > 2000) return fail("the dependencies are too complicated");
    if (at == agenda.size()) return acceptable();
    Request r = agenda[at];             // a copy: the agenda grows below
    if (auto old = chosen.find(r.id); old != chosen.end()) {
        if (r.range.matches(old->second.manifest->parsedVersion)) return next(agenda, at + 1);
        std::string other;
        for (size_t i = 0; i < at; i++)
            if (agenda[i].id == r.id) { other = who(agenda[i]); break; }
        return fail("conflict: " + who(r) + ", but " +
                    (other.empty() ? r.id + " " + old->second.manifest->version + " was chosen" : other));
    }
    std::vector<Choice> list = candidates(r);
    if (list.empty()) {
        std::string versions;
        for (const Available& a : *available)
            if (a.manifest.id == r.id) versions += (versions.empty() ? "" : ", ") + a.manifest.version;
        if (const Installed* now = current(r.id))
            versions = "installed: " + now->manifest.version + (versions.empty() ? "" : "; available: ") + versions;
        else if (!versions.empty())
            versions = "available: " + versions;
        if (r.by.empty() && versions.empty()) return fail(r.id + ": no such package");
        return fail(who(r) + (versions.empty() ? ", which is in no repository"
                                               : ", but no version fits (" + versions + ")"));
    }
    size_t size = agenda.size();
    for (Choice& c : list) {
        c.automatic = !r.by.empty();
        chosen[r.id] = c;
        for (const Dependency& d : c.manifest->dependencies) agenda.push_back({d.id, d.range, r.id, false});
        if (next(agenda, at + 1)) return true;
        agenda.resize(size);
        chosen.erase(r.id);
        if (steps_ > 20000) break;
    }
    return false;
}

// The rest of the system has to go on working, too.
bool Solver::acceptable()
{
    for (const Installed& i : *installed) {
        if (chosen.count(i.manifest.id)) continue;      // its dependencies were requests
        for (const Dependency& d : i.manifest.dependencies) {
            auto c = chosen.find(d.id);
            if (c == chosen.end() || c->second.source == Choice::Keep ||
                d.range.matches(c->second.manifest->parsedVersion))
                continue;
            return fail("conflict: the installed " + i.manifest.id + " " + i.manifest.version + " needs " +
                        d.id + " " + d.range.str() + ", not " + c->second.manifest->version);
        }
    }
    std::map<std::string, int> state;
    for (const auto& [id, c] : chosen) {
        std::vector<std::string> path;
        if (findCycle(id, &path, &state))
            return fail("packages depend on each other in a circle: " + base::join(path, " -> "));
    }
    return true;
}

bool Solver::findCycle(const std::string& id, std::vector<std::string>* path,
                       std::map<std::string, int>* state) const
{
    int& mark = (*state)[id];           // 1 = on the path, 2 = done
    path->push_back(id);
    if (mark == 1) {
        path->erase(path->begin(), std::find(path->begin(), path->end(), id));
        return true;
    }
    auto c = chosen.find(id);
    if (mark == 0 && c != chosen.end()) {
        mark = 1;
        for (const Dependency& d : c->second.manifest->dependencies)
            if (findCycle(d.id, path, state)) return true;
    }
    (*state)[id] = 2;
    path->pop_back();
    return false;
}

bool Solver::solve(const std::vector<Request>& requests, std::string* error)
{
    std::vector<Request> agenda = requests;
    chosen.clear();
    error_.clear();
    steps_ = 0;
    if (next(agenda, 0)) return true;
    chosen.clear();
    return set(error, error_);
}

std::vector<std::string> Solver::order() const
{
    std::vector<std::string> done;
    std::function<void(const std::string&)> visit = [&](const std::string& id) {
        auto c = chosen.find(id);
        if (c == chosen.end() || std::find(done.begin(), done.end(), id) != done.end()) return;
        for (const Dependency& d : c->second.manifest->dependencies) visit(d.id);
        done.push_back(id);
    };
    for (const auto& [id, c] : chosen) visit(id);
    return done;
}

}  // namespace pkg
