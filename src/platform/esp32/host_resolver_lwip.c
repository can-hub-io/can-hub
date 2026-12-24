#include "platform/linux/shared/host_resolver.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <esp_netif.h>
#include <lwip/dns.h>
#include <lwip/sockets.h>

#include "platform/esp32/wakeup.h"
#include "platform/linux/shared/log.h"

#define DECIMAL_BASE 10

typedef enum tresolution_stage_e {
    kRESOLUTION_STAGE_RESOLVING,
    kRESOLUTION_STAGE_FOUND,
    kRESOLUTION_STAGE_FAILED,
    kRESOLUTION_STAGE_MAX
} TRESOLUTION_STAGE;

/*
 * The one resolution of the agent, over lwIP's own asynchronous lookup.
 * Everything that changes it runs on the lwIP task; the number tells an answer
 * to an earlier, released resolution from the current one.
 */
struct HostResolution {
    const char *host;
    struct sockaddr_in address;
    struct addrinfo addresses;
    uint32_t number;
    atomic_uint_least8_t stage;
};

static HostResolution resolution;

static esp_err_t startLookup(void *context);
static void onAnswer(const char *host, const ip_addr_t *address, void *context);
static void finish(const ip_addr_t *address);

/* ---------- public ---------- */

bool HostResolver_Start(HostResolver *self, const char *host, const char *port, const struct addrinfo *hints)
{
    HostResolver_Release(self);
    self->unresolved = false;

    resolution.host = host;
    memset(&resolution.address, 0, sizeof(resolution.address));
    resolution.address.sin_family = AF_INET;
    resolution.address.sin_port = htons((uint16_t)strtoul(port, NULL, DECIMAL_BASE));
    resolution.addresses = *hints;
    resolution.addresses.ai_addr = (struct sockaddr *)&resolution.address;
    resolution.addresses.ai_addrlen = sizeof(resolution.address);
    if (esp_netif_tcpip_exec(startLookup, NULL) != ESP_OK) {
        return false;
    }
    self->pending = &resolution;

    return true;
}

bool HostResolver_IsPending(const HostResolver *self)
{
    return self->pending != NULL;
}

int32_t HostResolver_Fd(const HostResolver *self)
{
    (void)self;

    return HOST_RESOLVER_NO_FD;
}

bool HostResolver_IsFinished(const HostResolver *self)
{
    return self->pending != NULL && atomic_load(&self->pending->stage) != kRESOLUTION_STAGE_RESOLVING;
}

const struct addrinfo *HostResolver_Addresses(HostResolver *self)
{
    if (!HostResolver_IsFinished(self)) {
        return NULL;
    }
    if (atomic_load(&self->pending->stage) == kRESOLUTION_STAGE_FOUND) {
        return &self->pending->addresses;
    }

    self->unresolved = true;
    LOG_WARN("could not resolve %s", self->pending->host);

    return NULL;
}

void HostResolver_Release(HostResolver *self)
{
    self->pending = NULL;
}

bool HostResolver_HostUnresolved(const HostResolver *self)
{
    return self->unresolved;
}

/* ---------- private ---------- */

static esp_err_t startLookup(void *context)
{
    ip_addr_t address;
    err_t result;

    (void)context;

    resolution.number++;
    atomic_store(&resolution.stage, kRESOLUTION_STAGE_RESOLVING);
    result = dns_gethostbyname_addrtype(
        resolution.host,
        &address,
        onAnswer,
        (void *)(uintptr_t)resolution.number,
        LWIP_DNS_ADDRTYPE_IPV4
    );
    if (result != ERR_INPROGRESS) {
        finish(result == ERR_OK ? &address : NULL);
    }

    return ESP_OK;
}

static void onAnswer(const char *host, const ip_addr_t *address, void *context)
{
    (void)host;

    if ((uint32_t)(uintptr_t)context == resolution.number) {
        finish(address);
    }
}

static void finish(const ip_addr_t *address)
{
    if (address != NULL) {
        resolution.address.sin_addr.s_addr = ip_2_ip4(address)->addr;
    }
    atomic_store(&resolution.stage, address != NULL ? kRESOLUTION_STAGE_FOUND : kRESOLUTION_STAGE_FAILED);
    Wakeup_Signal();
}
