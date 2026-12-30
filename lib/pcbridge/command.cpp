#include <pcbridge/apps.h>
#include <pcbridge/link.h>
#include <base/apps.h>
#include <base/files.h>
#include <cstdio>

namespace pcbridge
{
int desktopCommand(int argc, char** argv)
{
    const auto name = base::pathName(argv[0]);
    const int i = find(name);
    if (i < 0 || (name != "telegram" && name != "steam")) return command(argc, argv);
    if (argc == 2 && std::string(argv[1]) == "--windows") return command(1, argv);
    if (!Endpoint(name == "steam" ? Helper::Steam : Helper::Desktop).port) return command(argc, argv);
    if (argc == 2 && std::string(argv[1]) == "--status") {
        printf("%s: Linux kit installed\n", clients[i].title);
        return 0;
    }
    if (argc != 1) {
        printf("Usage: %s [--status|--windows]\n", name.c_str());
        return argc == 2 && std::string(argv[1]) == "--help" ? 0 : 2;
    }
    auto launched = base::launchApp("pcapps", {"--linux=" + name});
    if (!launched.ok) fprintf(stderr, "%s: %s\n", name.c_str(), launched.error.c_str());
    return launched.ok ? 0 : 1;
}

int command(int argc, char** argv)
{
    const std::string name = base::pathName(argv[0]);
    int i = find(name);
    int offset = 1;
    if (i < 0 && name == "pc") {
        std::string first = argc > 1 ? argv[1] : "--list";
        if (first == "--list" && argc <= 2) {
            auto state = request();
            if (state.status != Status::Ready) {
                fprintf(stderr, "pc: %s\n", message(state.status));
                return 1;
            }
            for (unsigned j = 0; j < count; ++j)
                printf("%-10s %-20s %s\n", clients[j].id, clients[j].title, state.installed(j) ? "installed" : "missing");
            if (state.readOnly) puts(message(Status::ReadOnly));
            return 0;
        }
        i = find(first);
        ++offset;
    }
    std::string flag = argc > offset ? argv[offset] : "";
    bool version = flag == "--version" || flag == "-V";
    if (i < 0 || argc > offset + 1 || (!flag.empty() && !version && flag != "--status")) {
        puts("pc [--list] | pc <telegram|codex|steam|code|firefox|edge> [--status|--version]");
        puts("Opens a separate Windows client. No host commands or arguments are forwarded.");
        return flag == "--help" || (argc == 2 && std::string(argv[1]) == "--help") ? 0 : 2;
    }
    Action op = version ? Action::Version : flag == "--status" ? Action::List : Action::Open;
    Reply state = request(op, op == Action::List ? 0 : i);
    if (state.status == Status::Ready && op == Action::List) {
        printf("%s: %s\n", clients[i].title, state.installed(i) ? "installed" : "missing");
        return state.installed(i) ? 0 : 1;
    }
    if (state.status == Status::Ready && version && !state.version.empty()) {
        printf("%s %s\n", std::string(clients[i].id) == "codex" ? "codex-cli" : clients[i].title,
               state.version.c_str());
        return 0;
    }
    printf("%s: %s\n", clients[i].title, message(state.status));
    return state.status == Status::Started ? 0 : 1;
}
}
