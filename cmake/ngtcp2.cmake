# ngtcp2, pinned, with its picotls crypto backend retargeted to minicrypto.
# Shared by the main build and the unit-test project.
set(ENABLE_GNUTLS OFF CACHE BOOL "" FORCE)
# The crypto backend is built from ngtcp2's sources by
# cmake/ngtcp2_picotls_minicrypto.cmake, so ngtcp2 itself needs no TLS stack
# and its configure-time OpenSSL probe is skipped.
set(ENABLE_OPENSSL OFF CACHE BOOL "" FORCE)
set(ENABLE_PICOTLS OFF CACHE BOOL "" FORCE)
set(ENABLE_SHARED_LIB OFF CACHE BOOL "" FORCE)
set(ENABLE_STATIC_LIB ON CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
FetchContent_Declare(ngtcp2
    GIT_REPOSITORY https://github.com/ngtcp2/ngtcp2.git
    GIT_TAG 454390edaf6c954a101aa77961a939dd9e338ad2 # v1.23.0
)
FetchContent_MakeAvailable(ngtcp2)

include(${CMAKE_CURRENT_LIST_DIR}/ngtcp2_picotls_minicrypto.cmake)
