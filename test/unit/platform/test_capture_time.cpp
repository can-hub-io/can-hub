#include <cest>

#include <cstring>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <unistd.h>

extern "C" {
#include "platform/linux/clock/clock.h"
#include "platform/linux/socketcan/capture_time.h"
}

#define STAMPING_START_LIMIT_US 2000000

static int32_t receiver;
static int32_t sender;

static void openLoopbackPair();
static void sendByte();
static void waitUntilKernelStamps();
static uint64_t waitForNextMicrosecond();
static uint64_t receiveTime();

describe("capture_time", []() {
    beforeEach([]() {
        openLoopbackPair();
    });

    afterEach([]() {
        close(sender);
        close(receiver);
    });

    it("reports when a message arrived, not when it was read", []() {
        CaptureTime_Enable(receiver);
        waitUntilKernelStamps();
        uint64_t before_arrival = Clock_RealtimeUs();
        sendByte();
        uint64_t after_arrival = Clock_RealtimeUs();
        waitForNextMicrosecond();

        uint64_t received_at = receiveTime();

        expect(received_at >= before_arrival).toBe(true);
        expect(received_at <= after_arrival).toBe(true);
    });

    it("falls back to the current time without a kernel timestamp", []() {
        sendByte();
        uint64_t before_read = waitForNextMicrosecond();

        uint64_t received_at = receiveTime();

        expect(received_at >= before_read).toBe(true);
        expect(received_at <= Clock_RealtimeUs()).toBe(true);
    });
});

static void openLoopbackPair()
{
    struct sockaddr_in address;
    socklen_t address_size = sizeof(address);

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    receiver = socket(AF_INET, SOCK_DGRAM, 0);
    sender = socket(AF_INET, SOCK_DGRAM, 0);
    bind(receiver, (struct sockaddr *)&address, sizeof(address));
    getsockname(receiver, (struct sockaddr *)&address, &address_size);
    connect(sender, (struct sockaddr *)&address, sizeof(address));
}

static void sendByte()
{
    uint8_t byte = 0x5A;

    send(sender, &byte, sizeof(byte), 0);
}

// The kernel starts stamping from a work item, shortly after the first socket asks.
static void waitUntilKernelStamps()
{
    uint64_t deadline = Clock_RealtimeUs() + STAMPING_START_LIMIT_US;
    uint64_t after_arrival;

    do {
        sendByte();
        after_arrival = Clock_RealtimeUs();
        waitForNextMicrosecond();
    } while (receiveTime() > after_arrival && after_arrival < deadline);
}

static uint64_t waitForNextMicrosecond()
{
    uint64_t start = Clock_RealtimeUs();
    uint64_t now = start;

    while (now <= start) {
        now = Clock_RealtimeUs();
    }

    return now;
}

static uint64_t receiveTime()
{
    alignas(struct cmsghdr) uint8_t control[CAPTURE_TIME_CONTROL_SIZE];
    uint8_t byte;
    struct iovec vector = { &byte, sizeof(byte) };
    struct msghdr message;

    memset(&message, 0, sizeof(message));
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    recvmsg(receiver, &message, 0);

    return CaptureTime_ReceivedUs(&message);
}
