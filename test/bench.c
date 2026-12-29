#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>

extern char **environ;

static int compare(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static int count(const char *s)
{
    char *end;
    long n = strtol(s, &end, 10);
    return *s && !*end && n >= 0 && n < INT_MAX ? (int)n : -1;
}

static double milliseconds(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1000000.0;
}

int main(int argc, char **argv)
{
    int runs = argc >= 4 ? count(argv[1]) : 0;
    int warm = argc >= 4 ? count(argv[2]) : -1;
    if (runs < 1 || warm < 0) {
        fputs("usage: bench <runs> <warmup> <command> [args...]\n", stderr);
        return 2;
    }
    double *times = calloc(runs, sizeof *times);
    posix_spawn_file_actions_t actions;
    if (!times || posix_spawn_file_actions_init(&actions) ||
        posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0) ||
        posix_spawn_file_actions_adddup2(&actions, 1, 2))
        return 1;
    for (int i = -warm; i < runs; i++) {
        double start = milliseconds();
        pid_t pid;
        if (posix_spawnp(&pid, argv[3], &actions, NULL, argv + 3, environ)) {
            fprintf(stderr, "bench: cannot run %s\n", argv[3]);
            return 1;
        }
        while (waitpid(pid, NULL, 0) < 0)
            if (errno != EINTR)
                return 1;
        if (i >= 0)
            times[i] = milliseconds() - start;
    }
    posix_spawn_file_actions_destroy(&actions);
    qsort(times, runs, sizeof *times, compare);
    printf("%.1f %.1f %.1f\n", times[0], times[runs / 2], times[runs - 1]);
    free(times);
    return 0;
}
