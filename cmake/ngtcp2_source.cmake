# The pinned ngtcp2, declared once for every build that fetches it.
set(CAN_HUB_NGTCP2_VERSION 1.23.0)
FetchContent_Declare(ngtcp2
    GIT_REPOSITORY https://github.com/ngtcp2/ngtcp2.git
    GIT_TAG 454390edaf6c954a101aa77961a939dd9e338ad2 # v1.23.0
)
