// Fixed launch intents understood by tools/pcapps.py.
#pragma once

#include <string>

namespace pcbridge
{
struct Client {
    const char* id;
    const char* title;
};

inline constexpr Client clients[] = {
    {"telegram", "Telegram Desktop"}, {"codex", "Codex CLI"}, {"steam", "Steam"},
    {"code", "Visual Studio Code"}, {"firefox", "Firefox"}, {"edge", "Microsoft Edge"},
};
inline constexpr unsigned count = sizeof(clients) / sizeof(*clients);

enum class Action : unsigned char { List, Open, Version };
enum class Status : unsigned char { Ready, Started, Missing, Inactive, Busy, Failed, ReadOnly, NoVersion, Offline };

struct Reply {
    Status status = Status::Offline;
    unsigned mask = 0;
    bool readOnly = true;
    std::string version;
    bool installed(unsigned i) const { return i < count && (mask & (1u << i)); }
};

int find(const std::string& name);
bool available();
Reply request(Action op = Action::List, unsigned index = 0);
const char* message(Status status);
int command(int argc, char** argv);
int desktopCommand(int argc, char** argv);
}
