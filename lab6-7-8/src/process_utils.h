#ifndef LAB6_8_PROCESS_UTILS_H
#define LAB6_8_PROCESS_UTILS_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

int lab_monotonic_milliseconds(int64_t *value);
int lab_monotonic_nanoseconds(int64_t *value);

int lab_enable_child_subreaper(void);

int lab_resolve_sibling_executable(
    const char *argv0,
    const char *sibling_name,
    char *result,
    size_t result_capacity
);

pid_t lab_spawn_node(
    const char *executable,
    int node_id,
    const char *parent_endpoint,
    int64_t heartbeat_interval_ms,
    uint64_t startup_request_id,
    int *error_number
);

#endif
