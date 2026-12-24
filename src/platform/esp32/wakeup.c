#include "platform/esp32/wakeup.h"

#include <stdatomic.h>
#include <unistd.h>

#include <esp_err.h>
#include <esp_vfs_eventfd.h>

static int32_t event_fd = -1;
static atomic_bool signalled;

/* ---------- public ---------- */

bool Wakeup_Open(void)
{
    esp_vfs_eventfd_config_t config = ESP_VFS_EVENTD_CONFIG_DEFAULT();
    esp_err_t result = esp_vfs_eventfd_register(&config);

    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) {
        return false;
    }
    event_fd = eventfd(0, EFD_SUPPORT_ISR);

    return event_fd >= 0;
}

int32_t Wakeup_Fd(void)
{
    return event_fd;
}

void Wakeup_SignalFromInterrupt(void)
{
    const uint64_t increment = 1;

    if (atomic_exchange(&signalled, true)) {
        return;
    }
    write(event_fd, &increment, sizeof(increment));
}

void Wakeup_Clear(void)
{
    uint64_t count;

    if (!atomic_load(&signalled)) {
        return;
    }
    read(event_fd, &count, sizeof(count));
    atomic_store(&signalled, false);
}
