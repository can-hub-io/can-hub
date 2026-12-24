*** Settings ***
Documentation     An agent sends the frames of a bus only while something needs
...               them. With nobody listening the hub receives nothing, yet its
...               interface list still counts the traffic, because the agent
...               reports it. The first client starts the flow and the last one
...               stops it.
Library           BenchKeywords
Variables         bench_variables.py
Suite Setup       Setup Bench    ${BENCH}
Suite Teardown    Teardown Bench    ${BENCH}
Test Teardown     Reset Bench    ${BENCH}

*** Variables ***
${FRAMES}         ${20}
${TWICE}          ${40}

*** Test Cases ***
A Bus Nobody Listens To Is Counted But Not Sent
    ${hub}=    Start CAN HUB With Agent truck42 On ${LOCAL_SERVER}

    Send ${FRAMES} Frames On ${LOCAL_SERVER} vcan0    gap=0.01
    Wait Until ${hub} Counts ${FRAMES} Frames On truck42/vcan0
    ${status}=    Status Of ${hub}

    Should Be Equal As Integers    ${status.received}    0

The First Client Starts The Flow And The Last One Stops It
    ${hub}=    Start CAN HUB With Agent truck42 On ${LOCAL_SERVER}
    ${client_cfg}=    Client Configuration    dump    truck42/vcan0    connect=unix://${hub.unix_socket}
    ${client}=    Start CAN Client On ${LOCAL_SERVER} With ${client_cfg}
    Wait Until 1 Channels Open On ${hub}

    Send ${FRAMES} Frames On ${LOCAL_SERVER} vcan0    gap=0.01
    Client ${client} Should Receive 123#0000000000000013
    ${dumped}=    Frames With Id 123 Dumped By ${client}    bridged=False
    Stop CAN Client ${client}
    Wait Until Open Channels On ${hub} Drop To 0
    Send ${FRAMES} Frames On ${LOCAL_SERVER} vcan0    gap=0.01
    Wait Until ${hub} Counts ${TWICE} Frames On truck42/vcan0
    ${status}=    Status Of ${hub}

    Should Be Equal As Integers    ${dumped}    ${FRAMES}
    Should Be Equal As Integers    ${status.received}    ${FRAMES}
