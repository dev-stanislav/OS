// The socket side: connections, the protocol, settings of the session's user.
#pragma once

#include <base/prefs.h>
#include <luma/audio.h>

#include <memory>
#include <string>
#include <vector>

#include "engine.h"

namespace audiod {

struct ServerOptions {
    std::string socket;         // path
    EngineOptions engine;
};

class Server {
public:
    explicit Server(ServerOptions options);
    ~Server();
    bool listen(std::string* error);
    void run();                 // until stop()
    void stop();                // from any thread or a signal handler

private:
    struct Connection {
        int fd = -1;
        uint32_t uid = 0, pid = 0;
        uint32_t stream = 0;    // id, 0 = none
        bool watch = false, notify = false;
    };
    struct AppVolume {
        uint32_t uid;
        std::string app;
        uint32_t volume;
        bool muted;
    };
    void accept();
    bool receive(Connection& c);                // false: close it
    int handle(Connection& c, const luma_audio_request& r);
    int open(Connection& c, const luma_audio_request& r);
    void info(Connection& c);
    void reply(Connection& c, uint32_t op, int status, uint32_t value = 0, int fd = -1);
    void close(Connection& c);
    Stream* find(Mixer& mixer, uint32_t id);
    AppVolume* appVolume(uint32_t uid, const std::string& app, bool create);
    void applyAppVolumes(Mixer& mixer);
    void askForUser(uint32_t hint);
    void readUser();
    void useSettings(uint32_t uid);
    void applySettings();

    ServerOptions options_;
    Engine engine_;
    int listener_ = -1, pipe_[2] = {-1, -1};
    bool stop_ = false;
    std::vector<std::unique_ptr<Connection>> connections_;
    std::vector<AppVolume> volumes_;            // remembered while audiod runs
    struct Linger { uint32_t stream; uint64_t until; };
    std::vector<Linger> lingering_;
    uint32_t nextId_ = 1;
    // Whose volume counts: the user of the graphical session, otherwise the
    // last one who played something.
    std::unique_ptr<base::Prefs> prefs_;
    uint32_t settingsUid_ = 0;
    int session_ = -1;
    uint64_t askedAt_ = 0;
};

}  // namespace audiod
