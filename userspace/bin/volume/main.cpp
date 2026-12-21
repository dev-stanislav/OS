// volume - shows and changes the master volume.
#include <audio/audio.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

int main(int argc, char** argv)
{
    const char* usage = "usage: volume [0-100 | up | down | mute | unmute]\n";
    if (argc > 2 || (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")))) {
        fputs(usage, argc > 2 ? stderr : stdout);
        return argc > 2 ? 2 : 0;
    }
    if (argc == 2) {
        std::string what = argv[1];
        bool ok;
        if (what == "mute" || what == "unmute") {
            ok = audio::setMasterMuted(what == "mute");
        } else {
            int value = audio::masterVolume();
            char* end = nullptr;
            // To the next multiple of five.
            if (what == "up") value = value / 5 * 5 + 5;
            else if (what == "down") value = (value + 4) / 5 * 5 - 5;
            else if (value = int(strtol(argv[1], &end, 10)); end == argv[1] || strcmp(*end == '%' ? end + 1 : end, "") ||
                     value < 0 || value > 100) {
                fputs(usage, stderr);
                return 2;
            }
            ok = audio::setMasterVolume(value);
            // Turning the volume up is meant to be heard.
            if (ok && what == "up" && audio::masterMuted()) ok = audio::setMasterMuted(false);
        }
        if (!ok) {
            perror("volume: the setting could not be saved");
            return 1;
        }
    }
    printf("%d%%%s\n", audio::masterVolume(), audio::masterMuted() ? " (muted)" : "");
    fflush(stdout);
    audio::Status s = audio::status();
    if (!s.service) fprintf(stderr, "volume: the sound service is not running\n");
    else if (!s.device && !s.busy) fprintf(stderr, "volume: no sound device\n");
    if (s.service && s.settingsUid != int(getuid()))
        fprintf(stderr, "volume: the sound now follows the settings of user %d, not yours\n", s.settingsUid);
    return 0;
}
