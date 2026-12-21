/* tcc -run: MiniOS never maps memory writable and executable, so the program
 * is linked into a private temporary directory and started from there.
 *
 * Copyright (c) 2026 the MiniOS authors.  This file is part of the MiniOS port
 * of the Tiny C Compiler; you can redistribute it and/or modify it under the
 * terms of the GNU Lesser General Public License as published by the Free
 * Software Foundation, version 2.1 or later, see ../tcc/COPYING. */
#include "tcc.h"

#ifdef TCC_MINIOS_RUN
#include <paths.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>

extern char **environ;

/* Returns the exit status of the program, 128 + n if signal n ended it. */
static int start(const char *program, char **argv)
{
    struct sigaction ignore = { .sa_handler = SIG_IGN }, old_int, old_quit;
    posix_spawnattr_t attr;
    sigset_t defaults;
    pid_t pid;
    int error, status = 0;

    /* Ctrl-C is for the program; tcc stays to remove its file. */
    sigaction(SIGINT, &ignore, &old_int);
    sigaction(SIGQUIT, &ignore, &old_quit);
    sigemptyset(&defaults);
    if (old_int.sa_handler != SIG_IGN) sigaddset(&defaults, SIGINT);
    if (old_quit.sa_handler != SIG_IGN) sigaddset(&defaults, SIGQUIT);
    posix_spawnattr_init(&attr);
    posix_spawnattr_setsigdefault(&attr, &defaults);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF);
    fflush(stdout);
    error = posix_spawn(&pid, program, NULL, &attr, argv, environ);
    posix_spawnattr_destroy(&attr);
    if (error) {
        fprintf(stderr, "tcc: could not start the program: %s\n", strerror(error));
        return 127;
    }
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) return 127;
    if (!WIFSIGNALED(status)) return WEXITSTATUS(status);
    fprintf(stderr, "%s: %s\n", argv[0], strsignal(WTERMSIG(status)));
    return 128 + WTERMSIG(status);
}

ST_FUNC int minios_run(TCCState *s1, int argc, char **argv)
{
    char directory[] = _PATH_TMP "tcc-XXXXXX", program[sizeof(directory) + 8];
    int result = 1;
    if (!mkdtemp(directory)) {
        tcc_error_noabort("could not create '%s': %s", directory, strerror(errno));
        return 1;
    }
    snprintf(program, sizeof(program), "%s/program", directory);
    if (!tcc_output_file(s1, program)) result = start(program, argv);
    unlink(program);
    rmdir(directory);
    return result;
}
#endif
