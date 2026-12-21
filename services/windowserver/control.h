// Control socket for tests: AF_UNIX stream, one command per line, one answer
// line ("ok ..." or "error ...").  docs/WINDOWSERVER.md lists the commands.
#pragma once

#include <poll.h>

#include <string>
#include <vector>

#include "server.h"

namespace ws {

class Control {
public:
    Control(Server& server, const std::string& path);
    ~Control();
    bool ok() const { return listen_ >= 0; }
    void collect(std::vector<struct pollfd>& fds);
    void dispatch(const std::vector<struct pollfd>& fds, size_t first, size_t count);
    void tick();                        // answers of commands that had to wait
    bool waiting() const;

private:
    struct Conn {
        int fd = -1;
        std::string in;
        bool waitIdle = false;
        Nanos deadline = 0;             // real time
    };
    void line(Conn& c, const std::string& text);
    void reply(Conn& c, const std::string& text);
    std::string run(Conn& c, const std::vector<std::string>& args, const std::string& rest);
    std::string windowsJson() const;

    Server& s_;
    std::string path_;
    int listen_ = -1;
    std::vector<Conn> conns_;
    std::vector<int> polled_;
};

}  // namespace ws
