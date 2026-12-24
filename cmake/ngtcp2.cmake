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
include(${CMAKE_CURRENT_LIST_DIR}/ngtcp2_source.cmake)
FetchContent_MakeAvailable(ngtcp2)

include(${CMAKE_CURRENT_LIST_DIR}/ngtcp2_picotls_minicrypto.cmake)
