#include "protocol.h"

#include <stdio.h>
#include <string.h>

void lab_message_init(LabMessage *message, LabMessageType type)
{
    if (message == NULL) {
        return;
    }

    memset(message, 0, sizeof(*message));
    message->magic = LAB_PROTOCOL_MAGIC;
    message->version = LAB_PROTOCOL_VERSION;
    message->type = (uint16_t)type;
}

int lab_message_is_valid(const LabMessage *message)
{
    if (message == NULL ||
        message->magic != LAB_PROTOCOL_MAGIC ||
        message->version != LAB_PROTOCOL_VERSION) {
        return 0;
    }

    if (message->type < LAB_MSG_READY ||
        message->type > LAB_MSG_NODE_DOWN) {
        return 0;
    }

    if (message->route_length > LAB_MAX_ROUTE ||
        message->route_position > message->route_length) {
        return 0;
    }

    if (message->text[LAB_MESSAGE_TEXT_SIZE - 1] != '\0') {
        return 0;
    }

    if (message->type == LAB_MSG_RESPONSE &&
        (message->status < LAB_STATUS_OK ||
         message->status > LAB_STATUS_CAPACITY)) {
        return 0;
    }

    return 1;
}

void lab_message_make_response(
    LabMessage *response,
    const LabMessage *request,
    int source_id,
    LabStatus status,
    int error_number,
    int64_t value,
    const char *text
)
{
    if (response == NULL || request == NULL) {
        return;
    }

    lab_message_init(response, LAB_MSG_RESPONSE);
    response->request_id = request->request_id;
    response->source_id = source_id;
    response->target_id = request->target_id;
    response->argument_id = request->argument_id;
    response->operation = request->type;
    response->action = request->action;
    response->status = (int32_t)status;
    response->error_number = error_number;
    response->value = value;

    if (text != NULL) {
        int written = snprintf(response->text, sizeof(response->text), "%s", text);
        if (written < 0 || (size_t)written >= sizeof(response->text)) {
            response->text[sizeof(response->text) - 1] = '\0';
        }
    }
}
