#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HELLO_NAME_SIZE 64
#define HELLO_SOFTWARE_VERSION_SIZE 16
#define HELLO_BODY_SIZE 88
#define HELLO_BODY_SIZE_MIN 72
#define PROTOCOL_VERSION 0

#define HELLO_CAP_RELIABLE_CHANNELS (1u << 0)
#define HELLO_CAP_TRANSACTIONS (1u << 1)
#define HELLO_CAP_ISOTP (1u << 2)
#define HELLO_CAP_TXN_HEARTBEAT (1u << 3)
#define HELLO_CAP_FRAME_DEMAND (1u << 4)

typedef enum tpeer_role_e {
    kPEER_ROLE_AGENT = 1,
    kPEER_ROLE_CLIENT = 2,
    kPEER_ROLE_ADMIN = 3,
    kPEER_ROLE_MAX,
} TPEER_ROLE;

typedef struct {
    uint8_t version;
    uint8_t role;
    uint32_t capabilities;
    char name[HELLO_NAME_SIZE];
    char software_version[HELLO_SOFTWARE_VERSION_SIZE];
} HelloMessage;

size_t HelloMessage_Encode(const HelloMessage *self, uint8_t *buffer, size_t buffer_size);
size_t HelloMessage_Build(uint8_t role, const char *name, uint32_t capabilities, uint8_t *buffer, size_t buffer_size);
bool HelloMessage_Decode(HelloMessage *self, const uint8_t *payload, size_t payload_length);
