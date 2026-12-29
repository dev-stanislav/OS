#include <pcbridge/apps.h>
#include <pcbridge/link.h>
#include <base/strings.h>
#include <base/system.h>
#include <cstring>

namespace pcbridge
{
int find(const std::string& name)
{
    std::string key = base::lower(base::trim(name));
    if (base::endsWith(key, ".exe")) key.resize(key.size() - 4);
    if (key == "tg" || key == "тг" || key == "телеграм") key = "telegram";
    if (key == "codex-cli" || key == "кодекс") key = "codex";
    if (key == "стім" || key == "стим") key = "steam";
    if (key == "vscode" || key == "vs code") key = "code";
    if (key == "msedge") key = "edge";
    for (unsigned i = 0; i < count; ++i)
        if (key == clients[i].id || key == base::lower(clients[i].title)) return int(i);
    return -1;
}

bool available()
{
    return Endpoint(Helper::Apps).port != 0;
}

Reply request(Action op, unsigned index)
{
    if (index >= count || (op == Action::List && index)) return {};
    Endpoint endpoint(Helper::Apps);
    HostLink link;
    if (!link.open(endpoint)) return {};
    std::string data = endpoint.hello;
    data += char(op);
    data += char(index);
    unsigned char reply[40] = {};
    auto until = base::nowMs() + (op == Action::Version ? 5200 : 1500);
    if (!link.transfer(data.data(), data.size(), true, until) ||
        !link.transfer(reply, sizeof(reply), false, until) || memcmp(reply, "PCA1", 4) ||
        reply[4] > unsigned(Status::NoVersion) || reply[6] > 1 || reply[7]) return {};
    Reply out{Status(reply[4]), reply[5], bool(reply[6]), {}};
    for (unsigned i = 8; i < sizeof(reply) && reply[i]; ++i) {
        unsigned char c = reply[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '+' || c == '-')) return {};
        out.version += char(c);
    }
    return out;
}

const char* message(Status status)
{
    switch (status) {
    case Status::Ready: return "Connected to Windows";
    case Status::Started: return "Opened in Windows. Use Alt+Tab to switch windows.";
    case Status::Missing: return "Client not found in the standard Windows folders.";
    case Status::Inactive: return "Click the QEMU window and try again.";
    case Status::Busy: return "The Windows launcher is busy. Try again in a moment.";
    case Status::Failed: return "Windows could not open this client.";
    case Status::ReadOnly: return "Check mode. Opening Windows apps is disabled.";
    case Status::NoVersion: return "Version unavailable.";
    default: return "Start MiniOS with Start MiniOS.cmd on Windows and Python 3.";
    }
}
}
