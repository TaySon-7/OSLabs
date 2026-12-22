#include "process_utils.h"
#include "protocol.h"
#include "zmq_utils.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdarg.h>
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

#define CONTROLLER_ENDPOINT_SIZE 256
#define CONTROLLER_MAX_NODES 1024
#define CONTROLLER_MAX_PENDING 1024
#define CONTROLLER_MAX_DIRECT_CHILDREN 256
#define CONTROLLER_INPUT_SIZE 4096
#define CONTROLLER_READ_SIZE 512

#define CONTROLLER_START_TIMEOUT_MS INT64_C(3000)
#define CONTROLLER_STOP_TIMEOUT_MS INT64_C(5000)
#define CONTROLLER_REQUEST_TIMEOUT_MS INT64_C(8000)
#define CONTROLLER_POLL_LIMIT_MS INT64_C(100)
#define CONTROLLER_SHUTDOWN_GRACE_MS INT64_C(2500)

typedef enum {
    NODE_CREATING = 1,
    NODE_ACTIVE = 2
} NodeLifecycle;

typedef struct {
    bool used;
    int id;
    int parent_id;
    pid_t pid;
    NodeLifecycle lifecycle;
    bool available;
    bool unavailable_reported;
    int64_t last_heartbeat_ms;
} NodeInfo;

typedef enum {
    DIRECT_CHILD_STARTING = 1,
    DIRECT_CHILD_ACTIVE = 2,
    DIRECT_CHILD_STOPPING_REMOVE = 3,
    DIRECT_CHILD_CLEANUP = 4
} DirectChildState;

typedef struct {
    bool used;
    int id;
    pid_t pid;
    DirectChildState state;
    uint64_t request_id;
    int64_t deadline_ms;
} DirectChild;

typedef enum {
    PENDING_CREATE = 1,
    PENDING_REMOVE = 2,
    PENDING_EXEC = 3
} PendingKind;

typedef struct {
    bool used;
    uint64_t request_id;
    PendingKind kind;
    int node_id;
    int action;
    int64_t deadline_ms;
} PendingRequest;

typedef struct {
    char data[CONTROLLER_INPUT_SIZE];
    size_t length;
    bool discarding;
    bool closed;
} InputBuffer;

typedef struct {
    void *context;
    void *router;
    char endpoint[CONTROLLER_ENDPOINT_SIZE];
    char node_executable[PATH_MAX];

    NodeInfo nodes[CONTROLLER_MAX_NODES];
    DirectChild direct_children[CONTROLLER_MAX_DIRECT_CHILDREN];
    PendingRequest pending[CONTROLLER_MAX_PENDING];

    uint64_t next_request_id;
    int64_t heartbeat_interval_ms;
    bool stop_requested;
    int original_stdin_flags;
    bool stdin_flags_changed;
    InputBuffer input;
} ControllerState;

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

static int controller_output(const char *format, ...)
{
    va_list arguments;
    int written;

    va_start(arguments, format);
    written = vprintf(format, arguments);
    va_end(arguments);

    if (written < 0 || fflush(stdout) == EOF) {
        fprintf(stderr, "controller: stdout write failed\n");
        return -1;
    }
    return 0;
}

static int parse_node_id(const char *text, int *value)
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

static int parse_parent_id(const char *text, int *value)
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
        parsed < -1 || parsed > INT_MAX) {
        errno = EINVAL;
        return -1;
    }

    *value = (int)parsed;
    return 0;
}

static int parse_positive_int64(const char *text, int64_t *value)
{
    char *end = NULL;
    intmax_t parsed;

    if (text == NULL || value == NULL || *text == '\0') {
        errno = EINVAL;
        return -1;
    }

    errno = 0;
    parsed = strtoimax(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' ||
        parsed <= 0 || parsed > INT64_MAX / 4) {
        errno = EINVAL;
        return -1;
    }

    *value = (int64_t)parsed;
    return 0;
}

static NodeInfo *find_node(ControllerState *state, int id)
{
    size_t index;

    for (index = 0; index < CONTROLLER_MAX_NODES; ++index) {
        if (state->nodes[index].used && state->nodes[index].id == id) {
            return &state->nodes[index];
        }
    }
    return NULL;
}

static NodeInfo *find_free_node(ControllerState *state)
{
    size_t index;

    for (index = 0; index < CONTROLLER_MAX_NODES; ++index) {
        if (!state->nodes[index].used) {
            return &state->nodes[index];
        }
    }
    return NULL;
}

static DirectChild *find_direct_child_by_id(
    ControllerState *state,
    int id
)
{
    size_t index;

    for (index = 0; index < CONTROLLER_MAX_DIRECT_CHILDREN; ++index) {
        if (state->direct_children[index].used &&
            state->direct_children[index].id == id) {
            return &state->direct_children[index];
        }
    }
    return NULL;
}

static DirectChild *find_direct_child_by_pid(
    ControllerState *state,
    pid_t pid
)
{
    size_t index;

    for (index = 0; index < CONTROLLER_MAX_DIRECT_CHILDREN; ++index) {
        if (state->direct_children[index].used &&
            state->direct_children[index].pid == pid) {
            return &state->direct_children[index];
        }
    }
    return NULL;
}

static DirectChild *find_free_direct_child(ControllerState *state)
{
    size_t index;

    for (index = 0; index < CONTROLLER_MAX_DIRECT_CHILDREN; ++index) {
        if (!state->direct_children[index].used) {
            return &state->direct_children[index];
        }
    }
    return NULL;
}

static size_t count_direct_children(const ControllerState *state)
{
    size_t index;
    size_t count = 0;

    for (index = 0; index < CONTROLLER_MAX_DIRECT_CHILDREN; ++index) {
        if (state->direct_children[index].used) {
            ++count;
        }
    }
    return count;
}

static PendingRequest *find_pending(
    ControllerState *state,
    uint64_t request_id
)
{
    size_t index;

    for (index = 0; index < CONTROLLER_MAX_PENDING; ++index) {
        if (state->pending[index].used &&
            state->pending[index].request_id == request_id) {
            return &state->pending[index];
        }
    }
    return NULL;
}

static PendingRequest *add_pending(
    ControllerState *state,
    uint64_t request_id,
    PendingKind kind,
    int node_id,
    int action,
    int64_t deadline
)
{
    size_t index;

    for (index = 0; index < CONTROLLER_MAX_PENDING; ++index) {
        PendingRequest *pending = &state->pending[index];
        if (!pending->used) {
            memset(pending, 0, sizeof(*pending));
            pending->used = true;
            pending->request_id = request_id;
            pending->kind = kind;
            pending->node_id = node_id;
            pending->action = action;
            pending->deadline_ms = deadline;
            return pending;
        }
    }
    return NULL;
}

static uint64_t next_request_id(ControllerState *state)
{
    ++state->next_request_id;
    if (state->next_request_id == 0) {
        ++state->next_request_id;
    }
    return state->next_request_id;
}

static bool is_same_or_descendant(
    ControllerState *state,
    int candidate_id,
    int ancestor_id
)
{
    int current = candidate_id;
    size_t depth;

    for (depth = 0; depth < CONTROLLER_MAX_NODES; ++depth) {
        NodeInfo *node;

        if (current == ancestor_id) {
            return true;
        }

        node = find_node(state, current);
        if (node == NULL || node->parent_id == -1) {
            return false;
        }
        current = node->parent_id;
    }

    return false;
}

static void mark_subtree_unavailable(
    ControllerState *state,
    int root_id
)
{
    size_t index;

    for (index = 0; index < CONTROLLER_MAX_NODES; ++index) {
        NodeInfo *node = &state->nodes[index];
        if (node->used && node->lifecycle == NODE_ACTIVE &&
            is_same_or_descendant(state, node->id, root_id)) {
            node->available = false;
        }
    }
}

static void remove_subtree(ControllerState *state, int root_id)
{
    bool remove_mask[CONTROLLER_MAX_NODES];
    size_t index;

    memset(remove_mask, 0, sizeof(remove_mask));
    for (index = 0; index < CONTROLLER_MAX_NODES; ++index) {
        NodeInfo *node = &state->nodes[index];
        if (node->used &&
            is_same_or_descendant(state, node->id, root_id)) {
            remove_mask[index] = true;
        }
    }

    for (index = 0; index < CONTROLLER_MAX_NODES; ++index) {
        if (remove_mask[index]) {
            memset(&state->nodes[index], 0, sizeof(state->nodes[index]));
        }
    }
}

static int build_route(
    ControllerState *state,
    int target_id,
    LabMessage *message
)
{
    int reverse_route[LAB_MAX_ROUTE];
    size_t length = 0;
    int current = target_id;
    size_t index;

    while (current != -1) {
        NodeInfo *node;

        if (length >= LAB_MAX_ROUTE) {
            errno = EOVERFLOW;
            return -1;
        }

        node = find_node(state, current);
        if (node == NULL) {
            errno = ENOENT;
            return -1;
        }

        reverse_route[length++] = current;
        current = node->parent_id;
    }

    if (length == 0) {
        errno = EINVAL;
        return -1;
    }

    message->route_length = (uint32_t)length;
    message->route_position = 0;
    for (index = 0; index < length; ++index) {
        message->route[index] = reverse_route[length - index - 1];
    }
    return 0;
}

static int send_routed_command(
    ControllerState *state,
    const LabMessage *message
)
{
    int first_id;
    DirectChild *child;

    if (message->route_length == 0) {
        errno = EINVAL;
        return -1;
    }

    first_id = message->route[0];
    child = find_direct_child_by_id(state, first_id);
    if (child == NULL || child->state != DIRECT_CHILD_ACTIVE) {
        errno = EHOSTUNREACH;
        return -1;
    }

    return lab_zmq_send_routed(
        state->router,
        first_id,
        message,
        0
    );
}

static int print_create_error(const LabMessage *response)
{
    switch ((LabStatus)response->status) {
        case LAB_STATUS_ALREADY_EXISTS:
            return controller_output("Error: Already exists\n");
        case LAB_STATUS_NOT_FOUND:
            return controller_output("Error: Parent not found\n");
        case LAB_STATUS_UNAVAILABLE:
            return controller_output("Error: Parent is unavailable\n");
        default:
            return controller_output(
                "Error: %s\n",
                response->text[0] != '\0'
                    ? response->text
                    : "cannot create node"
            );
    }
}

static int print_remove_error(const LabMessage *response)
{
    if (response->status == LAB_STATUS_NOT_FOUND) {
        return controller_output("Error: Not found\n");
    }
    if (response->status == LAB_STATUS_UNAVAILABLE) {
        return controller_output("Error: Node is unavailable\n");
    }
    return controller_output(
        "Error: %s\n",
        response->text[0] != '\0'
            ? response->text
            : "cannot remove node"
    );
}

static int print_exec_error(int node_id, const LabMessage *response)
{
    if (response->status == LAB_STATUS_NOT_FOUND) {
        return controller_output("Error:%d: Not found\n", node_id);
    }
    if (response->status == LAB_STATUS_UNAVAILABLE) {
        return controller_output(
            "Error:%d: Node is unavailable\n",
            node_id
        );
    }
    return controller_output(
        "Error:%d: %s\n",
        node_id,
        response->text[0] != '\0'
            ? response->text
            : "command failed"
    );
}

static int complete_successful_response(
    ControllerState *state,
    PendingRequest *pending,
    const LabMessage *response,
    int64_t now
)
{
    if (pending->kind == PENDING_CREATE) {
        NodeInfo *node = find_node(state, pending->node_id);
        if (node == NULL) {
            return 0;
        }
        node->lifecycle = NODE_ACTIVE;
        node->available = true;
        node->unavailable_reported = false;
        node->last_heartbeat_ms = now;
        if (response->value > 0) {
            node->pid = (pid_t)response->value;
        }
        return controller_output("Ok: %" PRId64 "\n", response->value);
    }

    if (pending->kind == PENDING_REMOVE) {
        int removed_id = pending->node_id;
        pending->used = false;
        remove_subtree(state, removed_id);
        return controller_output("Ok\n");
    }

    if (pending->action == LAB_TIMER_TIME) {
        return controller_output(
            "Ok:%d: %" PRId64 "\n",
            pending->node_id,
            response->value
        );
    }

    return controller_output("Ok:%d\n", pending->node_id);
}

static int handle_response(
    ControllerState *state,
    const LabMessage *response
)
{
    PendingRequest *pending = find_pending(state, response->request_id);
    int64_t now;
    int result;

    if (pending == NULL) {
        return 0;
    }

    if (lab_monotonic_milliseconds(&now) == -1) {
        fprintf(stderr, "controller: clock_gettime failed: %s\n", strerror(errno));
        return -1;
    }

    if (response->status == LAB_STATUS_OK) {
        result = complete_successful_response(state, pending, response, now);
        if (pending->kind != PENDING_REMOVE) {
            pending->used = false;
        }
        return result;
    }

    if (pending->kind == PENDING_CREATE) {
        NodeInfo *node = find_node(state, pending->node_id);
        if (node != NULL && node->lifecycle == NODE_CREATING) {
            memset(node, 0, sizeof(*node));
        }
        result = print_create_error(response);
    } else if (pending->kind == PENDING_REMOVE) {
        result = print_remove_error(response);
    } else {
        result = print_exec_error(pending->node_id, response);
    }

    pending->used = false;
    return result;
}

static int handle_ready(
    ControllerState *state,
    int routing_id,
    const LabMessage *message
)
{
    DirectChild *child = find_direct_child_by_id(state, routing_id);
    PendingRequest *pending;
    NodeInfo *node;
    int64_t now;

    if (child == NULL || child->state != DIRECT_CHILD_STARTING ||
        message->source_id != routing_id ||
        child->request_id != message->request_id) {
        fprintf(stderr, "controller: invalid READY from node %d\n", routing_id);
        return 0;
    }

    pending = find_pending(state, message->request_id);
    node = find_node(state, routing_id);
    if (pending == NULL || pending->kind != PENDING_CREATE || node == NULL) {
        LabMessage shutdown_message;

        lab_message_init(&shutdown_message, LAB_MSG_SHUTDOWN);
        shutdown_message.target_id = routing_id;
        if (lab_zmq_send_routed(
                state->router,
                routing_id,
                &shutdown_message,
                0
            ) == -1) {
            fprintf(
                stderr,
                "controller: reject late READY from %d failed: %s\n",
                routing_id,
                zmq_strerror(zmq_errno())
            );
        }
        child->state = DIRECT_CHILD_CLEANUP;
        return 0;
    }

    if (lab_monotonic_milliseconds(&now) == -1) {
        fprintf(stderr, "controller: clock_gettime failed: %s\n", strerror(errno));
        return -1;
    }

    child->state = DIRECT_CHILD_ACTIVE;
    node->lifecycle = NODE_ACTIVE;
    node->available = true;
    node->unavailable_reported = false;
    node->last_heartbeat_ms = now;
    node->pid = child->pid;
    pending->used = false;
    return controller_output("Ok: %ld\n", (long)child->pid);
}

static int handle_router_message(
    ControllerState *state,
    int routing_id,
    const LabMessage *message
)
{
    DirectChild *direct_child = find_direct_child_by_id(state, routing_id);

    if (direct_child == NULL) {
        fprintf(
            stderr,
            "controller: message from unknown direct child %d\n",
            routing_id
        );
        return 0;
    }

    switch ((LabMessageType)message->type) {
        case LAB_MSG_READY:
            return handle_ready(state, routing_id, message);

        case LAB_MSG_RESPONSE:
            return handle_response(state, message);

        case LAB_MSG_HEARTBEAT: {
            NodeInfo *node = find_node(state, message->source_id);
            int64_t now;

            if (node == NULL || node->lifecycle != NODE_ACTIVE) {
                return 0;
            }
            if (lab_monotonic_milliseconds(&now) == -1) {
                fprintf(
                    stderr,
                    "controller: clock_gettime failed: %s\n",
                    strerror(errno)
                );
                return -1;
            }
            node->last_heartbeat_ms = now;
            node->available = true;
            node->unavailable_reported = false;
            return 0;
        }

        case LAB_MSG_NODE_DOWN:
            mark_subtree_unavailable(state, message->source_id);
            return 0;

        default:
            fprintf(
                stderr,
                "controller: unsupported message type %u from node %d\n",
                (unsigned int)message->type,
                routing_id
            );
            return 0;
    }
}

static int drain_router_messages(ControllerState *state)
{
    for (;;) {
        int routing_id = -1;
        LabMessage message;
        LabReceiveResult result = lab_zmq_receive_routed(
            state->router,
            &routing_id,
            &message,
            ZMQ_DONTWAIT
        );

        if (result == LAB_RECEIVE_AGAIN) {
            return 0;
        }
        if (result == LAB_RECEIVE_INVALID) {
            fprintf(stderr, "controller: invalid ZeroMQ message\n");
            continue;
        }
        if (result == LAB_RECEIVE_ERROR) {
            fprintf(
                stderr,
                "controller: receive failed: %s\n",
                zmq_strerror(zmq_errno())
            );
            return -1;
        }

        if (handle_router_message(state, routing_id, &message) == -1) {
            return -1;
        }
    }
}

static int create_direct_child(
    ControllerState *state,
    int node_id,
    uint64_t request_id,
    int64_t now,
    int *spawn_error
)
{
    DirectChild *child = find_free_direct_child(state);
    pid_t pid;

    if (child == NULL) {
        *spawn_error = ENOSPC;
        errno = ENOSPC;
        return -1;
    }

    pid = lab_spawn_node(
        state->node_executable,
        node_id,
        state->endpoint,
        state->heartbeat_interval_ms,
        request_id,
        spawn_error
    );
    if (pid == -1) {
        return -1;
    }

    memset(child, 0, sizeof(*child));
    child->used = true;
    child->id = node_id;
    child->pid = pid;
    child->state = DIRECT_CHILD_STARTING;
    child->request_id = request_id;
    child->deadline_ms = now + CONTROLLER_START_TIMEOUT_MS;
    return 0;
}

static int command_create(
    ControllerState *state,
    char **tokens,
    size_t token_count
)
{
    int node_id;
    int parent_id = -1;
    NodeInfo *parent = NULL;
    NodeInfo *node;
    PendingRequest *pending;
    uint64_t request_id;
    int64_t now;

    if ((token_count != 2 && token_count != 3) ||
        parse_node_id(tokens[1], &node_id) == -1 ||
        (token_count == 3 &&
         parse_parent_id(tokens[2], &parent_id) == -1)) {
        return controller_output("Error: Invalid command\n");
    }

    if (find_node(state, node_id) != NULL) {
        return controller_output("Error: Already exists\n");
    }

    if (parent_id != -1) {
        parent = find_node(state, parent_id);
        if (parent == NULL) {
            return controller_output("Error: Parent not found\n");
        }
        if (parent->lifecycle != NODE_ACTIVE || !parent->available) {
            return controller_output("Error: Parent is unavailable\n");
        }
    }

    node = find_free_node(state);
    if (node == NULL) {
        return controller_output("Error: Too many nodes\n");
    }

    if (lab_monotonic_milliseconds(&now) == -1) {
        fprintf(stderr, "controller: clock_gettime failed: %s\n", strerror(errno));
        return -1;
    }

    request_id = next_request_id(state);
    pending = add_pending(
        state,
        request_id,
        PENDING_CREATE,
        node_id,
        0,
        now + CONTROLLER_REQUEST_TIMEOUT_MS
    );
    if (pending == NULL) {
        return controller_output("Error: Too many pending requests\n");
    }

    memset(node, 0, sizeof(*node));
    node->used = true;
    node->id = node_id;
    node->parent_id = parent_id;
    node->lifecycle = NODE_CREATING;
    node->available = false;
    node->last_heartbeat_ms = now;

    if (parent_id == -1) {
        int spawn_error = 0;

        if (create_direct_child(
                state,
                node_id,
                request_id,
                now,
                &spawn_error
            ) == -1) {
            pending->used = false;
            memset(node, 0, sizeof(*node));
            return controller_output(
                "Error: %s\n",
                strerror(spawn_error)
            );
        }

        DirectChild *child = find_direct_child_by_id(state, node_id);
        if (child != NULL) {
            node->pid = child->pid;
        }
        return 0;
    }

    LabMessage message;
    lab_message_init(&message, LAB_MSG_CREATE);
    message.request_id = request_id;
    message.target_id = parent_id;
    message.argument_id = node_id;
    message.value = state->heartbeat_interval_ms;

    if (build_route(state, parent_id, &message) == -1 ||
        send_routed_command(state, &message) == -1) {
        pending->used = false;
        memset(node, 0, sizeof(*node));
        mark_subtree_unavailable(state, parent_id);
        return controller_output("Error: Parent is unavailable\n");
    }

    return 0;
}

static int command_remove(
    ControllerState *state,
    char **tokens,
    size_t token_count
)
{
    int node_id;
    NodeInfo *node;
    NodeInfo *parent = NULL;
    PendingRequest *pending;
    uint64_t request_id;
    int64_t now;
    LabMessage message;

    if (token_count != 2 ||
        parse_node_id(tokens[1], &node_id) == -1) {
        return controller_output("Error: Invalid command\n");
    }

    node = find_node(state, node_id);
    if (node == NULL) {
        return controller_output("Error: Not found\n");
    }
    if (node->lifecycle != NODE_ACTIVE) {
        return controller_output("Error: Node is unavailable\n");
    }

    if (node->parent_id != -1) {
        parent = find_node(state, node->parent_id);
        if (parent == NULL || parent->lifecycle != NODE_ACTIVE ||
            !parent->available) {
            return controller_output("Error: Node is unavailable\n");
        }
    }

    if (lab_monotonic_milliseconds(&now) == -1) {
        fprintf(stderr, "controller: clock_gettime failed: %s\n", strerror(errno));
        return -1;
    }

    request_id = next_request_id(state);
    pending = add_pending(
        state,
        request_id,
        PENDING_REMOVE,
        node_id,
        0,
        now + CONTROLLER_REQUEST_TIMEOUT_MS
    );
    if (pending == NULL) {
        return controller_output("Error: Too many pending requests\n");
    }

    if (node->parent_id == -1) {
        DirectChild *child = find_direct_child_by_id(state, node_id);

        if (child == NULL || child->state != DIRECT_CHILD_ACTIVE) {
            pending->used = false;
            return controller_output("Error: Node is unavailable\n");
        }

        lab_message_init(&message, LAB_MSG_SHUTDOWN);
        message.target_id = node_id;
        if (lab_zmq_send_routed(
                state->router,
                node_id,
                &message,
                0
            ) == -1) {
            int send_error = zmq_errno();
            if (kill(child->pid, SIGTERM) == -1 && errno != ESRCH) {
                pending->used = false;
                return controller_output(
                    "Error: %s\n",
                    strerror(errno)
                );
            }
            fprintf(
                stderr,
                "controller: graceful shutdown of node %d failed: %s\n",
                node_id,
                zmq_strerror(send_error)
            );
        }

        child->state = DIRECT_CHILD_STOPPING_REMOVE;
        child->request_id = request_id;
        child->deadline_ms = now + CONTROLLER_STOP_TIMEOUT_MS;
        return 0;
    }

    lab_message_init(&message, LAB_MSG_REMOVE);
    message.request_id = request_id;
    message.target_id = node->parent_id;
    message.argument_id = node_id;

    if (build_route(state, node->parent_id, &message) == -1 ||
        send_routed_command(state, &message) == -1) {
        pending->used = false;
        mark_subtree_unavailable(state, node_id);
        return controller_output("Error: Node is unavailable\n");
    }

    return 0;
}

static int parse_timer_action(const char *text, int *action)
{
    if (strcmp(text, "start") == 0) {
        *action = LAB_TIMER_START;
    } else if (strcmp(text, "stop") == 0) {
        *action = LAB_TIMER_STOP;
    } else if (strcmp(text, "time") == 0) {
        *action = LAB_TIMER_TIME;
    } else {
        return -1;
    }
    return 0;
}

static int command_exec(
    ControllerState *state,
    char **tokens,
    size_t token_count
)
{
    int node_id;
    int action;
    NodeInfo *node;
    uint64_t request_id;
    int64_t now;
    PendingRequest *pending;
    LabMessage message;

    if (token_count != 3 ||
        parse_node_id(tokens[1], &node_id) == -1 ||
        parse_timer_action(tokens[2], &action) == -1) {
        return controller_output("Error: Invalid command\n");
    }

    node = find_node(state, node_id);
    if (node == NULL) {
        return controller_output("Error:%d: Not found\n", node_id);
    }
    if (node->lifecycle != NODE_ACTIVE || !node->available) {
        return controller_output(
            "Error:%d: Node is unavailable\n",
            node_id
        );
    }

    if (lab_monotonic_milliseconds(&now) == -1) {
        fprintf(stderr, "controller: clock_gettime failed: %s\n", strerror(errno));
        return -1;
    }

    request_id = next_request_id(state);
    pending = add_pending(
        state,
        request_id,
        PENDING_EXEC,
        node_id,
        action,
        now + CONTROLLER_REQUEST_TIMEOUT_MS
    );
    if (pending == NULL) {
        return controller_output(
            "Error:%d: Too many pending requests\n",
            node_id
        );
    }

    lab_message_init(&message, LAB_MSG_EXEC);
    message.request_id = request_id;
    message.target_id = node_id;
    message.action = action;

    if (build_route(state, node_id, &message) == -1 ||
        send_routed_command(state, &message) == -1) {
        pending->used = false;
        mark_subtree_unavailable(state, node_id);
        return controller_output(
            "Error:%d: Node is unavailable\n",
            node_id
        );
    }

    return 0;
}

static int command_heartbeat(
    ControllerState *state,
    char **tokens,
    size_t token_count
)
{
    int64_t interval;
    int64_t now;
    size_t index;

    if (token_count != 2 ||
        parse_positive_int64(tokens[1], &interval) == -1) {
        return controller_output("Error: Invalid command\n");
    }

    if (lab_monotonic_milliseconds(&now) == -1) {
        fprintf(stderr, "controller: clock_gettime failed: %s\n", strerror(errno));
        return -1;
    }

    state->heartbeat_interval_ms = interval;

    for (index = 0; index < CONTROLLER_MAX_NODES; ++index) {
        NodeInfo *node = &state->nodes[index];
        LabMessage message;

        if (!node->used || node->lifecycle != NODE_ACTIVE) {
            continue;
        }

        node->available = true;
        node->unavailable_reported = false;
        node->last_heartbeat_ms = now;

        lab_message_init(&message, LAB_MSG_HEARTBEAT_CONFIG);
        message.target_id = node->id;
        message.value = interval;

        if (build_route(state, node->id, &message) == -1 ||
            send_routed_command(state, &message) == -1) {
            mark_subtree_unavailable(state, node->id);
        }
    }

    return controller_output("Ok\n");
}

static size_t split_tokens(
    char *line,
    char **tokens,
    size_t capacity,
    bool *too_many
)
{
    char *save = NULL;
    char *token;
    size_t count = 0;

    *too_many = false;
    token = strtok_r(line, " \t\r", &save);
    while (token != NULL) {
        if (count == capacity) {
            *too_many = true;
            break;
        }
        tokens[count++] = token;
        token = strtok_r(NULL, " \t\r", &save);
    }
    return count;
}

static int process_command_line(ControllerState *state, char *line)
{
    char *tokens[6];
    bool too_many;
    size_t token_count = split_tokens(
        line,
        tokens,
        sizeof(tokens) / sizeof(tokens[0]),
        &too_many
    );

    if (token_count == 0) {
        return 0;
    }
    if (too_many) {
        return controller_output("Error: Invalid command\n");
    }

    if (strcmp(tokens[0], "create") == 0) {
        return command_create(state, tokens, token_count);
    }
    if (strcmp(tokens[0], "remove") == 0) {
        return command_remove(state, tokens, token_count);
    }
    if (strcmp(tokens[0], "exec") == 0) {
        return command_exec(state, tokens, token_count);
    }
    if (strcmp(tokens[0], "heartbit") == 0 ||
        strcmp(tokens[0], "heartbeat") == 0) {
        return command_heartbeat(state, tokens, token_count);
    }
    if ((strcmp(tokens[0], "quit") == 0 ||
         strcmp(tokens[0], "exit") == 0) &&
        token_count == 1) {
        state->stop_requested = true;
        return 0;
    }

    return controller_output("Error: Unknown command\n");
}

static int finish_input_line(ControllerState *state)
{
    InputBuffer *input = &state->input;
    int result;

    if (input->discarding) {
        input->discarding = false;
        input->length = 0;
        return controller_output("Error: Command is too long\n");
    }

    input->data[input->length] = '\0';
    result = process_command_line(state, input->data);
    input->length = 0;
    return result;
}

static int read_standard_input(ControllerState *state)
{
    char buffer[CONTROLLER_READ_SIZE];
    ssize_t received;
    size_t index;

    do {
        received = read(STDIN_FILENO, buffer, sizeof(buffer));
    } while (received == -1 && errno == EINTR);

    if (received == -1) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return 0;
        }
        fprintf(stderr, "controller: read stdin failed: %s\n", strerror(errno));
        return -1;
    }

    if (received == 0) {
        if (state->input.length > 0 || state->input.discarding) {
            if (finish_input_line(state) == -1) {
                return -1;
            }
        }
        state->input.closed = true;
        state->stop_requested = true;
        return 0;
    }

    for (index = 0; index < (size_t)received; ++index) {
        char character = buffer[index];

        if (character == '\n') {
            if (finish_input_line(state) == -1) {
                return -1;
            }
            if (state->stop_requested) {
                break;
            }
        } else if (!state->input.discarding) {
            if (state->input.length + 1 < sizeof(state->input.data)) {
                state->input.data[state->input.length++] = character;
            } else {
                state->input.discarding = true;
            }
        }
    }

    return 0;
}

static int complete_direct_create_failure(
    ControllerState *state,
    DirectChild *child,
    const char *reason
)
{
    PendingRequest *pending = find_pending(state, child->request_id);
    NodeInfo *node = find_node(state, child->id);
    int result = 0;

    if (pending != NULL && pending->kind == PENDING_CREATE) {
        result = controller_output("Error: %s\n", reason);
        pending->used = false;
    }
    if (node != NULL && node->lifecycle == NODE_CREATING) {
        memset(node, 0, sizeof(*node));
    }
    return result;
}

static int handle_reaped_direct_child(
    ControllerState *state,
    DirectChild *child,
    int wait_status
)
{
    int result = 0;

    if (child->state == DIRECT_CHILD_STARTING) {
        result = complete_direct_create_failure(
            state,
            child,
            "child exited before READY"
        );
    } else if (child->state == DIRECT_CHILD_STOPPING_REMOVE) {
        PendingRequest *pending = find_pending(state, child->request_id);
        if (pending != NULL && pending->kind == PENDING_REMOVE) {
            int removed_id = pending->node_id;
            pending->used = false;
            remove_subtree(state, removed_id);
            result = controller_output("Ok\n");
        }
    } else if (child->state == DIRECT_CHILD_ACTIVE) {
        mark_subtree_unavailable(state, child->id);
        if (WIFSIGNALED(wait_status)) {
            fprintf(
                stderr,
                "controller: node %d terminated by signal %d\n",
                child->id,
                WTERMSIG(wait_status)
            );
        } else if (WIFEXITED(wait_status)) {
            fprintf(
                stderr,
                "controller: node %d exited with status %d\n",
                child->id,
                WEXITSTATUS(wait_status)
            );
        }
    }

    memset(child, 0, sizeof(*child));
    return result;
}

static int reap_direct_children(ControllerState *state)
{
    for (;;) {
        int wait_status = 0;
        pid_t pid = waitpid(-1, &wait_status, WNOHANG);

        if (pid > 0) {
            DirectChild *child = find_direct_child_by_pid(state, pid);
            if (child == NULL) {
                fprintf(
                    stderr,
                    "controller: reaped unknown child process %ld\n",
                    (long)pid
                );
                continue;
            }
            if (handle_reaped_direct_child(
                    state,
                    child,
                    wait_status
                ) == -1) {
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

        fprintf(stderr, "controller: waitpid failed: %s\n", strerror(errno));
        return -1;
    }

    return 0;
}

static int handle_direct_child_timeouts(
    ControllerState *state,
    int64_t now
)
{
    size_t index;

    for (index = 0; index < CONTROLLER_MAX_DIRECT_CHILDREN; ++index) {
        DirectChild *child = &state->direct_children[index];

        if (!child->used || now < child->deadline_ms) {
            continue;
        }

        if (child->state == DIRECT_CHILD_STARTING) {
            if (kill(child->pid, SIGKILL) == -1 && errno != ESRCH) {
                fprintf(
                    stderr,
                    "controller: kill starting node %d failed: %s\n",
                    child->id,
                    strerror(errno)
                );
                return -1;
            }
            if (complete_direct_create_failure(
                    state,
                    child,
                    "child did not become ready"
                ) == -1) {
                return -1;
            }
            child->state = DIRECT_CHILD_CLEANUP;
            child->request_id = 0;
            child->deadline_ms = now + CONTROLLER_STOP_TIMEOUT_MS;
        } else if (child->state == DIRECT_CHILD_STOPPING_REMOVE) {
            if (kill(child->pid, SIGKILL) == -1 && errno != ESRCH) {
                PendingRequest *pending = find_pending(
                    state,
                    child->request_id
                );
                if (pending != NULL) {
                    if (controller_output(
                            "Error: %s\n",
                            strerror(errno)
                        ) == -1) {
                        return -1;
                    }
                    pending->used = false;
                }
                child->state = DIRECT_CHILD_CLEANUP;
                child->request_id = 0;
            }
            child->deadline_ms = now + CONTROLLER_STOP_TIMEOUT_MS;
        } else if (child->state == DIRECT_CHILD_CLEANUP) {
            if (kill(child->pid, SIGKILL) == -1 && errno != ESRCH) {
                fprintf(
                    stderr,
                    "controller: repeated kill node %d failed: %s\n",
                    child->id,
                    strerror(errno)
                );
                return -1;
            }
            child->deadline_ms = now + CONTROLLER_STOP_TIMEOUT_MS;
        }
    }

    return 0;
}

static int handle_pending_timeouts(
    ControllerState *state,
    int64_t now
)
{
    size_t index;

    for (index = 0; index < CONTROLLER_MAX_PENDING; ++index) {
        PendingRequest *pending = &state->pending[index];

        if (!pending->used || now < pending->deadline_ms) {
            continue;
        }

        if (pending->kind == PENDING_CREATE) {
            NodeInfo *node = find_node(state, pending->node_id);
            if (node != NULL && node->lifecycle == NODE_CREATING) {
                memset(node, 0, sizeof(*node));
            }
            if (controller_output("Error: Parent is unavailable\n") == -1) {
                return -1;
            }
        } else if (pending->kind == PENDING_REMOVE) {
            mark_subtree_unavailable(state, pending->node_id);
            if (controller_output("Error: Node is unavailable\n") == -1) {
                return -1;
            }
        } else {
            mark_subtree_unavailable(state, pending->node_id);
            if (controller_output(
                    "Error:%d: Node is unavailable\n",
                    pending->node_id
                ) == -1) {
                return -1;
            }
        }

        pending->used = false;
    }

    return 0;
}

static int check_heartbeat_deadlines(
    ControllerState *state,
    int64_t now
)
{
    size_t index;
    int64_t unavailable_after;

    if (state->heartbeat_interval_ms <= 0) {
        return 0;
    }

    unavailable_after = state->heartbeat_interval_ms * 4;
    for (index = 0; index < CONTROLLER_MAX_NODES; ++index) {
        NodeInfo *node = &state->nodes[index];

        if (!node->used || node->lifecycle != NODE_ACTIVE ||
            node->unavailable_reported) {
            continue;
        }

        if (now - node->last_heartbeat_ms >= unavailable_after) {
            node->available = false;
            node->unavailable_reported = true;
            if (controller_output(
                    "Heartbit: node %d is unavailable now\n",
                    node->id
                ) == -1) {
                return -1;
            }
        }
    }

    return 0;
}

static long compute_poll_timeout(
    const ControllerState *state,
    int64_t now
)
{
    int64_t deadline = now + CONTROLLER_POLL_LIMIT_MS;
    size_t index;

    for (index = 0; index < CONTROLLER_MAX_PENDING; ++index) {
        if (state->pending[index].used &&
            state->pending[index].deadline_ms < deadline) {
            deadline = state->pending[index].deadline_ms;
        }
    }

    for (index = 0; index < CONTROLLER_MAX_DIRECT_CHILDREN; ++index) {
        const DirectChild *child = &state->direct_children[index];
        if (child->used && child->state != DIRECT_CHILD_ACTIVE &&
            child->deadline_ms < deadline) {
            deadline = child->deadline_ms;
        }
    }

    if (state->heartbeat_interval_ms > 0) {
        int64_t threshold = state->heartbeat_interval_ms * 4;
        for (index = 0; index < CONTROLLER_MAX_NODES; ++index) {
            const NodeInfo *node = &state->nodes[index];
            int64_t heartbeat_deadline;

            if (!node->used || node->lifecycle != NODE_ACTIVE ||
                node->unavailable_reported) {
                continue;
            }
            heartbeat_deadline = node->last_heartbeat_ms + threshold;
            if (heartbeat_deadline < deadline) {
                deadline = heartbeat_deadline;
            }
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

static int run_event_loop(ControllerState *state)
{
    while (!state->stop_requested && !g_terminate_requested) {
        zmq_pollitem_t items[2];
        int64_t now;
        long timeout;
        int poll_result;

        if (lab_monotonic_milliseconds(&now) == -1) {
            fprintf(stderr, "controller: clock_gettime failed: %s\n", strerror(errno));
            return -1;
        }

        if (reap_direct_children(state) == -1) {
            return -1;
        }
        if (handle_direct_child_timeouts(state, now) == -1 ||
            handle_pending_timeouts(state, now) == -1 ||
            check_heartbeat_deadlines(state, now) == -1) {
            return -1;
        }

        memset(items, 0, sizeof(items));
        items[0].socket = state->router;
        items[0].events = ZMQ_POLLIN;
        items[1].socket = NULL;
        items[1].fd = STDIN_FILENO;
        items[1].events = ZMQ_POLLIN;

        timeout = compute_poll_timeout(state, now);
        poll_result = zmq_poll(items, 2, timeout);
        if (poll_result == -1) {
            if (zmq_errno() == EINTR) {
                continue;
            }
            fprintf(
                stderr,
                "controller: zmq_poll failed: %s\n",
                zmq_strerror(zmq_errno())
            );
            return -1;
        }

        if ((items[0].revents & ZMQ_POLLIN) != 0 &&
            drain_router_messages(state) == -1) {
            return -1;
        }
        if (read_standard_input(state) == -1) {
            return -1;
        }
    }

    state->stop_requested = true;
    return 0;
}

static int shutdown_direct_children(ControllerState *state)
{
    size_t index;
    int result = 0;
    int64_t deadline = 0;
    bool have_deadline =
        lab_monotonic_milliseconds(&deadline) == 0;

    if (have_deadline) {
        deadline += CONTROLLER_SHUTDOWN_GRACE_MS;
    } else {
        fprintf(
            stderr,
            "controller: clock_gettime during shutdown failed: %s\n",
            strerror(errno)
        );
        result = -1;
    }

    for (index = 0; index < CONTROLLER_MAX_DIRECT_CHILDREN; ++index) {
        DirectChild *child = &state->direct_children[index];
        LabMessage shutdown_message;

        if (!child->used) {
            continue;
        }

        lab_message_init(&shutdown_message, LAB_MSG_SHUTDOWN);
        shutdown_message.target_id = child->id;
        if (lab_zmq_send_routed(
                state->router,
                child->id,
                &shutdown_message,
                0
            ) == -1) {
            fprintf(
                stderr,
                "controller: shutdown node %d failed: %s\n",
                child->id,
                zmq_strerror(zmq_errno())
            );
        }
    }

    while (count_direct_children(state) > 0 && have_deadline) {
        bool reaped_any = false;
        int64_t now;

        for (;;) {
            int wait_status = 0;
            pid_t pid = waitpid(-1, &wait_status, WNOHANG);

            if (pid > 0) {
                DirectChild *child = find_direct_child_by_pid(state, pid);
                if (child != NULL) {
                    memset(child, 0, sizeof(*child));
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
                    "controller: waitpid during shutdown failed: %s\n",
                    strerror(errno)
                );
                result = -1;
            }
            break;
        }

        if (count_direct_children(state) == 0) {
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
                        "controller: nanosleep failed: %s\n",
                        strerror(errno)
                    );
                    result = -1;
                    have_deadline = false;
                    break;
                }
            }
        }
    }

    for (index = 0; index < CONTROLLER_MAX_DIRECT_CHILDREN; ++index) {
        DirectChild *child = &state->direct_children[index];
        int wait_status = 0;
        pid_t waited;

        if (!child->used) {
            continue;
        }

        if (kill(child->pid, SIGKILL) == -1 && errno != ESRCH) {
            fprintf(
                stderr,
                "controller: SIGKILL node %d failed: %s\n",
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
                "controller: final waitpid node %d failed: %s\n",
                child->id,
                strerror(errno)
            );
            result = -1;
        }
        memset(child, 0, sizeof(*child));
    }

    return result;
}

int main(int argc, char *argv[])
{
    ControllerState *state = NULL;
    int exit_code = EXIT_FAILURE;
    int loop_result = -1;
    int close_failed = 0;

    if (argc != 1) {
        fprintf(stderr, "Usage: %s\n", argv[0]);
        return EXIT_FAILURE;
    }

    if (setvbuf(stdout, NULL, _IOLBF, 0) != 0) {
        fprintf(stderr, "controller: setvbuf failed\n");
        return EXIT_FAILURE;
    }

    state = calloc(1, sizeof(*state));
    if (state == NULL) {
        fprintf(stderr, "controller: calloc failed: %s\n", strerror(errno));
        return EXIT_FAILURE;
    }

    if (lab_enable_child_subreaper() == -1) {
        fprintf(
            stderr,
            "controller: enable child subreaper failed: %s\n",
            strerror(errno)
        );
        goto cleanup;
    }

    if (lab_resolve_sibling_executable(
            argv[0],
            "calculation_node",
            state->node_executable,
            sizeof(state->node_executable)
        ) == -1) {
        fprintf(
            stderr,
            "controller: cannot resolve calculation_node: %s\n",
            strerror(errno)
        );
        goto cleanup;
    }

    if (install_signal_handlers() == -1) {
        fprintf(stderr, "controller: sigaction failed: %s\n", strerror(errno));
        goto cleanup;
    }

    state->original_stdin_flags = fcntl(STDIN_FILENO, F_GETFL);
    if (state->original_stdin_flags == -1) {
        fprintf(
            stderr,
            "controller: fcntl(F_GETFL) failed: %s\n",
            strerror(errno)
        );
        goto cleanup;
    }
    if (fcntl(
            STDIN_FILENO,
            F_SETFL,
            state->original_stdin_flags | O_NONBLOCK
        ) == -1) {
        fprintf(
            stderr,
            "controller: fcntl(F_SETFL) failed: %s\n",
            strerror(errno)
        );
        goto cleanup;
    }
    state->stdin_flags_changed = true;

    state->context = zmq_ctx_new();
    if (state->context == NULL) {
        fprintf(
            stderr,
            "controller: zmq_ctx_new failed: %s\n",
            zmq_strerror(zmq_errno())
        );
        goto cleanup;
    }

    state->router = zmq_socket(state->context, ZMQ_ROUTER);
    if (state->router == NULL) {
        fprintf(
            stderr,
            "controller: create ROUTER failed: %s\n",
            zmq_strerror(zmq_errno())
        );
        goto cleanup;
    }

    if (lab_zmq_configure_router(state->router) == -1 ||
        lab_zmq_bind_loopback(
            state->router,
            state->endpoint,
            sizeof(state->endpoint)
        ) == -1) {
        fprintf(
            stderr,
            "controller: configure ROUTER failed: %s\n",
            zmq_strerror(zmq_errno())
        );
        goto cleanup;
    }

    loop_result = run_event_loop(state);
    if (shutdown_direct_children(state) == -1) {
        loop_result = -1;
    }
    exit_code = loop_result == 0 ? EXIT_SUCCESS : EXIT_FAILURE;

cleanup:
    if (state != NULL) {
        if (state->stdin_flags_changed &&
            fcntl(
                STDIN_FILENO,
                F_SETFL,
                state->original_stdin_flags
            ) == -1) {
            fprintf(
                stderr,
                "controller: restore stdin flags failed: %s\n",
                strerror(errno)
            );
            close_failed = 1;
        }
        if (state->router != NULL && zmq_close(state->router) == -1) {
            fprintf(
                stderr,
                "controller: close ROUTER failed: %s\n",
                zmq_strerror(zmq_errno())
            );
            close_failed = 1;
        }
        if (state->context != NULL &&
            zmq_ctx_term(state->context) == -1) {
            fprintf(
                stderr,
                "controller: terminate ZeroMQ context failed: %s\n",
                zmq_strerror(zmq_errno())
            );
            close_failed = 1;
        }
        free(state);
    }

    return close_failed ? EXIT_FAILURE : exit_code;
}
