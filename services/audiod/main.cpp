// audiod - mixes the sound of all programs.  See docs/AUDIO.md.
#include <base/files.h>
#include <base/system.h>
#include <getopt.h>
#include <minios.h>
#include <signal.h>
#include <sys/resource.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include "server.h"

static audiod::Server* server;

static void onSignal(int) { server->stop(); }

int main(int argc, char** argv)
{
    audiod::ServerOptions options;
    options.socket = base::rootPath(LUMA_AUDIO_SOCKET);
    static const struct option names[] = {
        {"socket", required_argument, nullptr, 's'}, {"device", required_argument, nullptr, 'd'},
        {"wav", required_argument, nullptr, 'w'},    {"rate", required_argument, nullptr, 'r'},
        {"latency", required_argument, nullptr, 'l'}, {"idle", required_argument, nullptr, 'i'},
        {nullptr, 0, nullptr, 0}};
    for (int c; (c = getopt_long(argc, argv, "", names, nullptr)) != -1;) {
        switch (c) {
        case 's': options.socket = optarg; break;
        case 'd': options.engine.device = optarg; break;
        case 'w': options.engine.wavFile = optarg; break;
        case 'r': options.engine.wavRate = std::clamp(atoi(optarg), 8000, 192000); break;
        case 'l': options.engine.targetMs = std::clamp(atoi(optarg), 10, 500); break;
        case 'i': options.engine.idleMs = std::clamp(atoi(optarg), 0, 3600000); break;
        default:
            fprintf(stderr,
                    "usage: audiod [--device /dev/audio0] [--wav FILE [--rate HZ]]\n"
                    "              [--latency MS] [--idle MS] [--socket PATH]\n"
                    "  --wav      write what would be heard to a file instead of the device\n"
                    "  --latency  least sound queued in the device, default 40\n"
                    "  --idle     silence before the device is switched off, default 5000\n");
            return 2;
        }
    }
    signal(SIGPIPE, SIG_IGN);
    // Little work, but always on time.  Needs root; without it, it may stutter.
    if (setpriority(PRIO_PROCESS, 0, -15) < 0) {}

    auto running = std::make_unique<audiod::Server>(options);
    std::string error;
    if (!running->listen(&error)) {
        base::logError("%s", error.c_str());
        return 1;
    }
    server = running.get();
    signal(SIGTERM, onSignal);
    signal(SIGINT, onSignal);
    running->run();
    signal(SIGTERM, SIG_IGN);
    signal(SIGINT, SIG_IGN);
    return 0;
}
