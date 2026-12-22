#ifndef LAB6_8_PROTOCOL_H
#define LAB6_8_PROTOCOL_H

#include <stdint.h>

#define LAB_PROTOCOL_MAGIC UINT32_C(0x4f534c38)
#define LAB_PROTOCOL_VERSION UINT16_C(1)
#define LAB_MAX_ROUTE 128
#define LAB_MESSAGE_TEXT_SIZE 160

typedef enum {
    LAB_MSG_READY = 1,
    LAB_MSG_CREATE = 2,
    LAB_MSG_REMOVE = 3,
    LAB_MSG_EXEC = 4,
    LAB_MSG_HEARTBEAT_CONFIG = 5,
    LAB_MSG_SHUTDOWN = 6,
    LAB_MSG_RESPONSE = 7,
    LAB_MSG_HEARTBEAT = 8,
    LAB_MSG_NODE_DOWN = 9
} LabMessageType;

typedef enum {
    LAB_TIMER_NONE = 0,
    LAB_TIMER_START = 1,
    LAB_TIMER_STOP = 2,
    LAB_TIMER_TIME = 3
} LabTimerAction;

typedef enum {
    LAB_STATUS_OK = 0,
    LAB_STATUS_NOT_FOUND = 1,
    LAB_STATUS_UNAVAILABLE = 2,
    LAB_STATUS_INVALID = 3,
    LAB_STATUS_SYSTEM_ERROR = 4,
    LAB_STATUS_ALREADY_EXISTS = 5,
    LAB_STATUS_CAPACITY = 6
} LabStatus;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t type;
    uint64_t request_id;

    int32_t source_id;
    int32_t target_id;
    int32_t argument_id;
    int32_t operation;
    int32_t action;
    int32_t status;
    int32_t error_number;
    int64_t value;

    uint32_t route_length;
    uint32_t route_position;
    int32_t route[LAB_MAX_ROUTE];

    char text[LAB_MESSAGE_TEXT_SIZE];
} LabMessage;

void lab_message_init(LabMessage *message, LabMessageType type);
int lab_message_is_valid(const LabMessage *message);
void lab_message_make_response(
    LabMessage *response,
    const LabMessage *request,
    int source_id,
    LabStatus status,
    int error_number,
    int64_t value,
    const char *text
);

#endif
