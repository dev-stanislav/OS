/* sleep - wait. */
#include <cmd.h>
#include <errno.h>
#include <time.h>

static const char help[] =
    "Usage: sleep TIME...\n"
    "Wait: TIME is a number of seconds, or has a unit: 0.5, 10s, 2m, 1h, 1d.\n"
    "Several times are added.\n";

int main(int argc, char **argv)
{
    double total = 0, seconds;
    cmd_init(argc, argv, help);
    if (argc < 2) cmd_usage("missing time");
    for (int i = 1; i < argc; i++) {
        if (!cmd_duration(argv[i], &seconds)) cmd_usage("'%s' is not a time", argv[i]);
        total += seconds;
    }
    if (total > 1e9) total = 1e9;
    struct timespec t = {(time_t)total, (long)((total - (time_t)total) * 1e9)};
    while (nanosleep(&t, &t) && errno == EINTR) {}
    return 0;
}
