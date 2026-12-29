#include <wincompat/programs.h>
#include <wincompat/storage.h>
#include <base/apps.h>
#include <base/system.h>
#include <cstdio>
#include <unistd.h>

namespace
{
using namespace wincompat;

int error(const string& message)
{
    string safe;
    for (unsigned char c : message)
        if (c >= 32 && c != 127) safe += char(c);
    fprintf(stderr, "winrun: %s\n", safe.c_str());
    return 1;
}

int help()
{
    puts("winrun [--info | --gui] FILE.exe [arguments ...]");
    puts("winrun --list");
    puts("Example: winrun Hello32.exe MiniOS");
    return 0;
}
}

int main(int argc, char** argv)
{
    using namespace wincompat;
    if (argc < 2 || string(argv[1]) == "--help") return help();
    if (string(argv[1]) == "--list") {
        for (const string& dir : {importsFolder(), string(examplesFolder)})
            for (const auto& file : programs(dir)) puts(file.c_str());
        return 0;
    }
    bool inspect = string(argv[1]) == "--info", graphical = string(argv[1]) == "--gui";
    int first = inspect || graphical ? 2 : 1;
    if (argc <= first) return help(), 2;
    string path = resolve(argv[first]), bytes, reason;
    if (!readProgram(path, bytes, reason)) return error(reason);
    vector<string> args{base::pathName(path)};
    for (int i = first + 1; i < argc; ++i) args.push_back(argv[i]);
    Runtime run;
    if (!run.load(bytes, args)) return error(run.error());
    const auto& info = run.program();
    if (inspect) {
        printf("%s: %s %s Windows %s, %u bytes, entry RVA 0x%x, %u imports\n",
               info.name.c_str(), info.x64 ? "PE32+" : "PE32", info.x64 ? "x64" : "x86",
               info.graphical ? "desktop" : "console", info.imageBytes, info.entryRva, info.imports);
        for (auto& lib : info.libraries) puts(lib.c_str());
        return 0;
    }
    if (graphical || info.graphical) {
        if (args.size() > 1) return error("Desktop programs take a single EXE path");
        auto result = base::launchApp("winexe", {path});
        return result.ok ? 0 : error(result.error);
    }
    Storage storage;
    if (!storage.attach(run, bytes, reason)) return error(reason);
    string().swap(bytes);
    size_t printed = 0;
    for (;;) {
        State state = run.step(base::nowMs());
        if (!storage.commit(run, reason)) return error(reason);
        auto& out = run.output();
        if (out.size() > printed) {
            fwrite(out.data() + printed, 1, out.size() - printed, stdout);
            fflush(stdout);
            printed = out.size();
        }
        if (state == State::Exited) return int(run.exitCode() & 255);
        if (state == State::Error) return error(run.error());
        if (state == State::Sleeping) { usleep(10000); continue; }
        if (state == State::Input) {
            char line[4096];
            if (!fgets(line, sizeof line, stdin)) run.endInput();
            else {
                string s(line);
                while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
                run.submit(s);
                // The terminal line discipline already echoed the input.
                printed = run.output().size();
            }
        }
        if (state == State::Dialog || state == State::Messages)
            return error("Program needs a desktop. Start it with winrun --gui or open it in Files");
    }
}
