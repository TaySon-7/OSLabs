#include "process_utils.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef __linux__
#include <sys/prctl.h>
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

int lab_enable_child_subreaper(void)
{
#ifdef __linux__
    return prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0);
#else
    return 0;
#endif
}

static int build_path(
    const char *directory,
    size_t directory_length,
    const char *name,
    char *result,
    size_t result_capacity
)
{
    int written;

    if (directory_length == 0) {
        written = snprintf(result, result_capacity, "./%s", name);
    } else {
        written = snprintf(
            result,
            result_capacity,
            "%.*s/%s",
            (int)directory_length,
            directory,
            name
        );
    }

    if (written < 0 || (size_t)written >= result_capacity) {
        errno = ENAMETOOLONG;
        return -1;
    }

    return 0;
}

static int resolve_from_path(
    const char *name,
    char *result,
    size_t result_capacity
)
{
    const char *path = getenv("PATH");
    const char *part;

    if (path == NULL) {
        errno = ENOENT;
        return -1;
    }

    part = path;
    for (;;) {
        const char *separator = strchr(part, ':');
        size_t length = separator == NULL
            ? strlen(part)
            : (size_t)(separator - part);
        char candidate[PATH_MAX];

        if (build_path(part, length, name, candidate, sizeof(candidate)) == 0 &&
            access(candidate, X_OK) == 0) {
            char resolved[PATH_MAX];

            if (realpath(candidate, resolved) == NULL) {
                return -1;
            }

            int written = snprintf(result, result_capacity, "%s", resolved);
            if (written < 0 || (size_t)written >= result_capacity) {
                errno = ENAMETOOLONG;
                return -1;
            }
            return 0;
        }

        if (separator == NULL) {
            break;
        }
        part = separator + 1;
    }

    errno = ENOENT;
    return -1;
}

int lab_monotonic_nanoseconds(int64_t *value)
{
    struct timespec now;

    if (value == NULL) {
        errno = EINVAL;
        return -1;
    }

    if (clock_gettime(CLOCK_MONOTONIC, &now) == -1) {
        return -1;
    }

    if (now.tv_sec > INT64_MAX / INT64_C(1000000000)) {
        errno = EOVERFLOW;
        return -1;
    }

    *value = (int64_t)now.tv_sec * INT64_C(1000000000) + now.tv_nsec;
    return 0;
}

int lab_monotonic_milliseconds(int64_t *value)
{
    int64_t nanoseconds;

    if (lab_monotonic_nanoseconds(&nanoseconds) == -1) {
        return -1;
    }

    *value = nanoseconds / INT64_C(1000000);
    return 0;
}

int lab_resolve_sibling_executable(
    const char *argv0,
    const char *sibling_name,
    char *result,
    size_t result_capacity
)
{
    char executable[PATH_MAX];
    char candidate[PATH_MAX];
    char resolved[PATH_MAX];
    char *slash;

    if (argv0 == NULL || sibling_name == NULL || result == NULL ||
        result_capacity == 0) {
        errno = EINVAL;
        return -1;
    }

    if (strchr(argv0, '/') != NULL) {
        if (realpath(argv0, executable) == NULL) {
            return -1;
        }
    } else if (resolve_from_path(argv0, executable, sizeof(executable)) == -1) {
        return -1;
    }

    slash = strrchr(executable, '/');
    if (slash == NULL) {
        errno = EINVAL;
        return -1;
    }

    if (build_path(
            executable,
            (size_t)(slash - executable),
            sibling_name,
            candidate,
            sizeof(candidate)
        ) == -1) {
        return -1;
    }

    if (realpath(candidate, resolved) == NULL) {
        return -1;
    }

    if (access(resolved, X_OK) == -1) {
        return -1;
    }

    int written = snprintf(result, result_capacity, "%s", resolved);
    if (written < 0 || (size_t)written >= result_capacity) {
        errno = ENAMETOOLONG;
        return -1;
    }

    return 0;
}

pid_t lab_spawn_node(
    const char *executable,
    int node_id,
    const char *parent_endpoint,
    int64_t heartbeat_interval_ms,
    uint64_t startup_request_id,
    int *error_number
)
{
    char id_text[32];
    char heartbeat_text[32];
    char request_text[32];
    char parent_pid_text[32];
    int id_written;
    int heartbeat_written;
    int request_written;
    int parent_pid_written;
    pid_t pid;

    if (error_number != NULL) {
        *error_number = 0;
    }

    if (executable == NULL || parent_endpoint == NULL) {
        if (error_number != NULL) {
            *error_number = EINVAL;
        }
        errno = EINVAL;
        return -1;
    }

    id_written = snprintf(id_text, sizeof(id_text), "%d", node_id);
    heartbeat_written = snprintf(
        heartbeat_text,
        sizeof(heartbeat_text),
        "%" PRId64,
        heartbeat_interval_ms
    );
    request_written = snprintf(
        request_text,
        sizeof(request_text),
        "%" PRIu64,
        startup_request_id
    );
    parent_pid_written = snprintf(
        parent_pid_text,
        sizeof(parent_pid_text),
        "%ld",
        (long)getpid()
    );

    if (id_written < 0 || (size_t)id_written >= sizeof(id_text) ||
        heartbeat_written < 0 ||
        (size_t)heartbeat_written >= sizeof(heartbeat_text) ||
        request_written < 0 ||
        (size_t)request_written >= sizeof(request_text) ||
        parent_pid_written < 0 ||
        (size_t)parent_pid_written >= sizeof(parent_pid_text)) {
        if (error_number != NULL) {
            *error_number = EOVERFLOW;
        }
        errno = EOVERFLOW;
        return -1;
    }

    pid = fork();
    if (pid == -1) {
        if (error_number != NULL) {
            *error_number = errno;
        }
        return -1;
    }

    if (pid == 0) {
        static const char failure_message[] =
            "exec calculation_node failed\n";

        execl(
            executable,
            executable,
            id_text,
            parent_endpoint,
            heartbeat_text,
            request_text,
            parent_pid_text,
            (char *)NULL
        );

        size_t offset = 0;
        while (offset < sizeof(failure_message) - 1) {
            ssize_t written = write(
                STDERR_FILENO,
                failure_message + offset,
                sizeof(failure_message) - 1 - offset
            );
            if (written > 0) {
                offset += (size_t)written;
            } else if (written == -1 && errno == EINTR) {
                continue;
            } else {
                break;
            }
        }
        _exit(127);
    }

    return pid;
}
