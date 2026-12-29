#include <pcbridge/apps.h>
#include <pcbridge/link.h>
#include <base/apps.h>
#include <cstdio>

int main(int argc, char** argv)
{
    if (argc == 2 && std::string(argv[1]) == "--windows") return pcbridge::command(1, argv);
    if (pcbridge::Endpoint(pcbridge::Helper::Desktop).port) {
        if (argc == 2 && std::string(argv[1]) == "--status") {
            puts("Telegram Desktop: Linux kit installed");
            return 0;
        }
        if (argc != 1) {
            puts("Usage: telegram [--status|--windows]");
            return 2;
        }
        auto launched = base::launchApp("pcapps", {"--linux=telegram"});
        if (!launched.ok) fprintf(stderr, "telegram: %s\n", launched.error.c_str());
        return launched.ok ? 0 : 1;
    }
    return pcbridge::command(argc, argv);
}
