# Fetches the pinned picotls sources, cifra and micro-ecc submodules included,
# into a tree every build shares. Expects CAN_HUB_ROOT_DIR.

set(CAN_HUB_PICOTLS_COMMIT f07f1c8c68b237f1468bc1f1fe1b68aba3ff23b4)
set(CAN_HUB_PICOTLS_PREFIX "${CAN_HUB_ROOT_DIR}/build/picotls-src")

if(NOT EXISTS "${CAN_HUB_PICOTLS_PREFIX}/.git")
    execute_process(
        COMMAND git clone --recurse-submodules https://github.com/h2o/picotls.git "${CAN_HUB_PICOTLS_PREFIX}"
        RESULT_VARIABLE _picotls_clone
    )
    if(NOT _picotls_clone EQUAL 0)
        message(FATAL_ERROR "could not clone picotls")
    endif()
endif()

execute_process(
    COMMAND git -C "${CAN_HUB_PICOTLS_PREFIX}" rev-parse HEAD
    OUTPUT_VARIABLE _picotls_current
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(NOT _picotls_current STREQUAL CAN_HUB_PICOTLS_COMMIT)
    # One execute_process per command: several COMMANDs in one call are a
    # pipeline, so they run concurrently and fight over .git/index.lock, and
    # RESULT_VARIABLE would only carry the last child's status.
    execute_process(
        COMMAND git -C "${CAN_HUB_PICOTLS_PREFIX}" checkout --quiet ${CAN_HUB_PICOTLS_COMMIT}
        RESULT_VARIABLE _picotls_checkout
    )
    if(NOT _picotls_checkout EQUAL 0)
        message(FATAL_ERROR "could not check out picotls ${CAN_HUB_PICOTLS_COMMIT}")
    endif()
endif()

if(NOT EXISTS "${CAN_HUB_PICOTLS_PREFIX}/deps/cifra/src" OR NOT _picotls_current STREQUAL CAN_HUB_PICOTLS_COMMIT)
    execute_process(
        COMMAND git -C "${CAN_HUB_PICOTLS_PREFIX}" submodule update --init --recursive
        RESULT_VARIABLE _picotls_submodules
    )
    if(NOT _picotls_submodules EQUAL 0)
        message(FATAL_ERROR "could not update the picotls submodules")
    endif()
endif()
