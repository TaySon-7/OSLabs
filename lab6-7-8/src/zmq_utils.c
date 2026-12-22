#include "zmq_utils.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zmq.h>

#define LAB_ZMQ_SEND_TIMEOUT_MS 200
#define LAB_ZMQ_HIGH_WATER_MARK 1024

static int receive_has_more(void *socket, int *more)
{
    size_t size = sizeof(*more);
    return zmq_getsockopt(socket, ZMQ_RCVMORE, more, &size);
}

static int drain_remaining_frames(void *socket, int more)
{
    unsigned char discarded[256];

    while (more) {
        if (zmq_recv(socket, discarded, sizeof(discarded), 0) == -1) {
            return -1;
        }
        if (receive_has_more(socket, &more) == -1) {
            return -1;
        }
    }
    return 0;
}

static int parse_routing_id(const char *data, int size, int *routing_id)
{
    char text[32];
    char *end = NULL;
    long value;

    if (size <= 0 || (size_t)size >= sizeof(text)) {
        return -1;
    }

    memcpy(text, data, (size_t)size);
    text[size] = '\0';

    errno = 0;
    value = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' ||
        value < 0 || value > INT_MAX) {
        return -1;
    }

    *routing_id = (int)value;
    return 0;
}

int lab_zmq_configure_socket(void *socket)
{
    int linger = 0;
    int send_timeout = LAB_ZMQ_SEND_TIMEOUT_MS;
    int high_water_mark = LAB_ZMQ_HIGH_WATER_MARK;

    if (socket == NULL) {
        errno = EINVAL;
        return -1;
    }

    if (zmq_setsockopt(socket, ZMQ_LINGER, &linger, sizeof(linger)) == -1 ||
        zmq_setsockopt(
            socket,
            ZMQ_SNDTIMEO,
            &send_timeout,
            sizeof(send_timeout)
        ) == -1 ||
        zmq_setsockopt(
            socket,
            ZMQ_SNDHWM,
            &high_water_mark,
            sizeof(high_water_mark)
        ) == -1 ||
        zmq_setsockopt(
            socket,
            ZMQ_RCVHWM,
            &high_water_mark,
            sizeof(high_water_mark)
        ) == -1) {
        return -1;
    }

    return 0;
}

int lab_zmq_configure_router(void *socket)
{
    int enabled = 1;

    if (lab_zmq_configure_socket(socket) == -1) {
        return -1;
    }

    if (zmq_setsockopt(
            socket,
            ZMQ_ROUTER_MANDATORY,
            &enabled,
            sizeof(enabled)
        ) == -1 ||
        zmq_setsockopt(
            socket,
            ZMQ_ROUTER_HANDOVER,
            &enabled,
            sizeof(enabled)
        ) == -1) {
        return -1;
    }

    return 0;
}

int lab_zmq_set_routing_id(void *socket, int node_id)
{
    char text[32];
    int written;

    if (socket == NULL || node_id < 0) {
        errno = EINVAL;
        return -1;
    }

    written = snprintf(text, sizeof(text), "%d", node_id);
    if (written < 0 || (size_t)written >= sizeof(text)) {
        errno = EOVERFLOW;
        return -1;
    }

    return zmq_setsockopt(
        socket,
        ZMQ_ROUTING_ID,
        text,
        (size_t)written
    );
}

int lab_zmq_bind_loopback(void *socket, char *endpoint, size_t capacity)
{
    size_t endpoint_size = capacity;

    if (socket == NULL || endpoint == NULL || capacity < 2) {
        errno = EINVAL;
        return -1;
    }

    if (zmq_bind(socket, "tcp://127.0.0.1:*") == -1) {
        return -1;
    }

    if (zmq_getsockopt(
            socket,
            ZMQ_LAST_ENDPOINT,
            endpoint,
            &endpoint_size
        ) == -1) {
        return -1;
    }

    if (endpoint_size == 0 || endpoint_size > capacity) {
        errno = EOVERFLOW;
        return -1;
    }

    endpoint[capacity - 1] = '\0';
    return 0;
}

int lab_zmq_send_message(void *socket, const LabMessage *message, int flags)
{
    if (socket == NULL || !lab_message_is_valid(message)) {
        errno = EINVAL;
        return -1;
    }

    return zmq_send(socket, message, sizeof(*message), flags) == -1 ? -1 : 0;
}

int lab_zmq_send_routed(
    void *socket,
    int routing_id,
    const LabMessage *message,
    int flags
)
{
    char identity[32];
    int written;

    if (socket == NULL || routing_id < 0 || !lab_message_is_valid(message)) {
        errno = EINVAL;
        return -1;
    }

    written = snprintf(identity, sizeof(identity), "%d", routing_id);
    if (written < 0 || (size_t)written >= sizeof(identity)) {
        errno = EOVERFLOW;
        return -1;
    }

    if (zmq_send(
            socket,
            identity,
            (size_t)written,
            flags | ZMQ_SNDMORE
        ) == -1) {
        return -1;
    }

    return zmq_send(socket, message, sizeof(*message), flags) == -1 ? -1 : 0;
}

LabReceiveResult lab_zmq_receive_message(
    void *socket,
    LabMessage *message,
    int flags
)
{
    int received;
    int more = 0;

    if (socket == NULL || message == NULL) {
        errno = EINVAL;
        return LAB_RECEIVE_ERROR;
    }

    received = zmq_recv(socket, message, sizeof(*message), flags);
    if (received == -1) {
        return zmq_errno() == EAGAIN
            ? LAB_RECEIVE_AGAIN
            : LAB_RECEIVE_ERROR;
    }

    if (receive_has_more(socket, &more) == -1) {
        return LAB_RECEIVE_ERROR;
    }

    if (more && drain_remaining_frames(socket, more) == -1) {
        return LAB_RECEIVE_ERROR;
    }

    if (received != (int)sizeof(*message) || more ||
        !lab_message_is_valid(message)) {
        return LAB_RECEIVE_INVALID;
    }

    return LAB_RECEIVE_OK;
}

LabReceiveResult lab_zmq_receive_routed(
    void *socket,
    int *routing_id,
    LabMessage *message,
    int flags
)
{
    char identity[32];
    int identity_size;
    int message_size;
    int more = 0;
    int extra = 0;
    int valid_identity;

    if (socket == NULL || routing_id == NULL || message == NULL) {
        errno = EINVAL;
        return LAB_RECEIVE_ERROR;
    }

    identity_size = zmq_recv(socket, identity, sizeof(identity), flags);
    if (identity_size == -1) {
        return zmq_errno() == EAGAIN
            ? LAB_RECEIVE_AGAIN
            : LAB_RECEIVE_ERROR;
    }

    valid_identity = parse_routing_id(identity, identity_size, routing_id);

    if (receive_has_more(socket, &more) == -1) {
        return LAB_RECEIVE_ERROR;
    }
    if (!more) {
        return LAB_RECEIVE_INVALID;
    }

    message_size = zmq_recv(socket, message, sizeof(*message), 0);
    if (message_size == -1) {
        return LAB_RECEIVE_ERROR;
    }

    if (receive_has_more(socket, &extra) == -1) {
        return LAB_RECEIVE_ERROR;
    }
    if (extra && drain_remaining_frames(socket, extra) == -1) {
        return LAB_RECEIVE_ERROR;
    }

    if (valid_identity == -1 || message_size != (int)sizeof(*message) ||
        extra || !lab_message_is_valid(message)) {
        return LAB_RECEIVE_INVALID;
    }

    return LAB_RECEIVE_OK;
}
