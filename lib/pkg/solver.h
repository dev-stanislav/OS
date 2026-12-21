// Chooses one version of every package that is needed.
#pragma once

#include "internal.h"

#include <map>

namespace pkg {

struct Request {
    std::string id;
    Range range;
    std::string by;             // who needs it, "" = the user
    bool newest = false;        // prefer an update to the installed version
};

struct Choice {
    enum Source { Keep, File, Repository } source = Keep;
    const Manifest* manifest = nullptr;
    size_t index = 0;           // into files or available
    bool automatic = false;
};

// Depth-first search with full backtracking: complete for the small numbers of
// packages here, and bounded for hostile indexes.
class Solver {
public:
    const std::vector<Installed>* installed = nullptr;
    const std::vector<Available>* available = nullptr;
    const std::vector<Package>* files = nullptr;
    bool allowDowngrade = false;

    bool solve(const std::vector<Request>& requests, std::string* error);
    std::map<std::string, Choice> chosen;
    std::vector<std::string> order() const;     // dependencies first

private:
    const Installed* current(const std::string& id) const;
    std::vector<Choice> candidates(const Request& r) const;
    bool next(std::vector<Request>& agenda, size_t at);
    bool acceptable();
    bool findCycle(const std::string& id, std::vector<std::string>* path,
                   std::map<std::string, int>* state) const;
    bool fail(const std::string& text) { if (error_.empty()) error_ = text; return false; }
    std::string who(const Request& r) const;

    std::string error_;
    int steps_ = 0;
};

}  // namespace pkg
