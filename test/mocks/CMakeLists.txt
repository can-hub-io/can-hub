add_library(port_mocks STATIC
    transport_port_mock.c
    can_port_mock.c
    hub_transport_port_mock.c
    identity_store_mock.c
    authorization_mock.c
    broker_driver.c
    socketcand_server_port_mock.c
    hub_transport_events_recorder.c
)

target_include_directories(port_mocks PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${ROOT_SRC_DIR}
)
target_compile_options(port_mocks PRIVATE ${CAN_HUB_TEST_WARNINGS})
