// The whole path: library -> socket and shared ring -> service -> output.
// The service runs in a process of its own and writes what would be heard to a
// WAV file, plays to nothing, or to a pipe that imitates /dev/audio0.
#include <audio/audio.h>
#include <audio/dsp.h>
#include <base/files.h>
#include <base/prefs.h>
#include <errno.h>
#include <fcntl.h>
#include <minios/audio.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdarg>
#include <memory>

#include "check.h"
#include "lib/audio/client.h"
#include "services/audiod/server.h"

using audio::Output;
using audio::Player;

static std::string root;

// --- /dev/audio0 made of a named pipe: a period is played every 10 ms ------------
static int devicePipe = -1;         // the service's descriptor
static unsigned deviceVolume, deviceFormat[2];
extern "C" int ioctl(int fd, unsigned long request, ...) noexcept
{
    va_list ap;
    va_start(ap, request);
    void* arg = va_arg(ap, void*);
    va_end(ap);
    if ((request & 0xff00) != 0x4100) return int(syscall(SYS_ioctl, fd, request, arg));
    auto info = static_cast<audio_info*>(arg);
    devicePipe = fd;
    switch (request) {
    case AUDIO_GETINFO:
        *info = {44100, 2, 16, 1764, 1764 * 16, 50, 0, "testpipe"};
        return 0;
    case AUDIO_SETFORMAT:           // hardware with one rate
        deviceFormat[0] = info->rate = 44100, deviceFormat[1] = info->channels = 2;
        info->bits = 16;
        return 0;
    case AUDIO_SETVOLUME: deviceVolume = unsigned(uintptr_t(arg)); return 0;
    case AUDIO_GETDELAY: {
        int queued = 0;
        if (syscall(SYS_ioctl, fd, FIONREAD, &queued) < 0) return -1;
        struct pollfd p = {fd, POLLOUT, 0};
        if (poll(&p, 1, 0) > 0 && (p.revents & POLLERR)) {      // no reader: unplugged
            errno = ENODEV;
            return -1;
        }
        *static_cast<uint32_t*>(arg) = uint32_t(queued);
        return 0;
    }
    default: return 0;
    }
}

struct Service {
    pid_t pid = -1;
    std::string wav = root + "/out.wav";
    explicit Service(const char* kind, int idleMs = 5000)
    {
        audiod::ServerOptions o;
        o.socket = base::rootPath(LUMA_AUDIO_SOCKET);
        o.engine.device = root + "/dev-audio0";
        o.engine.idleMs = idleMs;
        if (!strcmp(kind, "wav")) o.engine.wavFile = wav;
        unlink(wav.c_str());
        pid = fork();
        if (!pid) {
            static audiod::Server* server;
            signal(SIGPIPE, SIG_IGN);
            {
                audiod::Server s(o);
                std::string error;
                if (!s.listen(&error)) {
                    printf("service: %s\n", error.c_str());
                    _exit(1);
                }
                server = &s;
                signal(SIGTERM, [](int) { server->stop(); });
                s.run();
            }
            _exit(0);
        }
        for (int i = 0; i < 300 && !audio::status().service; i++) usleep(10000);
    }
    ~Service() { stop(); }
    int stop(int sig = SIGTERM)
    {
        if (pid < 0) return 0;
        kill(pid, sig);
        int status = -1;
        waitpid(pid, &status, 0);
        pid = -1;
        return status;
    }
    // What was heard, as 16-bit samples per channel from the first sound on.
    std::vector<int16_t> heard(int channel)
    {
        CHECK(!stop(), "the service did not end cleanly");
        auto d = audio::Decoder::open(wav);
        std::vector<int16_t> all, one;
        if (!d) return one;
        all.resize(size_t(d->info().frames) * 2);
        d->read(all.data(), size_t(d->info().frames));
        for (size_t i = size_t(channel); i < all.size(); i += 2)
            if (!one.empty() || all[i]) one.push_back(all[i]);
        return one;
    }
};

static std::vector<int16_t> melody(size_t frames, int left = 9000, int right = 9000)
{
    std::vector<int16_t> v;
    for (size_t i = 0; i < frames; i++) {
        // Never zero, so that the start is found, and every place is different.
        double t = double(i) / 48000;
        v.push_back(int16_t(left ? left * sin(2 * M_PI * (200 + 300 * t) * t) + 9500 : 0));
        v.push_back(int16_t(right ? right * sin(2 * M_PI * (150 + 200 * t) * t) + 9500 : 0));
    }
    return v;
}
static bool sameChannel(const std::vector<int16_t>& got, const std::vector<int16_t>& want, int channel)
{
    if (got.size() < want.size() / 2) return false;
    for (size_t i = 0; i < want.size() / 2; i++)
        if (got[i] != want[2 * i + size_t(channel)]) return false;
    return true;
}
static double seconds() { return double(audio::monotonicNs()) / 1e9; }
template <class F> static bool eventually(F condition, int ms = 3000)
{
    for (int i = 0; i < ms / 5; i++) {
        if (condition()) return true;
        usleep(5000);
    }
    return condition();
}
static Output::Options plain(int bufferMs = 500)
{
    Output::Options o;
    o.int16 = true;
    o.bufferMs = bufferMs;
    return o;
}

TEST(service_plays_exact_samples)
{
    Service service("wav");
    std::string error;
    Output out;
    CHECK(out.open(plain(), &error), "%s", error.c_str());
    auto in = melody(48000);
    double began = seconds();
    CHECK(out.write(in.data(), 48000) == 48000);
    CHECK(out.drain());
    double took = seconds() - began;
    CHECK(took > 0.95 && took < 1.6, "one second took %.3f s", took);
    CHECK(out.finished() && out.position() == 48000, "%lld", (long long)out.position());
    CHECK(out.underruns() == 0 || took > 1.1, "%u underruns", out.underruns());
    auto status = audio::status();
    CHECK(status.device && status.active && status.volume == 100);
    printf("     1 s played in %.0f ms, device delay %d ms\n", took * 1000, status.latencyMs);
    CHECK(status.latencyMs >= 20 && status.latencyMs <= 60, "%d", status.latencyMs);
    out.close();
    CHECK(sameChannel(service.heard(0), in, 0) && sameChannel(service.heard(1), in, 1));
}

// Left: one good program.  Right: programs that die, stall, or write nonsense.
TEST(service_bad_neighbours)
{
    Service service("wav");
    auto in = melody(96000, 9000, 0);
    std::vector<pid_t> children;
    auto child = [&](void (*what)(Output&, std::vector<int16_t>&)) {
        pid_t pid = fork();
        if (!pid) {
            auto mine = melody(48000, 0, 9000);
            Output out;
            if (out.open(plain())) what(out, mine);
            _exit(0);
        }
        children.push_back(pid);
    };
    for (int i = 0; i < 3; i++) child([](Output& out, std::vector<int16_t>& v) {     // killed
        out.write(v.data(), 48000);
        pause();
    });
    child([](Output& out, std::vector<int16_t>& v) {        // stalls
        out.write(v.data(), 12000);
        out.play();
        sleep(30);
    });
    child([](Output&, std::vector<int16_t>&) {              // broken counters
        audio::Connection c;
        c.open(nullptr);
        luma_audio_request r = {};
        r.op = LUMA_AUDIO_OPEN;
        r.value[0] = 48000, r.value[1] = 2, r.value[2] = 1, r.value[3] = 4096, r.value[4] = 100;
        luma_audio_reply reply;
        int fd = -1;
        c.send(r);
        c.answer(LUMA_AUDIO_OPEN, &reply, sizeof(reply), &fd);
        auto ring = static_cast<luma_audio_ring*>(mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
        c.send(LUMA_AUDIO_START);
        ring->write = 0x7fffffff;
        // The service ends the connection.
        long n = c.answer(12345, &reply, sizeof(reply));
        _exit(n == -EPROTO ? 7 : 8);
    });
    child([](Output&, std::vector<int16_t>&) {              // shrinks the memory
        audio::Connection c;
        c.open(nullptr);
        luma_audio_request r = {};
        r.op = LUMA_AUDIO_OPEN;
        r.value[0] = 48000, r.value[1] = 2, r.value[2] = 2, r.value[3] = 48000, r.value[4] = 100;
        luma_audio_reply reply;
        int fd = -1;
        c.send(r);
        c.answer(LUMA_AUDIO_OPEN, &reply, sizeof(reply), &fd);
        if (ftruncate(fd, 0)) _exit(1);
        c.send(LUMA_AUDIO_START);
        long n = c.answer(12345, &reply, sizeof(reply));
        _exit(n == -EPROTO ? 7 : 8);
    });
    usleep(100000);
    Output out;
    CHECK(out.open(plain(1000)));
    size_t done = 0;
    while (done < 96000) {
        size_t n = out.write(&in[done * 2], std::min<size_t>(9600, 96000 - done), 5000);
        if (!n) break;
        done += n;
        if (done == 48000) for (int i = 0; i < 3; i++) kill(children[size_t(i)], SIGKILL);
    }
    CHECK(done == 96000 && out.drain());
    unsigned underruns = out.underruns();
    kill(children[3], SIGKILL);
    for (size_t i = 0; i < children.size(); i++) {
        int status;
        waitpid(children[i], &status, 0);
        if (i >= 4) CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 7, "child %zu: %x", i, status);
    }
    CHECK(eventually([] { return audio::status().apps.size() == 1; }), "%zu", audio::status().apps.size());
    out.close();
    CHECK(eventually([] { return audio::status().apps.empty(); }));
    auto left = service.heard(0);
    CHECK(underruns || sameChannel(left, in, 0), "disturbed; %u underruns", underruns);
    if (underruns) printf("     the build machine was too busy: %u underruns\n", underruns);
}

TEST(service_hostile_packets)
{
    Service service("null");
    srand(3);
    for (int round = 0; round < 60; round++) {
        audio::Connection c;
        if (!c.open(nullptr)) {
            CHECK(false, "round %d", round);
            break;
        }
        for (int i = 0; i < 30; i++) {
            char junk[400];
            for (char& b : junk) b = char(rand());
            auto r = reinterpret_cast<luma_audio_request*>(junk);
            size_t n = sizeof(*r);
            if (rand() % 20 == 0) n = 1 + size_t(rand()) % sizeof(junk);
            r->version = rand() % 30 ? 1 : uint32_t(rand());
            r->op = uint32_t(rand() % 10 ? 1 + rand() % 7 : rand() % 70);
            if (r->op == LUMA_AUDIO_OPEN && rand() % 3)
                r->value[0] = uint32_t(rand() % 400000), r->value[1] = uint32_t(rand() % 4), r->value[2] = uint32_t(rand() % 4),
                r->value[3] = uint32_t(rand() % 300000), r->value[4] = uint32_t(rand() % 110);
            if (send(c.fd(), junk, n, MSG_NOSIGNAL) < 0) break;
        }
    }
    CHECK(audio::status().service);
    // Ordinary refusals keep the connection.
    audio::Connection c;
    CHECK(c.open(nullptr));
    luma_audio_request r = {};
    r.op = LUMA_AUDIO_OPEN;
    r.value[0] = 48000, r.value[1] = 3, r.value[2] = 1, r.value[3] = 1000;
    luma_audio_reply reply;
    CHECK(c.send(r) && c.answer(LUMA_AUDIO_OPEN, &reply, sizeof(reply)) > 0 && reply.status == -EINVAL);
    r.value[1] = 2;
    CHECK(c.send(r) && c.answer(LUMA_AUDIO_OPEN, &reply, sizeof(reply)) > 0 && !reply.status);
    CHECK(c.send(r) && c.answer(LUMA_AUDIO_OPEN, &reply, sizeof(reply)) > 0 && reply.status == -EBUSY);
    // A program that never reads its events cannot stop the service.
    audio::Connection deaf;
    CHECK(deaf.open(nullptr));
    for (int i = 0; i < 3000; i++) deaf.send(LUMA_AUDIO_WATCH, 1);
    CHECK(audio::status().service);
    c.close();
    CHECK(eventually([] { return audio::status().apps.empty(); }));
    CHECK(!service.stop());
}

TEST(service_without_device)
{
    Service service("none");
    auto s = audio::status();
    CHECK(s.service && !s.device && !s.busy && s.deviceName.empty());
    Output out;
    CHECK(out.open(plain(200)));
    auto in = melody(24000);
    double began = seconds();
    CHECK(out.write(in.data(), 24000) == 24000 && out.drain());
    double took = seconds() - began;
    CHECK(took > 0.48 && took < 1.0, "half a second took %.3f s", took);
    s = audio::status();
    CHECK(!s.device && s.active);
}

TEST(service_device)
{
    std::string path = root + "/dev-audio0";
    CHECK(!mkfifo(path.c_str(), 0600));
    int hardware = open(path.c_str(), O_RDONLY | O_NONBLOCK);
    fcntl(hardware, F_SETPIPE_SZ, 65536);
    struct Reader {
        int fd;
        bool stop = false;
        std::vector<int16_t> all;
        int gaps = 0;
    } reader{hardware, false, {}, 0};
    Service service("device", 300);
    auto s = audio::status();
    CHECK(s.device && s.deviceName == "testpipe" && !s.active, "'%s'", s.deviceName.c_str());
    pthread_t thread;
    pthread_create(&thread, nullptr, [](void* p) -> void* {
        Reader& r = *static_cast<Reader*>(p);
        double next = seconds();
        bool playing = false;
        while (!__atomic_load_n(&r.stop, __ATOMIC_ACQUIRE)) {
            int16_t period[882];
            ssize_t n = read(r.fd, period, sizeof(period));
            if (n > 0) r.all.insert(r.all.end(), period, period + n / 2);
            if (playing && n < ssize_t(sizeof(period))) r.gaps++;
            playing = n == ssize_t(sizeof(period));
            next = std::max(next + 0.01, seconds() - 0.05);
            usleep(useconds_t(std::max(0.0, next - seconds()) * 1e6));
        }
        return nullptr;
    }, &reader);
    Output out;
    CHECK(out.open(plain(300)));
    std::vector<int16_t> in;
    for (int i = 0; i < 48000; i++)
        for (int c = 0; c < 2; c++) in.push_back(int16_t(20000 * sin(2 * M_PI * 1000 * i / 48000)));
    CHECK(out.write(in.data(), 48000) == 48000 && out.drain());
    s = audio::status();
    CHECK(s.rate == 44100 && s.latencyMs > 15 && s.latencyMs <= 60, "%d Hz, %d ms", s.rate, s.latencyMs);
    printf("     device delay %d ms, %d gaps\n", s.latencyMs, reader.gaps);
    out.close();
    CHECK(eventually([] { return !audio::status().active; }), "the device stays on");
    // The hardware hangs while playing: after a moment the service goes on
    // without it, and the program only loses the sound.
    CHECK(out.open(plain(300)));
    CHECK(out.write(in.data(), 24000) == 24000);
    __atomic_store_n(&reader.stop, true, __ATOMIC_RELEASE);
    pthread_join(thread, nullptr);
    close(hardware);
    CHECK(!unlink(path.c_str()));
    CHECK(out.write(in.data(), 24000, 5000) == 24000 && out.drain(5000));
    CHECK(!audio::status().device);
    // Heard: the tone at 44100 Hz (the first second).
    size_t start = 0;
    while (start < reader.all.size() && abs(reader.all[start]) < 100) start++;
    start = start / 2 * 2;
    double best = 0;
    std::vector<float> got(2 * 40000), want(2 * 40000);
    if (start + got.size() < reader.all.size()) {
        audio::toFloat(&reader.all[start], got.data(), got.size());
        for (int shift = 0; shift < 4; shift++) {
            for (int i = 0; i < 40000; i++) want[size_t(2 * i)] = want[size_t(2 * i + 1)] =
                float(20000 / 32768.0 * sin(2 * M_PI * 1000 * (i + shift) / 44100));
            best = std::max(best, snr(got.data() + 200, want.data() + 200, got.size() - 400));
        }
    }
    CHECK(best > 75 || reader.gaps > 1, "%.1f dB", best);
}

TEST(service_callback_and_pause)
{
    Service service("wav");
    struct State { size_t at = 0; std::vector<int16_t> in = melody(36000); } state;
    Output::Options o = plain(120);
    o.title = "Callback";
    o.callback = [&](float* out, size_t frames) {
        size_t n = std::min(frames, 36000 - state.at);
        audio::toFloat(&state.in[state.at * 2], out, n * 2);
        state.at += n;
        return n;
    };
    Output out;
    CHECK(out.open(o));
    CHECK(eventually([&] { return out.position() > 10000; }));
    out.pause();
    usleep(150000);
    int64_t held = out.position();
    usleep(200000);
    CHECK(out.position() == held && !out.finished(), "%lld %lld", (long long)held, (long long)out.position());
    out.play();
    CHECK(eventually([&] { return out.finished(); }));
    CHECK(out.position() == 36000, "%lld", (long long)out.position());
    out.close();
    auto left = service.heard(0);
    // The beginning is exact; after the pause (fades) the end is, too.
    std::vector<int16_t> head(state.in.begin(), state.in.begin() + 2 * 9000);
    CHECK(sameChannel(left, head, 0));
    std::vector<int16_t> tail;
    for (size_t i = 32000; i < 36000; i++) tail.push_back(state.in[2 * i]);
    CHECK(std::search(left.begin(), left.end(), tail.begin(), tail.end()) != left.end());
}

TEST(service_position_and_flush)
{
    Service service("null");
    Output out;
    CHECK(out.open(plain(400)));
    auto in = melody(96000);
    CHECK(out.write(in.data(), 19200) == 19200);
    CHECK(eventually([&] { return out.position() > 0; }));
    // Steadily forward, at the speed of time.
    double t0 = seconds();
    int64_t p0 = out.position(), last = p0;
    bool steady = true;
    int values = 0;
    while (seconds() - t0 < 0.2) {
        int64_t p = out.position();
        steady &= p >= last;
        values += p != last;
        last = p;
        usleep(1000);
    }
    double speed = double(last - p0) / (seconds() - t0) / 48000;
    CHECK(steady && values > 60, "%d values", values);
    CHECK(speed > 0.8 && speed < 1.2, "speed %.2f", speed);
    out.flush();
    CHECK(out.position() == 0);
    usleep(100000);
    CHECK(out.position() == 0 && out.room() == out.capacity(), "%lld", (long long)out.position());
    CHECK(out.write(in.data(), 9600) == 9600 && out.drain());
    CHECK(out.position() == 9600, "%lld", (long long)out.position());
    // Time limits, and interrupt() from another thread.
    out.pause();
    double began = seconds();
    size_t n = out.write(in.data(), 48000, 100);
    CHECK(n == out.capacity() && seconds() - began > 0.09, "%zu", n);
    pthread_t thread;
    pthread_create(&thread, nullptr, [](void* o) -> void* {
        usleep(100000);
        static_cast<Output*>(o)->interrupt();
        return nullptr;
    }, &out);
    began = seconds();
    CHECK(out.write(in.data(), 48000) == 0 && seconds() - began < 2);
    pthread_join(thread, nullptr);
}

TEST(service_volumes)
{
    Service service("null");
    audio::Control control;
    int watch = control.watchFd();
    CHECK(watch >= 0);
    CHECK(audio::masterVolume() == 100 && audio::setMasterVolume(40));
    double began = seconds();
    CHECK(eventually([&] { return control.status().volume == 40; }));
    printf("     a stored volume takes effect after %.0f ms\n", (seconds() - began) * 1000);
    struct pollfd p = {watch, POLLIN, 0};
    CHECK(poll(&p, 1, 1000) == 1 && control.acknowledge() && !control.acknowledge());
    CHECK(audio::setMasterVolume(55, false) && control.status().volume == 55 && audio::masterVolume() == 40);
    CHECK(audio::setMasterMuted(true));
    CHECK(eventually([&] { return control.status().muted; }));
    audio::setMasterMuted(false);
    audio::setMasterVolume(100);
    CHECK(eventually([&] { return control.status().volume == 100 && !control.status().muted; }));

    audio::setApplication("test-player");
    Output out;
    Output::Options o = plain(300);
    o.title = "Мелодія";
    CHECK(out.open(o));
    std::vector<int16_t> loud(2 * 48000);
    for (size_t i = 0; i < 48000; i++) loud[2 * i] = 16384, loud[2 * i + 1] = i & 1 ? 8192 : -8192;
    CHECK(out.write(loud.data(), 14000) == 14000);
    auto peakOf = [&] {
        auto s = control.status();
        return s.apps.size() == 1 ? s.apps[0].peak[0] : -1.0f;
    };
    CHECK(eventually([&] { return peakOf() > 0; }));
    auto s = control.status();
    CHECK(s.apps.size() == 1 && s.apps[0].app == "test-player" && s.apps[0].title == "Мелодія" &&
          s.apps[0].playing && s.apps[0].uid == int(getuid()) && s.apps[0].pid == getpid());
    CHECK(fabsf(s.apps[0].peak[0] - 0.5f) < 0.01f && fabsf(s.apps[0].peak[1] - 0.25f) < 0.01f,
          "%f %f", double(s.apps[0].peak[0]), double(s.apps[0].peak[1]));
    CHECK(fabsf(s.peak[0] - 0.5f) < 0.02f, "%f", double(s.peak[0]));
    CHECK(control.setAppVolume("test-player", 50, false) && control.status().apps[0].volume == 50);
    if (getuid() == 0) {
        pid_t pid = fork();
        if (!pid) {
            // The other user cannot walk to the test directory, only start there.
            if (chdir(root.c_str()) || setenv("MINIOS_ROOT", ".", 1)) _exit(8);
            if (setgid(12345) || setuid(12345)) _exit(9);
            audio::Control other;
            auto view = other.status();
            bool good = view.service && view.apps.empty() && !other.setAppVolume("test-player", 5, true, 0);
            _exit(good ? 0 : 1);
        }
        int status = -1;
        waitpid(pid, &status, 0);
        CHECK(status == 0, "another user can see or control the stream (%x)", status);
    } else {
        printf("     not root: control by another user was not tested\n");
    }
    CHECK(control.status().apps[0].volume == 50 && !control.status().apps[0].muted);
    out.close();
    // Remembered for the next stream of the application.
    CHECK(out.open(o));
    CHECK(control.status().apps.back().volume == 50);
    audio::setApplication("");
}

static void installSounds()
{
    std::string directory = base::rootPath("/System/Library/Sounds");
    base::makeDirs(directory);
    auto in = melody(12000);
    std::string wav("RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0\x80\xbb\0\0\0\xee\x02\0\x04\0\x10\0data", 40);
    uint32_t bytes = 48000;
    wav.append(reinterpret_cast<char*>(&bytes), 4);
    wav.append(reinterpret_cast<char*>(in.data()), bytes);
    CHECK(base::writeFile(directory + "/notification.wav", wav));
}

TEST(service_interface_sounds)
{
    Service service("wav");
    installSounds();
    CHECK(!audio::playSound("missing") && !audio::playSound("../notification") && !audio::playSound(""));
    base::Prefs("sound").set("effects", false);
    CHECK(!audio::playSound("notification"));
    base::Prefs("sound").set("effects", true);
    // The program ends at once, the sound does not.
    pid_t pid = fork();
    if (!pid) _exit(audio::playSound("notification", true) ? 0 : 1);
    int status = -1;
    waitpid(pid, &status, 0);
    CHECK(status == 0);
    CHECK(eventually([] { return audio::status().apps.empty(); }));
    usleep(50000);
    CHECK(audio::playSound("notification"));
    CHECK(eventually([] { return !audio::status().apps.empty(); }));
    CHECK(eventually([] { return audio::status().apps.empty(); }));
    auto left = service.heard(0);
    CHECK(sameChannel(left, melody(12000), 0) && left.size() > 24000, "%zu frames", left.size());
}

TEST(service_restart)
{
    auto service = std::make_unique<Service>("null");
    Output out;
    CHECK(out.open(plain(200)));
    auto in = melody(24000);
    CHECK(out.write(in.data(), 24000) == 24000);
    int64_t before = out.position();
    service->stop(SIGKILL);
    CHECK(!audio::status().service);
    CHECK(out.write(in.data(), 24000, 200) < 24000);
    service = std::make_unique<Service>("null");        // over the old socket file
    CHECK(audio::status().service);
    CHECK(out.write(in.data(), 24000, 5000) == 24000 && out.drain(3000));
    CHECK(out.position() >= before + 24000, "%lld after %lld", (long long)out.position(), (long long)before);
    // A second service does not push the first one away.
    audiod::ServerOptions o;
    o.socket = base::rootPath(LUMA_AUDIO_SOCKET);
    std::string error;
    CHECK(!audiod::Server(o).listen(&error) && error.find("in use") != std::string::npos, "%s", error.c_str());
    CHECK(audio::status().service);
    service.reset();
    CHECK(!out.open(plain(200), &error) && error == "The sound service is not running", "%s", error.c_str());
}

TEST(player_files)
{
    Service service("null");
    // An event loop like that of an application.
    struct Queue {
        pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
        std::vector<std::function<void()>> jobs;
        void run()
        {
            std::vector<std::function<void()>> now;
            pthread_mutex_lock(&mutex);
            now.swap(jobs);
            pthread_mutex_unlock(&mutex);
            for (auto& j : now) j();
        }
    } queue;
    auto post = [&](std::function<void()> f) {
        pthread_mutex_lock(&queue.mutex);
        queue.jobs.push_back(std::move(f));
        pthread_mutex_unlock(&queue.mutex);
    };
    auto until = [&](auto condition) { return eventually([&] { queue.run(); return condition(); }, 6000); };
    int changes = 0, ends = 0;
    auto player = std::make_unique<Player>(post);
    player->onChange = [&] { changes++; };
    player->onEnd = [&] { ends++; };
    const std::string data = "tests/host/audio/data/";
    for (const char* name : {"stereo.flac", "cbr.mp3", "stereo.ogg"}) {
        ends = 0;
        player->load(data + name);
        CHECK(player->state() == Player::Loading);
        CHECK(until([&] { return player->position() > 0.1; }), "%s", name);
        CHECK(player->state() == Player::Playing && player->tags().title == "Тони");
        CHECK(fabs(player->duration() - 66173 / 44100.0) < 1e-6);
        player->pause();
        double at = player->position();
        usleep(200000);
        CHECK(player->state() == Player::Paused && player->position() - at < 0.08, "%f", player->position() - at);
        player->seek(1.2);
        CHECK(fabs(player->position() - 1.2) < 1e-3);
        usleep(100000);
        CHECK(fabs(player->position() - 1.2) < 1e-3, "%f", player->position());
        double began = seconds();
        player->play();
        CHECK(until([&] { return ends == 1; }), "%s: no end", name);
        double took = seconds() - began;
        CHECK(took > 0.25 && took < 1.2, "%s: the last 0.3 s took %.3f", name, took);
        CHECK(player->state() == Player::Ended && fabs(player->position() - player->duration()) < 1e-3,
              "%f", player->position());
        player->play();                         // again from the start
        CHECK(until([&] { return player->state() == Player::Playing && player->position() > 0.05; }));
        CHECK(player->position() < 0.8, "%f", player->position());
        for (int i = 0; i < 40; i++) {          // a slider being dragged
            player->seek((i * 37 % 100) / 100.0);
            if (i % 5 == 0) player->toggle();
            usleep(3000);
        }
    }
    CHECK(changes > 10);
    player->load(data + "make.py");
    CHECK(until([&] { return player->state() == Player::Failed; }));
    CHECK(player->error() == "The file is not a supported sound file", "%s", player->error().c_str());
    player->load(data + "stereo.flac", false);
    CHECK(until([&] { return player->state() == Player::Paused; }) && player->position() == 0);
    player->stop();
    CHECK(player->state() == Player::Empty);
    // Nothing is called any more after the destructor.
    player->load(data + "stereo.flac");
    player.reset();
    int before = changes;
    queue.run();
    CHECK(changes == before);
    queue.jobs.clear();
}

TEST(service_many_streams)
{
    Service service("null");
    std::vector<std::unique_ptr<Output>> all;
    std::vector<float> buffer(2 * 44100, 0.01f);
    for (int i = 0; i < 40; i++) {
        all.push_back(std::make_unique<Output>());
        Output::Options o;
        o.rate = i % 2 ? 44100 : 22050 + i;
        o.bufferMs = 800;
        if (!all.back()->open(o)) break;
        all.back()->write(buffer.data(), size_t(o.rate / 2), 0);
    }
    CHECK(all.size() == 40);
    double began = seconds();
    int late = 0;
    for (auto& o : all) late += !o->drain(4000);
    CHECK(!late && seconds() - began < 3, "%d late, %.2f s", late, seconds() - began);
    CHECK(audio::status().apps.size() == 1 && audio::status().apps[0].streams == 40);
}

int main(int argc, char** argv)
{
    char name[108];
    const char* base = getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
    snprintf(name, sizeof(name), "%s/audio-XXXXXX", base);
    if (!mkdtemp(name)) return perror(name), 1;
    root = name;
    chmod(name, 0755);
    setenv("MINIOS_ROOT", name, 1);
    setenv("HOME", (root + "/home").c_str(), 1);
    base::makeDirs(root + "/home/Library/Preferences");
    base::makeDirs(root + "/Temporary/run");
    base::Prefs("sound").set("volume", 100);
    int result = runTests(argc, argv);
    if (system(("rm -rf '" + root + "'").c_str())) return 1;
    return result;
}
