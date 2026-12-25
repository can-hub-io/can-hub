# The can-hub agent as an ESP-IDF component: the agent core, the QUIC client and
# its TLS stack from the same sources as the Linux agent, plus the adapters in
# src/platform/esp32. Third-party sources are fetched at the versions pinned in
# cmake/, like in every other build.
set(ROOT "${CMAKE_CURRENT_LIST_DIR}/../../..")
set(COMPONENT_REQUIREMENTS esp_driver_gpio esp_driver_twai esp_hw_support esp_netif esp_timer log lwip nvs_flash soc vfs)

# ESP-IDF first reads every component in script mode, only for its requirements.
if(CMAKE_BUILD_EARLY_EXPANSION)
    idf_component_register(INCLUDE_DIRS "include" PRIV_REQUIRES ${COMPONENT_REQUIREMENTS})
    return()
endif()

include(FetchContent)
get_filename_component(CAN_HUB_ROOT_DIR "${ROOT}" ABSOLUTE)
include("${ROOT}/cmake/picotls_source.cmake")
include("${ROOT}/cmake/monocypher_source.cmake")
include("${ROOT}/cmake/ngtcp2_source.cmake")
if(POLICY CMP0169)
    cmake_policy(SET CMP0169 OLD)
endif()
FetchContent_GetProperties(ngtcp2)
if(NOT ngtcp2_POPULATED)
    FetchContent_Populate(ngtcp2)
endif()
include("${ROOT}/cmake/ngtcp2_picotls_backend.cmake")

set(PICOTLS "${CAN_HUB_PICOTLS_PREFIX}")
set(MONOCYPHER "${CAN_HUB_MONOCYPHER_PREFIX}/src")
set(NGTCP2 "${ngtcp2_SOURCE_DIR}")
set(NGTCP2_BUILD "${ngtcp2_BINARY_DIR}")

string(REPLACE "." ";" _ngtcp2_version "${CAN_HUB_NGTCP2_VERSION}")
list(GET _ngtcp2_version 0 _ngtcp2_major)
list(GET _ngtcp2_version 1 _ngtcp2_minor)
list(GET _ngtcp2_version 2 _ngtcp2_patch)
set(PACKAGE_VERSION "${CAN_HUB_NGTCP2_VERSION}")
math(EXPR PACKAGE_VERSION_NUM
     "(${_ngtcp2_major} << 16) | (${_ngtcp2_minor} << 8) | ${_ngtcp2_patch}" OUTPUT_FORMAT HEXADECIMAL)
configure_file("${NGTCP2}/lib/includes/ngtcp2/version.h.in" "${NGTCP2_BUILD}/lib/includes/ngtcp2/version.h" @ONLY)

file(GLOB NGTCP2_SOURCES "${NGTCP2}/lib/*.c")
file(GLOB PROTOCOL_SOURCES "${ROOT}/src/protocol/*.c")
file(GLOB AGENT_SOURCES "${ROOT}/src/agent/*.c" "${ROOT}/src/agent/domain/*.c")
list(REMOVE_ITEM PROTOCOL_SOURCES "${ROOT}/src/protocol/admin_message.c")

file(STRINGS "${ROOT}/CMakeLists.txt" CAN_HUB_PROJECT_LINE REGEX "^project\\(can_hub VERSION")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" CAN_HUB_VERSION "${CAN_HUB_PROJECT_LINE}")

set(THIRD_PARTY_SOURCES
    ${NGTCP2_SOURCES}
    "${CAN_HUB_NGTCP2_BACKEND}"
    "${NGTCP2}/crypto/shared.c"
    "${PICOTLS}/lib/picotls.c"
    "${PICOTLS}/lib/pembase64.c"
    "${PICOTLS}/lib/hpke.c"
    "${PICOTLS}/lib/cifra.c"
    "${PICOTLS}/lib/cifra/x25519.c"
    "${PICOTLS}/lib/cifra/chacha20.c"
    "${PICOTLS}/lib/cifra/aes128.c"
    "${PICOTLS}/lib/cifra/aes256.c"
    "${PICOTLS}/lib/uecc.c"
    "${PICOTLS}/lib/asn1.c"
    "${PICOTLS}/lib/minicrypto-pem.c"
    "${PICOTLS}/lib/ffx.c"
    "${PICOTLS}/deps/micro-ecc/uECC.c"
    "${PICOTLS}/deps/cifra/src/aes.c"
    "${PICOTLS}/deps/cifra/src/blockwise.c"
    "${PICOTLS}/deps/cifra/src/chacha20.c"
    "${PICOTLS}/deps/cifra/src/chash.c"
    "${PICOTLS}/deps/cifra/src/curve25519.c"
    "${PICOTLS}/deps/cifra/src/drbg.c"
    "${PICOTLS}/deps/cifra/src/gcm.c"
    "${PICOTLS}/deps/cifra/src/gf128.c"
    "${PICOTLS}/deps/cifra/src/hmac.c"
    "${PICOTLS}/deps/cifra/src/modes.c"
    "${PICOTLS}/deps/cifra/src/poly1305.c"
    "${PICOTLS}/deps/cifra/src/salsa20.c"
    "${PICOTLS}/deps/cifra/src/sha256.c"
    "${PICOTLS}/deps/cifra/src/sha512.c"
    "${MONOCYPHER}/monocypher.c"
    "${MONOCYPHER}/optional/monocypher-ed25519.c"
)

idf_component_register(
    SRCS
        ${THIRD_PARTY_SOURCES}
        ${PROTOCOL_SOURCES}
        ${AGENT_SOURCES}
        "${ROOT}/src/version.c"
        "${ROOT}/src/platform/esp32/can_hub_agent.c"
        "${ROOT}/src/platform/esp32/clock_esp32.c"
        "${ROOT}/src/platform/esp32/host_resolver_lwip.c"
        "${ROOT}/src/platform/esp32/log_esp32.c"
        "${ROOT}/src/platform/esp32/nvs_bus_settings.c"
        "${ROOT}/src/platform/esp32/nvs_identity.c"
        "${ROOT}/src/platform/esp32/nvs_pin_store.c"
        "${ROOT}/src/platform/esp32/random_esp32.c"
        "${ROOT}/src/platform/esp32/twai_adapter.c"
        "${ROOT}/src/platform/esp32/twai_settings.c"
        "${ROOT}/src/platform/esp32/udp_endpoint_lwip.c"
        "${ROOT}/src/platform/esp32/wakeup.c"
        "${ROOT}/src/shared/bounded_string.c"
        "${ROOT}/src/shared/reconnect_backoff.c"
        "${ROOT}/src/platform/linux/shared/message_framer.c"
        "${ROOT}/src/platform/linux/shared/pinned_server_verifier.c"
        "${ROOT}/src/platform/linux/shared/tls_aead.c"
        "${ROOT}/src/platform/linux/shared/tls_defaults.c"
        "${ROOT}/src/platform/linux/shared/tls_ed25519.c"
        "${ROOT}/src/platform/linux/shared/tls_identity.c"
        "${ROOT}/src/platform/linux/shared/tls_identity_ed25519.c"
        "${ROOT}/src/platform/linux/shared/tls_peer_certificate.c"
        "${ROOT}/src/platform/linux/quic/quic_client_security.c"
        "${ROOT}/src/platform/linux/quic/quic_client_transport.c"
        "${ROOT}/src/platform/linux/quic/quic_connection.c"
        "${ROOT}/src/platform/linux/quic/quic_control_channel.c"
        "${ROOT}/src/platform/linux/quic/quic_datagram_backlog.c"
        "${ROOT}/src/platform/linux/quic/quic_egress.c"
        "${ROOT}/src/platform/linux/quic/quic_reliable_streams.c"
    INCLUDE_DIRS
        "include"
    PRIV_INCLUDE_DIRS
        "${ROOT}/src"
        "${NGTCP2}/lib/includes"
        "${NGTCP2_BUILD}/lib/includes"
        "${NGTCP2}/crypto/includes"
        "${PICOTLS}/include"
        "${MONOCYPHER}"
        "${MONOCYPHER}/optional"
        "${NGTCP2}/lib"
        "${NGTCP2}/crypto"
        "${PICOTLS}/lib"
        "${PICOTLS}/deps/cifra/src"
        "${PICOTLS}/deps/cifra/src/ext"
        "${PICOTLS}/deps/micro-ecc"
    PRIV_REQUIRES ${COMPONENT_REQUIREMENTS}
)

target_compile_definitions(${COMPONENT_LIB}
    PRIVATE
        CAN_HUB_VERSION="${CAN_HUB_VERSION}"
        NGTCP2_STATICLIB
        TXN_RING_BYTES=${CONFIG_CAN_HUB_TRANSACTION_WINDOW}
        QUIC_CLIENT_DATAGRAM_SLOTS=${CONFIG_CAN_HUB_DATAGRAM_SLOTS}
        QUIC_RELIABLE_TX_BUFFER_SIZE=${CONFIG_CAN_HUB_STREAM_BUFFER}
        QUIC_RELIABLE_RX_BUFFER_SIZE=${CONFIG_CAN_HUB_STREAM_BUFFER}
        BUILDING_NGTCP2
        PTLS_MINICRYPTO_CHACHA20_POLY1305
        HAVE_ARPA_INET_H
        HAVE_NETINET_IN_H
        HAVE_UNISTD_H
)
set_source_files_properties(${THIRD_PARTY_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
