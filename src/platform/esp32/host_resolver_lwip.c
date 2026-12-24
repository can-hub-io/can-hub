#include "platform/linux/shared/host_resolver.h"

#include <stddef.h>

struct HostResolution {
    struct addrinfo *addresses;
};

static HostResolution resolution;

/* ---------- public ---------- */

bool HostResolver_Start(HostResolver *self, const char *host, const char *port, const struct addrinfo *hints)
{
    resolution.addresses = NULL;
    self->unresolved = getaddrinfo(host, port, hints, &resolution.addresses) != 0;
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
    return self->pending != NULL;
}

const struct addrinfo *HostResolver_Addresses(HostResolver *self)
{
    return self->pending->addresses;
}

void HostResolver_Release(HostResolver *self)
{
    if (self->pending != NULL && self->pending->addresses != NULL) {
        freeaddrinfo(self->pending->addresses);
        self->pending->addresses = NULL;
    }
    self->pending = NULL;
}

bool HostResolver_HostUnresolved(const HostResolver *self)
{
    return self->unresolved;
}
