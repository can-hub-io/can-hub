#include <cest>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>

extern "C" {
#include "platform/linux/quic/quic_udp_receiver.h"
}

#define LOOPBACK "127.0.0.1"
#define LOG_PATH "/tmp/can_hub_test_quic_udp_receiver.log"
#define LOG_FILE_MODE 0600
#define LOG_LINE_SIZE 512
#define OVERFLOW_WARNING "the kernel is dropping QUIC packets"
#define PACKET_SIZE 64
#define FLOOD_PACKETS 20000
#define NO_DESCRIPTOR (-1)

static QuicUdpReceiver receiver;
static int32_t receiver_fd;
static int32_t sender_fd;
static int32_t original_stderr;
static ssize_t received;
static uint16_t source_port;

static void openSockets(void);
static void closeSockets(void);
static void replaceSockets(void);
static uint16_t portOf(int32_t fd);
static void sendPackets(uint32_t count);
static void receiveOne(void);
static void overflow(void);
static void redirectLog(void);
static void restoreLog(void);
static uint32_t warningsLogged(void);

describe("QuicUdpReceiver", []() {
    beforeEach([]() {
        redirectLog();
        memset(&receiver, 0, sizeof(receiver));
        openSockets();
    });

    afterEach([]() {
        closeSockets();
        restoreLog();
    });

    it("hands over a packet and where it came from", []() {
        sendPackets(1);

        receiveOne();

        expect(received).toBe((ssize_t)PACKET_SIZE);
        expect(source_port).toBe(portOf(sender_fd));
        expect(QuicUdpReceiver_Dropped(&receiver)).toBe((uint32_t)0);
        expect(warningsLogged()).toBe((uint32_t)0);
    });

    it("counts what the kernel dropped and warns only the first time", []() {
        overflow();
        overflow();

        expect(QuicUdpReceiver_Dropped(&receiver) > 0).toBe(true);
        expect(warningsLogged()).toBe((uint32_t)1);
    });

    it("does not warn again once a reconnect replaced the socket", []() {
        overflow();

        replaceSockets();
        overflow();

        expect(QuicUdpReceiver_Dropped(&receiver) > 0).toBe(true);
        expect(warningsLogged()).toBe((uint32_t)1);
    });
});

static void openSockets(void)
{
    struct sockaddr_in address;

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    inet_pton(AF_INET, LOOPBACK, &address.sin_addr);
    receiver_fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    bind(receiver_fd, (struct sockaddr *)&address, sizeof(address));
    QuicUdpReceiver_Watch(&receiver, receiver_fd);

    address.sin_port = htons(portOf(receiver_fd));
    sender_fd = socket(AF_INET, SOCK_DGRAM, 0);
    connect(sender_fd, (struct sockaddr *)&address, sizeof(address));
}

static void closeSockets(void)
{
    close(receiver_fd);
    close(sender_fd);
    receiver_fd = NO_DESCRIPTOR;
    sender_fd = NO_DESCRIPTOR;
}

static void replaceSockets(void)
{
    closeSockets();
    openSockets();
}

static uint16_t portOf(int32_t fd)
{
    struct sockaddr_in address;
    socklen_t size = sizeof(address);

    getsockname(fd, (struct sockaddr *)&address, &size);

    return ntohs(address.sin_port);
}

static void sendPackets(uint32_t count)
{
    uint8_t packet[PACKET_SIZE] = { 0 };
    uint32_t i;

    for(i=0; i<count; i++) {
        send(sender_fd, packet, sizeof(packet), 0);
    }
}

static void receiveOne(void)
{
    uint8_t packet[PACKET_SIZE];
    struct sockaddr_storage address;
    socklen_t size;

    received = QuicUdpReceiver_ReceiveFrom(&receiver, receiver_fd, packet, sizeof(packet), &address, &size);
    source_port = ntohs(((struct sockaddr_in *)&address)->sin_port);
}

static void overflow(void)
{
    uint8_t packet[PACKET_SIZE];

    sendPackets(FLOOD_PACKETS);
    while (QuicUdpReceiver_Receive(&receiver, receiver_fd, packet, sizeof(packet)) > 0) {
    }
    sendPackets(1);
    QuicUdpReceiver_Receive(&receiver, receiver_fd, packet, sizeof(packet));
}

static void redirectLog(void)
{
    int32_t log_fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, LOG_FILE_MODE);

    original_stderr = dup(STDERR_FILENO);
    dup2(log_fd, STDERR_FILENO);
    close(log_fd);
}

static void restoreLog(void)
{
    dup2(original_stderr, STDERR_FILENO);
    close(original_stderr);
    unlink(LOG_PATH);
}

static uint32_t warningsLogged(void)
{
    FILE *log = fopen(LOG_PATH, "r");
    char line[LOG_LINE_SIZE];
    uint32_t count = 0;

    while (fgets(line, sizeof(line), log) != NULL) {
        if (strstr(line, OVERFLOW_WARNING) != NULL) {
            count++;
        }
    }
    fclose(log);

    return count;
}
