// windowserver: the Luma window server and compositor.
//
//   windowserver                       on /dev/fb0 and /dev/input
//   windowserver --headless 1280x800 [--socket PATH] [--tokens PATH]
//                [--control PATH] [--manual-clock]
#include <signal.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <base/system.h>

#include "server.h"

static ws::Server* theServer;

static void onSignal(int)
{
    if (theServer) theServer->quitRequested = true;     // the loop wakes with EINTR
}

int main(int argc, char** argv)
{
    ws::Options options;
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : nullptr;
        if (!strcmp(a, "--headless") && value) {
            int w = 0, h = 0;
            if (sscanf(value, "%dx%d", &w, &h) != 2 || w < 320 || h < 200 || w > 8192 || h > 8192) {
                fprintf(stderr, "windowserver: bad size %s (320x200 to 8192x8192)\n", value);
                return 2;
            }
            options.headless = true;
            options.width = w;
            options.height = h;
            i++;
        } else if (!strcmp(a, "--socket") && value) {
            options.socketPath = value, i++;
        } else if (!strcmp(a, "--tokens") && value) {
            options.tokensPath = value, i++;
        } else if (!strcmp(a, "--control") && value) {
            options.controlPath = value, i++;
        } else if (!strcmp(a, "--manual-clock")) {
            options.manualClock = true;
        } else {
            fprintf(stderr, "usage: windowserver [--headless WxH] [--socket PATH] [--tokens PATH]\n"
                            "                    [--control PATH] [--manual-clock]\n");
            return 2;
        }
    }
    ws::Server server(options);
    theServer = &server;
    struct sigaction sa {};
    sa.sa_handler = onSignal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);
    std::string error;
    if (!server.start(&error)) {
        base::logError("%s", error.c_str());
        return 1;
    }
    int status = server.run();
    theServer = nullptr;
    return status;              // ~Server gives the display back to the console
}
