#include <cest>

#include <errno.h>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cstring>

extern "C" {
#include "platform/linux/shared/accept_reserve.h"
}

#define LISTEN_SOCKET_PATH "/tmp/can_hub_test_accept_reserve.sock"
#define LISTEN_BACKLOG 4
#define SPARE_DESCRIPTORS 16
#define FILLER_MAX 64
#define PROBE_SIZE 1

static int32_t listen_fd;
static int32_t client_fd;
static int32_t second_client_fd;
static int32_t accepted_fd;
static int32_t accept_error;
static int32_t backlog_error;
static ssize_t client_read;
static ssize_t second_client_read;
static struct rlimit original_limit;
static int32_t fillers[FILLER_MAX];
static int32_t filler_count;

static void openListener(void);
static void closeListener(void);
static int32_t connectClient(void);
static void acceptOnce(void);
static void acceptWithDescriptorsExhausted(void);
static void exhaustDescriptors(void);
static void releaseDescriptors(void);
static void readClients(void);
static void probeBacklog(void);

describe("accept_reserve", []() {
    beforeEach([]() {
        openListener();
        accepted_fd = -1;
        second_client_fd = -1;
    });

    afterEach([]() {
        if (accepted_fd >= 0) {
            close(accepted_fd);
        }
        close(client_fd);
        if (second_client_fd >= 0) {
            close(second_client_fd);
        }
        closeListener();
    });

    it("hands over a pending connection", []() {
        client_fd = connectClient();

        acceptOnce();

        expect(accepted_fd >= 0).toBe(true);
    });

    it("sheds every pending connection when the process is out of descriptors", []() {
        client_fd = connectClient();
        second_client_fd = connectClient();

        acceptWithDescriptorsExhausted();
        readClients();
        probeBacklog();

        expect(accepted_fd).toBe(-1);
        expect(accept_error).toBe(EAGAIN);
        expect(client_read).toBe(0);
        expect(second_client_read).toBe(0);
        expect(backlog_error).toBe(EAGAIN);
    });
});

static void openListener(void)
{
    struct sockaddr_un address;

    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    strncpy(address.sun_path, LISTEN_SOCKET_PATH, sizeof(address.sun_path) - 1);
    unlink(LISTEN_SOCKET_PATH);
    listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
    bind(listen_fd, (struct sockaddr *)&address, sizeof(address));
    listen(listen_fd, LISTEN_BACKLOG);
}

static void closeListener(void)
{
    close(listen_fd);
    unlink(LISTEN_SOCKET_PATH);
}

static int32_t connectClient(void)
{
    struct sockaddr_un address;
    int32_t fd;

    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    strncpy(address.sun_path, LISTEN_SOCKET_PATH, sizeof(address.sun_path) - 1);
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    connect(fd, (struct sockaddr *)&address, sizeof(address));
    return fd;
}

static void acceptOnce(void)
{
    accepted_fd = AcceptReserve_Accept(listen_fd, NULL, NULL);
    accept_error = errno;
}

static void acceptWithDescriptorsExhausted(void)
{
    exhaustDescriptors();
    acceptOnce();
    releaseDescriptors();
}

static void exhaustDescriptors(void)
{
    struct rlimit lowered;
    int32_t highest_fd = dup(listen_fd);

    close(highest_fd);
    getrlimit(RLIMIT_NOFILE, &original_limit);
    lowered = original_limit;
    lowered.rlim_cur = highest_fd + SPARE_DESCRIPTORS;
    setrlimit(RLIMIT_NOFILE, &lowered);
    filler_count = 0;
    while (filler_count < FILLER_MAX) {
        int32_t filler = dup(listen_fd);
        if (filler < 0) {
            return;
        }
        fillers[filler_count++] = filler;
    }
}

static void releaseDescriptors(void)
{
    int32_t i;

    for (i = 0; i < filler_count; i++) {
        close(fillers[i]);
    }
    setrlimit(RLIMIT_NOFILE, &original_limit);
}

static void readClients(void)
{
    uint8_t probe[PROBE_SIZE];

    client_read = recv(client_fd, probe, sizeof(probe), MSG_DONTWAIT);
    second_client_read = recv(second_client_fd, probe, sizeof(probe), MSG_DONTWAIT);
}

static void probeBacklog(void)
{
    int32_t probe_fd = accept4(listen_fd, NULL, NULL, SOCK_NONBLOCK);

    backlog_error = probe_fd < 0 ? errno : 0;
    if (probe_fd >= 0) {
        close(probe_fd);
    }
}
