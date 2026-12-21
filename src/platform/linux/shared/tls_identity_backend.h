#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TLS_IDENTITY_BACKEND_DER_MAX 1024

bool TlsIdentityBackend_Generate(
    const char *common_name,
    uint8_t *certificate_pem,
    size_t certificate_pem_size,
    size_t *certificate_pem_length,
    uint8_t *key_pem,
    size_t key_pem_size,
    size_t *key_pem_length
);
bool TlsIdentityBackend_GenerateDer(
    const char *common_name,
    uint8_t *certificate_der,
    size_t certificate_der_size,
    size_t *certificate_der_length,
    uint8_t *key_der,
    size_t key_der_size,
    size_t *key_der_length
);
