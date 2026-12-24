#include <stddef.h>

#include <esp_random.h>

#include <picotls.h>
#include <picotls/minicrypto.h>

/* ---------- public ---------- */

void ptls_minicrypto_random_bytes(void *destination, size_t size)
{
    esp_fill_random(destination, size);
}
