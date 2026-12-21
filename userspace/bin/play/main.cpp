// play - plays sound files.
#include <audio/audio.h>
#include <getopt.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static volatile sig_atomic_t interrupted;
static void onSignal(int) { interrupted = 1; }

// Single keys while a file plays, if the input is a terminal.
class Keys {
public:
    Keys()
    {
        if (!isatty(0) || tcgetattr(0, &old_)) return;
        struct termios raw = old_;
        raw.c_lflag &= ~(tcflag_t(ICANON) | tcflag_t(ECHO));
        raw.c_cc[VMIN] = 0, raw.c_cc[VTIME] = 0;
        active_ = !tcsetattr(0, TCSANOW, &raw);
    }
    ~Keys() { if (active_) tcsetattr(0, TCSANOW, &old_); }
    bool active() const { return active_; }
    // A character, 'U' 'D' 'R' 'L' for arrows, 0 = none within the time.
    int read(int timeoutMs)
    {
        if (!active_) {
            poll(nullptr, 0, timeoutMs);
            return 0;
        }
        struct pollfd p = {0, POLLIN, 0};
        char c;
        if (poll(&p, 1, timeoutMs) <= 0 || ::read(0, &c, 1) != 1) return 0;
        if (c != 27) return c >= 'A' && c <= 'Z' ? c + 32 : c;
        char rest[2];
        if (poll(&p, 1, 20) <= 0 || ::read(0, rest, 2) != 2 || (rest[0] != '[' && rest[0] != 'O')) return 'q';
        return rest[1] == 'A' ? 'U' : rest[1] == 'B' ? 'D' : rest[1] == 'C' ? 'R' : rest[1] == 'D' ? 'L' : 0;
    }
private:
    struct termios old_ = {};
    bool active_ = false;
};

static std::string clockText(double seconds)
{
    if (seconds < 0) return "--:--";
    int s = int(seconds);
    char text[32];
    if (s >= 3600) snprintf(text, sizeof(text), "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(text, sizeof(text), "%d:%02d", s / 60, s % 60);
    return text;
}

static void progress(audio::Player& player)
{
    double at = player.position(), length = player.duration();
    int width = 80;
    struct winsize size;
    if (!ioctl(1, TIOCGWINSZ, &size) && size.ws_col) width = size.ws_col;
    std::string line = (player.state() == audio::Player::Paused ? "  paused  " : "  ") + clockText(at) + " / " +
                       clockText(length);
    std::string tail = "  volume " + std::to_string(player.volume());
    int bar = width - int(line.size() + tail.size()) - 6;
    if (bar >= 10 && length > 0) {
        int done = std::clamp(int(at / length * bar + 0.5), 0, bar);
        line += "  [" + std::string(size_t(done), '=') + std::string(size_t(bar - done), ' ') + "]";
    }
    line += tail;
    if (int(line.size()) >= width) line.resize(size_t(std::max(width - 1, 1)));
    printf("\r\033[K%s", line.c_str());
    fflush(stdout);
}

int main(int argc, char** argv)
{
    static const struct option names[] = {{"list-formats", no_argument, nullptr, 'f'},
                                          {"info", no_argument, nullptr, 'i'},
                                          {"quiet", no_argument, nullptr, 'q'},
                                          {"volume", required_argument, nullptr, 'v'},
                                          {"start", required_argument, nullptr, 's'},
                                          {"help", no_argument, nullptr, 'h'},
                                          {nullptr, 0, nullptr, 0}};
    bool quiet = false, onlyInfo = false;
    int volume = 100;
    double start = 0;
    for (int c; (c = getopt_long(argc, argv, "qhiv:s:", names, nullptr)) != -1;) {
        if (c == 'f') {
            for (auto& f : audio::Decoder::formats()) printf("%-58s %s\n", f.name, f.extensions);
            return 0;
        }
        if (c == 'q') quiet = true;
        if (c == 'i') onlyInfo = true;
        if (c == 'v') volume = std::clamp(atoi(optarg), 0, 100);
        if (c == 's') start = std::max(atof(optarg), 0.0);
        if (c == 'h' || c == '?') {
            FILE* to = c == 'h' ? stdout : stderr;
            fprintf(to, "usage: play [-q] [-i] [-v VOLUME] [-s SECONDS] FILE...\n"
                        "       play --list-formats\n"
                        "  -q  no output    -i  show information only    -s  start there\n"
                        "Keys: space pause, left/right 5 seconds, up/down volume, n next file, q quit\n");
            return c == 'h' ? 0 : 2;
        }
    }
    if (optind == argc) {
        fprintf(stderr, "play: no file given (see play --help)\n");
        return 2;
    }
    struct sigaction action = {};
    action.sa_handler = onSignal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);

    int failures = 0;
    bool stop = false, told = false;
    Keys keys;
    for (int i = optind; i < argc && !stop && !interrupted; i++) {
        if (!quiet || onlyInfo) {
            std::string error;
            auto d = audio::Decoder::open(argv[i], &error);
            if (!d) {
                fprintf(stderr, "play: %s: %s\n", argv[i], error.c_str());
                failures++;
                continue;
            }
            auto& info = d->info();
            auto& tags = d->tags();
            printf("%s\n", argv[i]);
            if (!tags.title.empty())
                printf("  %s%s%s%s%s\n", tags.title.c_str(), tags.artist.empty() ? "" : " - ", tags.artist.c_str(),
                       tags.album.empty() ? "" : ", ", tags.album.c_str());
            printf("  %s", info.format.c_str());
            if (info.format.find(info.codec) == std::string::npos) printf(", %s", info.codec.c_str());
            printf(", %d Hz, %d channel%s", info.rate, info.sourceChannels, info.sourceChannels == 1 ? "" : "s");
            if (info.bits) printf(", %d bit", info.bits);
            printf(", %d kbit/s, %s\n", info.bitrate, clockText(info.duration()).c_str());
            if (onlyInfo) continue;
        }
        if (!told) {
            told = true;
            audio::Status s = audio::status();
            if (s.service && !s.device && !quiet)
                fprintf(stderr, "play: %s, nothing will be heard\n",
                        s.busy ? "the sound device is used by another program" : "no sound device");
        }
        audio::Player player;
        player.setVolume(volume);
        player.load(argv[i]);
        if (start > 0) player.seek(start);
        bool shown = !quiet && isatty(1);
        for (;;) {
            auto state = player.state();
            if (state == audio::Player::Failed) {
                fprintf(stderr, "%splay: %s: %s\n", shown ? "\r\033[K" : "", argv[i], player.error().c_str());
                failures++;
                break;
            }
            if (state == audio::Player::Ended) break;
            if (shown) progress(player);
            int key = keys.read(100);
            if (key == ' ' || key == 'p') player.toggle();
            else if (key == 'R') player.seek(player.position() + 5);
            else if (key == 'L') player.seek(player.position() - 5);
            else if (key == 'U') player.setVolume(player.volume() + 5);
            else if (key == 'D') player.setVolume(player.volume() - 5);
            else if (key == 'q') stop = true;
            if (key == 'n' || stop || interrupted) break;
        }
        if (shown) printf("\r\033[K");
        fflush(stdout);
    }
    return interrupted ? 130 : failures ? 1 : 0;
}
