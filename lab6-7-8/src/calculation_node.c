#include "process_utils.h"
#include "protocol.h"
#include "zmq_utils.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <zmq.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define NODE_ENDPOINT_SIZE 256
#define NODE_MAX_CHILDREN 256
#define NODE_START_TIMEOUT_MS INT64_C(3000)
#define NODE_STOP_TIMEOUT_MS INT64_C(5000)
#define NODE_POLL_LIMIT_MS INT64_C(100)
#define NODE_SHUTDOWN_GRACE_MS INT64_C(2000)

typedef enum {
    CHILD_STARTING = 1,
    CHILD_ACTIVE = 2,
    CHILD_STOPPING_REMOVE = 3,
    CHILD_CLEANUP = 4
} ChildState;

typedef struct {
    bool used;
    int id;
    pid_t pid;
    ChildState state;
    bool has_request;
    LabMessage request;
    int64_t deadline_ms;
} ChildInfo;

typedef struct {
    int id;
    pid_t expected_parent_pid;
    char executable[PATH_MAX];
    char child_endpoint[NODE_ENDPOINT_SIZE];

    void *context;
    void *parent_socket;
    void *child_socket;

    int64_t heartbeat_interval_ms;
    int64_t next_heartbeat_ms;

    bool timer_running;
    int64_t timer_started_ns;
    int64_t timer_accumulated_ns;

    bool stop_requested;
    ChildInfo children[NODE_MAX_CHILDREN];
} NodeState;

static volatile sig_atomic_t g_terminate_requested = 0;

static void handle_signal(int signal_number)
{
    if (signal_number != SIGCHLD) {
        g_terminate_requested = 1;
    }
}

static int install_signal_handlers(void)
{
    struct sigaction action;
    struct sigaction ignore_action;

    memset(&action, 0, sizeof(action));
    action.sa_handler = handle_signal;
    action.sa_flags = SA_RESTART;
    if (sigemptyset(&action.sa_mask) == -1) {
        return -1;
    }

    if (sigaction(SIGINT, &action, NULL) == -1 ||
        sigaction(SIGTERM, &action, NULL) == -1) {
        return -1;
    }

    action.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    if (sigaction(SIGCHLD, &action, NULL) == -1) {
        return -1;
    }

    memset(&ignore_action, 0, sizeof(ignore_action));
    ignore_action.sa_handler = SIG_IGN;
    if (sigemptyset(&ignore_action.sa_mask) == -1 ||
        sigaction(SIGPIPE, &ignore_action, NULL) == -1) {
        return -1;
    }

    return 0;
}

static int parse_nonnegative_int(const char *text, int *value)
{
    char *end = NULL;
    long parsed;

    if (text == NULL || value == NULL || *text == '\0') {
        errno = EINVAL;
        return -1;
    }

    errno = 0;
    parsed = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' ||
        parsed < 0 || parsed > INT_MAX) {
        errno = EINVAL;
        return -1;
    }

    *value = (int)parsed;
    return 0;
}

static int parse_nonnegative_int64(const char *text, int64_t *value)
{
    char *end = NULL;
    intmax_t parsed;

    if (text == NULL || value == NULL || *text == '\0') {
        errno = EINVAL;
        return -1;
    }

    errno = 0;
    parsed = strtoimax(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || parsed < 0) {
        errno = EINVAL;
        return -1;
    }

    *value = (int64_t)parsed;
    return 0;
}

static int parse_uint64_value(const char *text, uint64_t *value)
{
    char *end = NULL;
    uintmax_t parsed;

    if (text == NULL || value == NULL || *text == '\0' || *text == '-') {
        errno = EINVAL;
        return -1;
    }

    errno = 0;
    parsed = strtoumax(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' ||
        parsed > UINT64_MAX) {
        errno = EINVAL;
        return -1;
    }

    *value = (uint64_t)parsed;
    return 0;
}

static ChildInfo *find_child_by_id(NodeState *state, int id)
{
    size_t index;

    for (index = 0; index < NODE_MAX_CHILDREN; ++index) {
        if (state->children[index].used &&
            state->children[index].id == id) {
            return &state->children[index];
        }
    }
    return NULL;
}

static ChildInfo *find_child_by_pid(NodeState *state, pid_t pid)
{
    size_t index;

    for (index = 0; index < NODE_MAX_CHILDREN; ++index) {
        if (state->children[index].used &&
            state->children[index].pid == pid) {
            return &state->children[index];
        }
    }
    return NULL;
}

static ChildInfo *find_free_child(NodeState *state)
{
    size_t index;

    for (index = 0; index < NODE_MAX_CHILDREN; ++index) {
        if (!state->children[index].used) {
            return &state->children[index];
        }
    }
    return NULL;
}

static size_t count_children(const NodeState *state)
{
    size_t index;
    size_t count = 0;

    for (index = 0; index < NODE_MAX_CHILDREN; ++index) {
        if (state->children[index].used) {
            ++count;
        }
    }
    return count;
}

static void clear_child(ChildInfo *child)
{
    if (child != NULL) {
        memset(child, 0, sizeof(*child));
    }
}

static int send_to_parent(
    NodeState *state,
    const LabMessage *message,
    int flags
)
{
    if (lab_zmq_send_message(state->parent_socket, message, flags) == -1) {
        if (zmq_errno() != EAGAIN) {
            fprintf(
                stderr,
                "node %d: send to parent failed: %s\n",
                state->id,
                zmq_strerror(zmq_errno())
            );
        }
        return -1;
    }
    return 0;
}

static int send_response(
    NodeState *state,
    const LabMessage *request,
    LabStatus status,
    int error_number,
    int64_t value,
    const char *text
)
{
    LabMessage response;

    lab_message_make_response(
        &response,
        request,
        state->id,
        status,
        error_number,
        value,
        text
    );
    return send_to_parent(state, &response, 0);
}

static int send_node_down(NodeState *state, int child_id)
{
    LabMessage message;

    lab_message_init(&message, LAB_MSG_NODE_DOWN);
    message.source_id = child_id;
    return send_to_parent(state, &message, 0);
}

static int send_heartbeat(NodeState *state)
{
    LabMessage heartbeat;
    int64_t now;

    if (state->heartbeat_interval_ms <= 0) {
        return 0;
    }

    if (lab_monotonic_milliseconds(&now) == -1) {
        fprintf(
            stderr,
            "node %d: clock_gettime failed: %s\n",
            state->id,
            strerror(errno)
        );
        return -1;
    }

    lab_message_init(&heartbeat, LAB_MSG_HEARTBEAT);
    heartbeat.source_id = state->id;
    heartbeat.value = now;

    if (send_to_parent(state, &heartbeat, ZMQ_DONTWAIT) == -1) {
        return 0;
    }

    return 0;
}

static int timer_elapsed_milliseconds(NodeState *state, int64_t *value)
{
    int64_t total = state->timer_accumulated_ns;

    if (state->timer_running) {
        int64_t now;
        int64_t delta;

        if (lab_monotonic_nanoseconds(&now) == -1) {
            return -1;
        }
        if (now < state->timer_started_ns) {
            errno = EIO;
            return -1;
        }
        delta = now - state->timer_started_ns;
        if (delta > INT64_MAX - total) {
            errno = EOVERFLOW;
            return -1;
        }
        total += delta;
    }

    *value = total / INT64_C(1000000);
    return 0;
}

static int handle_timer_command(NodeState *state, const LabMessage *request)
{
    int64_t now;
    int64_t delta;
    int64_t value = 0;

    switch ((LabTimerAction)request->action) {
        case LAB_TIMER_START:
            if (!state->timer_running) {
                if (lab_monotonic_nanoseconds(&now) == -1) {
                    return send_response(
                        state,
                        request,
                        LAB_STATUS_SYSTEM_ERROR,
                        errno,
                        0,
                        strerror(errno)
                    );
                }
                state->timer_started_ns = now;
                state->timer_running = true;
            }
            break;

        case LAB_TIMER_STOP:
            if (state->timer_running) {
                if (lab_monotonic_nanoseconds(&now) == -1) {
                    return send_response(
                        state,
                        request,
                        LAB_STATUS_SYSTEM_ERROR,
                        errno,
                        0,
                        strerror(errno)
                    );
                }
                if (now < state->timer_started_ns) {
                    errno = EIO;
                    return send_response(
                        state,
                        request,
                        LAB_STATUS_SYSTEM_ERROR,
                        errno,
                        0,
                        strerror(errno)
                    );
                }

                delta = now - state->timer_started_ns;
                if (delta > INT64_MAX - state->timer_accumulated_ns) {
                    errno = EOVERFLOW;
                    return send_response(
                        state,
                        request,
                        LAB_STATUS_SYSTEM_ERROR,
                        errno,
                        0,
                        strerror(errno)
                    );
                }

                state->timer_accumulated_ns += delta;
                state->timer_running = false;
            }
            break;

        case LAB_TIMER_TIME:
            if (timer_elapsed_milliseconds(state, &value) == -1) {
                return send_response(
                    state,
                    request,
                    LAB_STATUS_SYSTEM_ERROR,
                    errno,
                    0,
                    strerror(errno)
                );
            }
            break;

        default:
            return send_response(
                state,
                request,
                LAB_STATUS_INVALID,
                EINVAL,
                0,
                "unknown timer command"
            );
    }

    return send_response(
        state,
        request,
        LAB_STATUS_OK,
        0,
        value,
        NULL
    );
}

static int start_child(NodeState *state, const LabMessage *request)
{
    ChildInfo *child;
    int spawn_error = 0;
    int64_t now;
    pid_t pid;

    if (request->argument_id < 0) {
        return send_response(
            state,
            request,
            LAB_STATUS_INVALID,
            EINVAL,
            0,
            "invalid child id"
        );
    }

    if (find_child_by_id(state, request->argument_id) != NULL) {
        return send_response(
            state,
            request,
            LAB_STATUS_ALREADY_EXISTS,
            EEXIST,
            0,
            "child already exists"
        );
    }

    child = find_free_child(state);
    if (child == NULL) {
        return send_response(
            state,
            request,
            LAB_STATUS_CAPACITY,
            ENOSPC,
            0,
            "too many direct children"
        );
    }

    if (lab_monotonic_milliseconds(&now) == -1) {
        return send_response(
            state,
            request,
            LAB_STATUS_SYSTEM_ERROR,
            errno,
            0,
            strerror(errno)
        );
    }

    pid = lab_spawn_node(
        state->executable,
        request->argument_id,
        state->child_endpoint,
        state->heartbeat_interval_ms,
        request->request_id,
        &spawn_error
    );
    if (pid == -1) {
        return send_response(
            state,
            request,
            LAB_STATUS_SYSTEM_ERROR,
            spawn_error,
            0,
            strerror(spawn_error)
        );
    }

    memset(child, 0, sizeof(*child));
    child->used = true;
    child->id = request->argument_id;
    child->pid = pid;
    child->state = CHILD_STARTING;
    child->has_request = true;
    child->request = *request;
    child->deadline_ms = now + NODE_START_TIMEOUT_MS;
    return 0;
}

static int request_child_removal(NodeState *state, const LabMessage *request)
{
    ChildInfo *child = find_child_by_id(state, request->argument_id);
    LabMessage shutdown_message;
    int64_t now;

    if (child == NULL || child->state != CHILD_ACTIVE) {
        return send_response(
            state,
            request,
            LAB_STATUS_UNAVAILABLE,
            ESRCH,
            0,
            "node is unavailable"
        );
    }

    if (lab_monotonic_milliseconds(&now) == -1) {
        return send_response(
            state,
            request,
            LAB_STATUS_SYSTEM_ERROR,
            errno,
            0,
            strerror(errno)
        );
    }

    lab_message_init(&shutdown_message, LAB_MSG_SHUTDOWN);
    shutdown_message.target_id = child->id;

    if (lab_zmq_send_routed(
            state->child_socket,
            child->id,
            &shutdown_message,
            0
        ) == -1) {
        int send_error = zmq_errno();

        if (kill(child->pid, SIGTERM) == -1 && errno != ESRCH) {
            return send_response(
                state,
                request,
                LAB_STATUS_SYSTEM_ERROR,
                errno,
                0,
                strerror(errno)
            );
        }

        fprintf(
            stderr,
            "node %d: graceful shutdown of child %d failed: %s\n",
            state->id,
            child->id,
            zmq_strerror(send_error)
        );
    }

    child->state = CHILD_STOPPING_REMOVE;
    child->has_request = true;
    child->request = *request;
    child->deadline_ms = now + NODE_STOP_TIMEOUT_MS;
    return 0;
}

static int configure_heartbeat(
    NodeState *state,
    const LabMessage *request
)
{
    int64_t now;

    if (request->value <= 0 || request->value > INT64_MAX / 4) {
        if (request->request_id != 0) {
            return send_response(
                state,
                request,
                LAB_STATUS_INVALID,
                EINVAL,
                0,
                "invalid heartbeat interval"
            );
        }
        return 0;
    }

    if (lab_monotonic_milliseconds(&now) == -1) {
        if (request->request_id != 0) {
            return send_response(
                state,
                request,
                LAB_STATUS_SYSTEM_ERROR,
                errno,
                0,
                strerror(errno)
            );
        }
        return -1;
    }

    state->heartbeat_interval_ms = request->value;
    state->next_heartbeat_ms = now;
    return send_heartbeat(state);
}

static int handle_local_request(
    NodeState *state,
    const LabMessage *request
)
{
    switch ((LabMessageType)request->type) {
        case LAB_MSG_CREATE:
            return start_child(state, request);

        case LAB_MSG_REMOVE:
            return request_child_removal(state, request);

        case LAB_MSG_EXEC:
            return handle_timer_command(state, request);

        case LAB_MSG_HEARTBEAT_CONFIG:
            return configure_heartbeat(state, request);

        default:
            return send_response(
                state,
                request,
                LAB_STATUS_INVALID,
                EINVAL,
                0,
                "unsupported request"
            );
    }
}

static int handle_parent_message(
    NodeState *state,
    LabMessage *message
)
{
    ChildInfo *child;
    int next_id;

    if (message->type == LAB_MSG_SHUTDOWN) {
        state->stop_requested = true;
        return 0;
    }

    if (message->route_position >= message->route_length ||
        message->route[message->route_position] != state->id) {
        return send_response(
            state,
            message,
            LAB_STATUS_INVALID,
            EPROTO,
            0,
            "invalid route"
        );
    }

    ++message->route_position;
    if (message->route_position == message->route_length) {
        if (message->target_id != state->id) {
            return send_response(
                state,
                message,
                LAB_STATUS_INVALID,
                EPROTO,
                0,
                "route target mismatch"
            );
        }
        return handle_local_request(state, message);
    }

    next_id = message->route[message->route_position];
    child = find_child_by_id(state, next_id);
    if (child == NULL || child->state != CHILD_ACTIVE) {
        return send_response(
            state,
            message,
            LAB_STATUS_UNAVAILABLE,
            ESRCH,
            0,
            "node is unavailable"
        );
    }

    if (lab_zmq_send_routed(
            state->child_socket,
            next_id,
            message,
            0
        ) == -1) {
        return send_response(
            state,
            message,
            LAB_STATUS_UNAVAILABLE,
            zmq_errno(),
            0,
            "node is unavailable"
        );
    }

    return 0;
}

static int handle_child_message(
    NodeState *state,
    int routing_id,
    const LabMessage *message
)
{
    ChildInfo *child = find_child_by_id(state, routing_id);

    if (child == NULL) {
        fprintf(
            stderr,
            "node %d: message from unknown child %d\n",
            state->id,
            routing_id
        );
        return 0;
    }

    if (message->type == LAB_MSG_READY) {
        if (child->state != CHILD_STARTING ||
            message->source_id != child->id ||
            !child->has_request ||
            message->request_id != child->request.request_id) {
            fprintf(
                stderr,
                "node %d: invalid READY from child %d\n",
                state->id,
                routing_id
            );
            return 0;
        }

        child->state = CHILD_ACTIVE;
        if (send_response(
                state,
                &child->request,
                LAB_STATUS_OK,
                0,
                (int64_t)child->pid,
                NULL
            ) == -1) {
            return -1;
        }
        child->has_request = false;
        return 0;
    }

    if (message->type == LAB_MSG_RESPONSE ||
        message->type == LAB_MSG_HEARTBEAT ||
        message->type == LAB_MSG_NODE_DOWN) {
        return send_to_parent(
            state,
            message,
            message->type == LAB_MSG_HEARTBEAT ? ZMQ_DONTWAIT : 0
        );
    }

    fprintf(
        stderr,
        "node %d: unsupported message type %u from child %d\n",
        state->id,
        (unsigned int)message->type,
        routing_id
    );
    return 0;
}

static int report_start_failure(NodeState *state, ChildInfo *child, int error)
{
    if (!child->has_request) {
        return 0;
    }

    if (send_response(
            state,
            &child->request,
            LAB_STATUS_SYSTEM_ERROR,
            error,
            0,
            error == ETIMEDOUT
                ? "child did not become ready"
                : "child exited before READY"
        ) == -1) {
        return -1;
    }
    child->has_request = false;
    return 0;
}

static int handle_reaped_child(
    NodeState *state,
    ChildInfo *child,
    int wait_status
)
{
    int result = 0;

    if (child->state == CHILD_STARTING) {
        result = report_start_failure(state, child, ECHILD);
    } else if (child->state == CHILD_STOPPING_REMOVE) {
        if (child->has_request) {
            result = send_response(
                state,
                &child->request,
                LAB_STATUS_OK,
                0,
                0,
                NULL
            );
        }
    } else if (child->state == CHILD_ACTIVE) {
        result = send_node_down(state, child->id);
        if (WIFSIGNALED(wait_status)) {
            fprintf(
                stderr,
                "node %d: child %d terminated by signal %d\n",
                state->id,
                child->id,
                WTERMSIG(wait_status)
            );
        } else if (WIFEXITED(wait_status)) {
            fprintf(
                stderr,
                "node %d: child %d exited with status %d\n",
                state->id,
                child->id,
                WEXITSTATUS(wait_status)
            );
        }
    }

    clear_child(child);
    return result;
}

static int reap_children(NodeState *state)
{
    for (;;) {
        int wait_status = 0;
        pid_t pid = waitpid(-1, &wait_status, WNOHANG);

        if (pid > 0) {
            ChildInfo *child = find_child_by_pid(state, pid);
            if (child == NULL) {
                fprintf(
                    stderr,
                    "node %d: reaped unknown child process %ld\n",
                    state->id,
                    (long)pid
                );
                continue;
            }
            if (handle_reaped_child(state, child, wait_status) == -1) {
                return -1;
            }
            continue;
        }

        if (pid == 0) {
            break;
        }

        if (errno == EINTR) {
            continue;
        }
        if (errno == ECHILD) {
            break;
        }

        fprintf(
            stderr,
            "node %d: waitpid failed: %s\n",
            state->id,
            strerror(errno)
        );
        return -1;
    }

    return 0;
}

static int handle_child_timeouts(NodeState *state, int64_t now)
{
    size_t index;

    for (index = 0; index < NODE_MAX_CHILDREN; ++index) {
        ChildInfo *child = &state->children[index];

        if (!child->used || now < child->deadline_ms) {
            continue;
        }

        if (child->state == CHILD_STARTING) {
            if (kill(child->pid, SIGKILL) == -1 && errno != ESRCH) {
                fprintf(
                    stderr,
                    "node %d: kill child %d failed: %s\n",
                    state->id,
                    child->id,
                    strerror(errno)
                );
                return -1;
            }
            if (report_start_failure(state, child, ETIMEDOUT) == -1) {
                return -1;
            }
            child->state = CHILD_CLEANUP;
            child->deadline_ms = now + NODE_STOP_TIMEOUT_MS;
        } else if (child->state == CHILD_STOPPING_REMOVE) {
            if (kill(child->pid, SIGKILL) == -1 && errno != ESRCH) {
                if (child->has_request) {
                    if (send_response(
                            state,
                            &child->request,
                            LAB_STATUS_SYSTEM_ERROR,
                            errno,
                            0,
                            strerror(errno)
                        ) == -1) {
                        return -1;
                    }
                    child->has_request = false;
                }
                child->state = CHILD_CLEANUP;
            }
            child->deadline_ms = now + NODE_STOP_TIMEOUT_MS;
        } else if (child->state == CHILD_CLEANUP) {
            if (kill(child->pid, SIGKILL) == -1 && errno != ESRCH) {
                fprintf(
                    stderr,
                    "node %d: repeated kill of child %d failed: %s\n",
                    state->id,
                    child->id,
                    strerror(errno)
                );
                return -1;
            }
            child->deadline_ms = now + NODE_STOP_TIMEOUT_MS;
        }
    }

    return 0;
}

static int drain_parent_messages(NodeState *state)
{
    for (;;) {
        LabMessage message;
        LabReceiveResult result = lab_zmq_receive_message(
            state->parent_socket,
            &message,
            ZMQ_DONTWAIT
        );

        if (result == LAB_RECEIVE_AGAIN) {
            return 0;
        }
        if (result == LAB_RECEIVE_INVALID) {
            fprintf(stderr, "node %d: invalid parent message\n", state->id);
            continue;
        }
        if (result == LAB_RECEIVE_ERROR) {
            fprintf(
                stderr,
                "node %d: receive from parent failed: %s\n",
                state->id,
                zmq_strerror(zmq_errno())
            );
            return -1;
        }

        if (handle_parent_message(state, &message) == -1) {
            return -1;
        }
        if (state->stop_requested) {
            return 0;
        }
    }
}

static int drain_child_messages(NodeState *state)
{
    for (;;) {
        int routing_id = -1;
        LabMessage message;
        LabReceiveResult result = lab_zmq_receive_routed(
            state->child_socket,
            &routing_id,
            &message,
            ZMQ_DONTWAIT
        );

        if (result == LAB_RECEIVE_AGAIN) {
            return 0;
        }
        if (result == LAB_RECEIVE_INVALID) {
            fprintf(stderr, "node %d: invalid child message\n", state->id);
            continue;
        }
        if (result == LAB_RECEIVE_ERROR) {
            fprintf(
                stderr,
                "node %d: receive from child failed: %s\n",
                state->id,
                zmq_strerror(zmq_errno())
            );
            return -1;
        }

        if (handle_child_message(state, routing_id, &message) == -1) {
            return -1;
        }
    }
}

static long compute_poll_timeout(const NodeState *state, int64_t now)
{
    int64_t deadline = now + NODE_POLL_LIMIT_MS;
    size_t index;

    if (state->heartbeat_interval_ms > 0 &&
        state->next_heartbeat_ms < deadline) {
        deadline = state->next_heartbeat_ms;
    }

    for (index = 0; index < NODE_MAX_CHILDREN; ++index) {
        const ChildInfo *child = &state->children[index];
        if (child->used && child->state != CHILD_ACTIVE &&
            child->deadline_ms < deadline) {
            deadline = child->deadline_ms;
        }
    }

    if (deadline <= now) {
        return 0;
    }
    if (deadline - now > LONG_MAX) {
        return LONG_MAX;
    }
    return (long)(deadline - now);
}

static int run_event_loop(NodeState *state)
{
    while (!state->stop_requested && !g_terminate_requested) {
        zmq_pollitem_t items[2];
        int64_t now;
        long timeout;
        int poll_result;

        if (getppid() != state->expected_parent_pid) {
            state->stop_requested = true;
            break;
        }

        if (lab_monotonic_milliseconds(&now) == -1) {
            fprintf(
                stderr,
                "node %d: clock_gettime failed: %s\n",
                state->id,
                strerror(errno)
            );
            return -1;
        }

        if (reap_children(state) == -1) {
            return -1;
        }
        if (handle_child_timeouts(state, now) == -1) {
            return -1;
        }

        if (state->heartbeat_interval_ms > 0 &&
            now >= state->next_heartbeat_ms) {
            if (send_heartbeat(state) == -1) {
                return -1;
            }
            state->next_heartbeat_ms = now + state->heartbeat_interval_ms;
        }

        memset(items, 0, sizeof(items));
        items[0].socket = state->parent_socket;
        items[0].events = ZMQ_POLLIN;
        items[1].socket = state->child_socket;
        items[1].events = ZMQ_POLLIN;

        timeout = compute_poll_timeout(state, now);
        poll_result = zmq_poll(items, 2, timeout);
        if (poll_result == -1) {
            if (zmq_errno() == EINTR) {
                continue;
            }
            fprintf(
                stderr,
                "node %d: zmq_poll failed: %s\n",
                state->id,
                zmq_strerror(zmq_errno())
            );
            return -1;
        }

        if ((items[0].revents & ZMQ_POLLIN) != 0 &&
            drain_parent_messages(state) == -1) {
            return -1;
        }
        if ((items[1].revents & ZMQ_POLLIN) != 0 &&
            drain_child_messages(state) == -1) {
            return -1;
        }
    }

    state->stop_requested = true;
    return 0;
}

static int shutdown_children(NodeState *state)
{
    size_t index;
    int64_t deadline = 0;
    bool have_deadline =
        lab_monotonic_milliseconds(&deadline) == 0;
    int result = 0;

    if (have_deadline) {
        deadline += NODE_SHUTDOWN_GRACE_MS;
    } else {
        fprintf(
            stderr,
            "node %d: clock_gettime during shutdown failed: %s\n",
            state->id,
            strerror(errno)
        );
        result = -1;
    }

    for (index = 0; index < NODE_MAX_CHILDREN; ++index) {
        ChildInfo *child = &state->children[index];
        LabMessage shutdown_message;

        if (!child->used) {
            continue;
        }

        lab_message_init(&shutdown_message, LAB_MSG_SHUTDOWN);
        shutdown_message.target_id = child->id;
        if (lab_zmq_send_routed(
                state->child_socket,
                child->id,
                &shutdown_message,
                0
            ) == -1) {
            fprintf(
                stderr,
                "node %d: shutdown message to child %d failed: %s\n",
                state->id,
                child->id,
                zmq_strerror(zmq_errno())
            );
        }
    }

    while (count_children(state) > 0 && have_deadline) {
        int64_t now;
        bool reaped_any = false;

        for (;;) {
            int wait_status = 0;
            pid_t pid = waitpid(-1, &wait_status, WNOHANG);
            if (pid > 0) {
                ChildInfo *child = find_child_by_pid(state, pid);
                if (child != NULL) {
                    clear_child(child);
                }
                reaped_any = true;
                continue;
            }
            if (pid == -1 && errno == EINTR) {
                continue;
            }
            if (pid == -1 && errno != ECHILD) {
                fprintf(
                    stderr,
                    "node %d: waitpid during shutdown failed: %s\n",
                    state->id,
                    strerror(errno)
                );
                result = -1;
            }
            break;
        }

        if (count_children(state) == 0) {
            break;
        }
        if (lab_monotonic_milliseconds(&now) == -1 || now >= deadline) {
            break;
        }

        if (!reaped_any) {
            struct timespec pause = {0, 10000000};
            while (nanosleep(&pause, &pause) == -1) {
                if (errno != EINTR) {
                    fprintf(
                        stderr,
                        "node %d: nanosleep failed: %s\n",
                        state->id,
                        strerror(errno)
                    );
                    result = -1;
                    have_deadline = false;
                    break;
                }
            }
        }
    }

    for (index = 0; index < NODE_MAX_CHILDREN; ++index) {
        ChildInfo *child = &state->children[index];
        int wait_status = 0;
        pid_t waited;

        if (!child->used) {
            continue;
        }

        if (kill(child->pid, SIGKILL) == -1 && errno != ESRCH) {
            fprintf(
                stderr,
                "node %d: SIGKILL child %d failed: %s\n",
                state->id,
                child->id,
                strerror(errno)
            );
            result = -1;
        }

        do {
            waited = waitpid(child->pid, &wait_status, 0);
        } while (waited == -1 && errno == EINTR);

        if (waited == -1 && errno != ECHILD) {
            fprintf(
                stderr,
                "node %d: final waitpid child %d failed: %s\n",
                state->id,
                child->id,
                strerror(errno)
            );
            result = -1;
        }
        clear_child(child);
    }

    return result;
}

int main(int argc, char *argv[])
{
    NodeState *state = NULL;
    uint64_t startup_request_id;
    int exit_code = EXIT_FAILURE;
    int loop_result = -1;
    int close_failed = 0;
    int expected_parent_pid_value;
    LabMessage ready;
    int64_t now;

    if (argc != 6) {
        fprintf(
            stderr,
            "Usage: %s <node_id> <parent_endpoint> "
            "<heartbeat_ms> <request_id> <parent_pid>\n",
            argv[0]
        );
        return EXIT_FAILURE;
    }

    state = calloc(1, sizeof(*state));
    if (state == NULL) {
        fprintf(stderr, "calloc NodeState failed: %s\n", strerror(errno));
        return EXIT_FAILURE;
    }

    if (parse_nonnegative_int(argv[1], &state->id) == -1 ||
        parse_nonnegative_int64(
            argv[3],
            &state->heartbeat_interval_ms
        ) == -1 ||
        parse_uint64_value(argv[4], &startup_request_id) == -1 ||
        parse_nonnegative_int(
            argv[5],
            &expected_parent_pid_value
        ) == -1 ||
        argv[2][0] == '\0') {
        fprintf(stderr, "Invalid calculation_node arguments\n");
        goto cleanup;
    }

    if (state->heartbeat_interval_ms > INT64_MAX / 4) {
        fprintf(stderr, "Heartbeat interval is too large\n");
        goto cleanup;
    }

    state->expected_parent_pid = (pid_t)expected_parent_pid_value;
    if (state->expected_parent_pid <= 0 ||
        getppid() != state->expected_parent_pid) {
        fprintf(stderr, "Parent process is no longer available\n");
        goto cleanup;
    }

    if (lab_resolve_sibling_executable(
            argv[0],
            "calculation_node",
            state->executable,
            sizeof(state->executable)
        ) == -1) {
        fprintf(
            stderr,
            "Cannot resolve calculation_node executable: %s\n",
            strerror(errno)
        );
        goto cleanup;
    }

    if (install_signal_handlers() == -1) {
        fprintf(stderr, "sigaction failed: %s\n", strerror(errno));
        goto cleanup;
    }

    state->context = zmq_ctx_new();
    if (state->context == NULL) {
        fprintf(
            stderr,
            "node %d: zmq_ctx_new failed: %s\n",
            state->id,
            zmq_strerror(zmq_errno())
        );
        goto cleanup;
    }

    state->parent_socket = zmq_socket(state->context, ZMQ_DEALER);
    if (state->parent_socket == NULL) {
        fprintf(
            stderr,
            "node %d: create DEALER failed: %s\n",
            state->id,
            zmq_strerror(zmq_errno())
        );
        goto cleanup;
    }

    if (lab_zmq_configure_socket(state->parent_socket) == -1 ||
        lab_zmq_set_routing_id(state->parent_socket, state->id) == -1) {
        fprintf(
            stderr,
            "node %d: configure DEALER failed: %s\n",
            state->id,
            zmq_strerror(zmq_errno())
        );
        goto cleanup;
    }

    if (zmq_connect(state->parent_socket, argv[2]) == -1) {
        fprintf(
            stderr,
            "node %d: connect to parent failed: %s\n",
            state->id,
            zmq_strerror(zmq_errno())
        );
        goto cleanup;
    }

    state->child_socket = zmq_socket(state->context, ZMQ_ROUTER);
    if (state->child_socket == NULL) {
        fprintf(
            stderr,
            "node %d: create ROUTER failed: %s\n",
            state->id,
            zmq_strerror(zmq_errno())
        );
        goto cleanup;
    }

    if (lab_zmq_configure_router(state->child_socket) == -1 ||
        lab_zmq_bind_loopback(
            state->child_socket,
            state->child_endpoint,
            sizeof(state->child_endpoint)
        ) == -1) {
        fprintf(
            stderr,
            "node %d: configure child ROUTER failed: %s\n",
            state->id,
            zmq_strerror(zmq_errno())
        );
        goto cleanup;
    }

    lab_message_init(&ready, LAB_MSG_READY);
    ready.request_id = startup_request_id;
    ready.source_id = state->id;
    if (send_to_parent(state, &ready, 0) == -1) {
        goto cleanup;
    }

    if (lab_monotonic_milliseconds(&now) == -1) {
        fprintf(
            stderr,
            "node %d: clock_gettime failed: %s\n",
            state->id,
            strerror(errno)
        );
        goto cleanup;
    }
    state->next_heartbeat_ms = now;

    loop_result = run_event_loop(state);
    if (shutdown_children(state) == -1) {
        loop_result = -1;
    }
    exit_code = loop_result == 0 ? EXIT_SUCCESS : EXIT_FAILURE;

cleanup:
    if (state != NULL) {
        if (state->child_socket != NULL &&
            zmq_close(state->child_socket) == -1) {
            fprintf(
                stderr,
                "node %d: close ROUTER failed: %s\n",
                state->id,
                zmq_strerror(zmq_errno())
            );
            close_failed = 1;
        }
        if (state->parent_socket != NULL &&
            zmq_close(state->parent_socket) == -1) {
            fprintf(
                stderr,
                "node %d: close DEALER failed: %s\n",
                state->id,
                zmq_strerror(zmq_errno())
            );
            close_failed = 1;
        }
        if (state->context != NULL &&
            zmq_ctx_term(state->context) == -1) {
            fprintf(
                stderr,
                "node %d: terminate ZeroMQ context failed: %s\n",
                state->id,
                zmq_strerror(zmq_errno())
            );
            close_failed = 1;
        }
        free(state);
    }

    return close_failed ? EXIT_FAILURE : exit_code;
}
