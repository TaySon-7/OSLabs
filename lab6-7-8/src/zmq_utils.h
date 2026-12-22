#ifndef LAB6_8_ZMQ_UTILS_H
#define LAB6_8_ZMQ_UTILS_H

#include "protocol.h"

#include <stddef.h>

typedef enum {
    LAB_RECEIVE_ERROR = -1,
    LAB_RECEIVE_INVALID = -2,
    LAB_RECEIVE_AGAIN = 0,
    LAB_RECEIVE_OK = 1
} LabReceiveResult;

int lab_zmq_configure_socket(void *socket);
int lab_zmq_configure_router(void *socket);
int lab_zmq_set_routing_id(void *socket, int node_id);
int lab_zmq_bind_loopback(void *socket, char *endpoint, size_t capacity);

int lab_zmq_send_message(void *socket, const LabMessage *message, int flags);
int lab_zmq_send_routed(
    void *socket,
    int routing_id,
    const LabMessage *message,
    int flags
);

LabReceiveResult lab_zmq_receive_message(
    void *socket,
    LabMessage *message,
    int flags
);
LabReceiveResult lab_zmq_receive_routed(
    void *socket,
    int *routing_id,
    LabMessage *message,
    int flags
);

#endif
