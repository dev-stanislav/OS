#include <base/apps.h>
#include <base/files.h>
#include <pcbridge/link.h>
#include <cstdio>
#include <string>
#include <unistd.h>

int main(int argc, char** argv)
{
    std::string file = argc == 2 ? argv[1] : "";
    if (argc > 2 || file == "--help") {
        puts("wine [--status|file.exe|file.msi]");
        return argc == 2 ? 0 : 2;
    }
    if (!pcbridge::Endpoint(pcbridge::Helper::Wine).port) {
        puts("Run Setup Wine.cmd and restart MiniOS.");
        return 1;
    }
    if (file == "--status") {
        puts("Wine: Linux kit installed (offline)");
        return 0;
    }
    std::vector<std::string> args{"--linux=wine"};
    if (argc == 2) {
        char cwd[4096];
        if (file.empty() || !getcwd(cwd, sizeof(cwd))) return 2;
        if (file.front() != '/') file = base::pathJoin(cwd, file);
        auto ext = base::pathExtension(file);
        if ((ext != "exe" && ext != "msi") || access(file.c_str(), R_OK) != 0) {
            puts("wine: select a readable EXE or MSI");
            return 2;
        }
        args.push_back(base::pathNormalize(file));
    }
    auto result = argc == 1 ? base::launchApp("winevm") : base::launchApp("pcapps", args);
    if (!result.ok) fprintf(stderr, "wine: %s\n", result.error.c_str());
    return result.ok ? 0 : 1;
}
