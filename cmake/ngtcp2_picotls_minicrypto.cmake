# Links the retargeted backend as the ngtcp2 crypto library of the main build.
include(${CMAKE_CURRENT_LIST_DIR}/ngtcp2_picotls_backend.cmake)

add_library(ngtcp2_crypto_picotls_minicrypto STATIC
    "${CAN_HUB_NGTCP2_BACKEND}"
    "${ngtcp2_SOURCE_DIR}/crypto/shared.c"
)
target_compile_definitions(ngtcp2_crypto_picotls_minicrypto
    PRIVATE BUILDING_NGTCP2 PTLS_MINICRYPTO_CHACHA20_POLY1305
    PUBLIC NGTCP2_STATICLIB
)
target_include_directories(ngtcp2_crypto_picotls_minicrypto PUBLIC
    "${ngtcp2_SOURCE_DIR}/lib/includes"
    "${ngtcp2_BINARY_DIR}/lib/includes"
    "${ngtcp2_SOURCE_DIR}/lib"
    "${ngtcp2_SOURCE_DIR}/crypto/includes"
    "${ngtcp2_SOURCE_DIR}/crypto"
    "${CAN_HUB_ROOT_DIR}/src"
)
target_link_libraries(ngtcp2_crypto_picotls_minicrypto PUBLIC picotls)
