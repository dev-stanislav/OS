/* tee - copy the input to files and to the output. */
#include <cmd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

static const char help[] =
    "Usage: tee [-ai] [file...]\n"
    "Copy the standard input to the standard output and to files.\n\n"
    "  -a  append to the files   -i  ignore Ctrl-C\n";

int main(int argc, char **argv)
{
    int c, flags = O_TRUNC;
    char buf[8192];
    ssize_t n;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "ai", "append:a ignore-interrupts:i")) != -1) {
        if (c == 'a') flags = O_APPEND;
        if (c == 'i') signal(SIGINT, SIG_IGN);
    }
    int files = argc - cmd_optind, *fd = cmd_alloc((files + 1) * sizeof(*fd));
    for (int i = 0; i < files; i++)
        if ((fd[i] = open(argv[cmd_optind + i], O_WRONLY | O_CREAT | O_CLOEXEC | flags, 0666)) < 0)
            cmd_err("%s", argv[cmd_optind + i]);
    fd[files] = STDOUT_FILENO;
    while ((n = read(STDIN_FILENO, buf, sizeof(buf))) > 0 || (n < 0 && errno == EINTR))
        for (int i = 0; i <= files && n > 0; i++)
            if (fd[i] >= 0 && !cmd_write_all(fd[i], buf, n)) {
                cmd_err("%s", i == files ? "output" : argv[cmd_optind + i]);
                fd[i] = -1;
            }
    if (n < 0) cmd_err("input");
    return cmd_finish();
}
