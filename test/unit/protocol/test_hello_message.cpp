#include <cest>
#include <cstring>

extern "C" {
#include "protocol/hello_message.h"
#include "protocol/message_header.h"
#include "version.h"
}

describe("hello_message", []() {
    it("round-trips version, role, capabilities and name", []() {
        HelloMessage hello = { PROTOCOL_VERSION, kPEER_ROLE_CLIENT, 0xCAFE0001, "dashboard" };
        HelloMessage decoded;
        uint8_t buffer[128];
        size_t expected_size = MESSAGE_HEADER_SIZE + HELLO_BODY_SIZE;
        size_t encoded_size;
        bool decoded_ok;

        encoded_size = HelloMessage_Encode(&hello, buffer, sizeof(buffer));
        decoded_ok = HelloMessage_Decode(&decoded, buffer + MESSAGE_HEADER_SIZE, HELLO_BODY_SIZE);

        expect(encoded_size).toBe(expected_size);
        expect(decoded_ok).toBe(true);
        expect(decoded.version).toBe(PROTOCOL_VERSION);
        expect(decoded.role).toBe(kPEER_ROLE_CLIENT);
        expect(decoded.capabilities).toBe((uint32_t)0xCAFE0001);
        expect((const char *)decoded.name).toBe("dashboard");
    });

    it("round-trips the reliable-channels capability bit", []() {
        HelloMessage hello = { PROTOCOL_VERSION, kPEER_ROLE_CLIENT, HELLO_CAP_RELIABLE_CHANNELS, "dashboard" };
        HelloMessage decoded;
        uint8_t buffer[128];
        size_t encoded_size;
        bool decoded_ok;

        encoded_size = HelloMessage_Encode(&hello, buffer, sizeof(buffer));
        decoded_ok = HelloMessage_Decode(&decoded, buffer + MESSAGE_HEADER_SIZE, HELLO_BODY_SIZE);

        expect(encoded_size).toBe((size_t)(MESSAGE_HEADER_SIZE + HELLO_BODY_SIZE));
        expect(decoded_ok).toBe(true);
        expect((decoded.capabilities & HELLO_CAP_RELIABLE_CHANNELS) != 0).toBe(true);
    });

    it("builds and round-trips from role, name and capabilities", []() {
        HelloMessage decoded;
        uint8_t buffer[128];
        size_t expected_size = MESSAGE_HEADER_SIZE + HELLO_BODY_SIZE;
        size_t encoded_size;
        bool decoded_ok;

        encoded_size = HelloMessage_Build(kPEER_ROLE_CLIENT, "dashboard", 0xCAFE0001, buffer, sizeof(buffer));
        decoded_ok = HelloMessage_Decode(&decoded, buffer + MESSAGE_HEADER_SIZE, HELLO_BODY_SIZE);

        expect(encoded_size).toBe(expected_size);
        expect(decoded_ok).toBe(true);
        expect(decoded.version).toBe(PROTOCOL_VERSION);
        expect(decoded.role).toBe(kPEER_ROLE_CLIENT);
        expect(decoded.capabilities).toBe((uint32_t)0xCAFE0001);
        expect((const char *)decoded.name).toBe("dashboard");
    });

    it("announces the software version it was built with", []() {
        HelloMessage decoded;
        uint8_t buffer[128];

        HelloMessage_Build(kPEER_ROLE_AGENT, NULL, 0, buffer, sizeof(buffer));
        HelloMessage_Decode(&decoded, buffer + MESSAGE_HEADER_SIZE, HELLO_BODY_SIZE);

        expect((const char *)decoded.software_version).toBe(Version_String());
    });

    it("takes a hello from before the software version existed", []() {
        HelloMessage decoded;
        uint8_t buffer[128];
        bool decoded_ok;

        HelloMessage_Build(kPEER_ROLE_CLIENT, "dashboard", 0, buffer, sizeof(buffer));
        decoded_ok = HelloMessage_Decode(&decoded, buffer + MESSAGE_HEADER_SIZE, HELLO_BODY_SIZE_MIN);

        expect(decoded_ok).toBe(true);
        expect((const char *)decoded.name).toBe("dashboard");
        expect((const char *)decoded.software_version).toBe("");
    });

    it("builds an empty name from a null pointer", []() {
        HelloMessage decoded;
        uint8_t buffer[128];
        size_t encoded_size;

        encoded_size = HelloMessage_Build(kPEER_ROLE_AGENT, NULL, 0, buffer, sizeof(buffer));
        HelloMessage_Decode(&decoded, buffer + MESSAGE_HEADER_SIZE, HELLO_BODY_SIZE);

        expect(encoded_size).toBe((size_t)(MESSAGE_HEADER_SIZE + HELLO_BODY_SIZE));
        expect((const char *)decoded.name).toBe("");
    });

    it("truncates an over-long name when building", []() {
        char long_name[HELLO_NAME_SIZE + 16];
        HelloMessage decoded;
        uint8_t buffer[128];

        memset(long_name, 'x', sizeof(long_name) - 1);
        long_name[sizeof(long_name) - 1] = '\0';

        HelloMessage_Build(kPEER_ROLE_CLIENT, long_name, 0, buffer, sizeof(buffer));
        HelloMessage_Decode(&decoded, buffer + MESSAGE_HEADER_SIZE, HELLO_BODY_SIZE);

        expect(strlen(decoded.name)).toBe((size_t)(HELLO_NAME_SIZE - 1));
    });

    it("rejects building into a too-small buffer", []() {
        uint8_t buffer[8];
        size_t encoded_size;

        encoded_size = HelloMessage_Build(kPEER_ROLE_CLIENT, "x", 0, buffer, sizeof(buffer));

        expect(encoded_size).toBe((size_t)0);
    });

    it("rejects encoding an invalid role", []() {
        HelloMessage hello = { PROTOCOL_VERSION, 0, 0, "" };
        uint8_t buffer[32];
        size_t encoded_size;

        encoded_size = HelloMessage_Encode(&hello, buffer, sizeof(buffer));

        expect(encoded_size).toBe((size_t)0);
    });

    it("rejects decoding an invalid role", []() {
        HelloMessage decoded;
        uint8_t payload[HELLO_BODY_SIZE] = { PROTOCOL_VERSION, kPEER_ROLE_MAX, 0, 0, 0, 0, 0, 0 };
        bool decoded_ok;

        decoded_ok = HelloMessage_Decode(&decoded, payload, HELLO_BODY_SIZE);

        expect(decoded_ok).toBe(false);
    });

    it("rejects a truncated payload", []() {
        HelloMessage decoded;
        uint8_t payload[HELLO_BODY_SIZE] = { 0 };
        bool decoded_ok;

        decoded_ok = HelloMessage_Decode(&decoded, payload, HELLO_BODY_SIZE_MIN - 1);

        expect(decoded_ok).toBe(false);
    });
});
