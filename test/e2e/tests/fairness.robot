*** Settings ***
Documentation     Per-channel TX fairness (#59). One agent exports a quiet and a
...               noisy bus; one client (socketcand bridge) holds both on a single
...               hub peer over a rate-limited link. The noisy bus floods and
...               saturates the shared pipe; the quiet bus must still get through.
...               Without the fix the quiet bus loses ~70%% of its frames; with it,
...               the hub drops none of them and charges the drops to the noisy
...               channel. The rate limit itself still drops packets of the lossy
...               datagram plane (#70), and those carry frames of either bus, so
...               end to end the quiet bus is held to a floor, not to every frame.
...
...               Between peers (#309): agents that never stop writing must not keep
...               the hub from serving a quiet one.
Library           BenchKeywords
Variables         bench_variables.py
Suite Setup       Setup Bench    ${BENCH}
Suite Teardown    Teardown Bench    ${BENCH}
Test Teardown     Reset Bench    ${BENCH}

*** Variables ***
${QUIET_FRAMES}    ${60}
${QUIET_FLOOR}     ${54}

*** Test Cases ***
Quiet Channel Survives A Noisy Neighbour On The Same Peer
    Create VCAN On ${LOCAL_SERVER}    quiet
    Create VCAN On ${LOCAL_SERVER}    noisy
    ${hub_cfg}=    Hub Configuration
    ${hub}=    Start CAN HUB On ${LOCAL_SERVER} With ${hub_cfg}
    ${agent_cfg}=    Agent Configuration    quic://127.0.0.1:7227    truck42    quiet    noisy
    ${agent}=    Start CAN Agent On ${LOCAL_SERVER} With ${agent_cfg}
    Wait Until Agent ${agent} Registered On ${hub}    8
    Limit Egress On ${LOCAL_SERVER} To 3mbit
    ${bridge_cfg}=    Client Configuration    socketcand    connect=quic://local:7227    extra=--no-beacon
    ${bridge}=    Start CAN Client On ${LAN_SERVER} With ${bridge_cfg}
    ${channels}=    Create List    truck42/quiet    truck42/noisy
    ${consumer}=    Start Draining ${channels} On ${LAN_SERVER}    seconds=12
    Wait Until 2 Channels Open On ${hub}    12

    Flood noisy On ${LOCAL_SERVER}
    Send ${QUIET_FRAMES} Frames On ${LOCAL_SERVER} quiet
    ${drops}=    Channel Drops On ${hub}
    ${counts}=    Drain Result Of ${consumer}
    Log    quiet delivered: ${counts}[truck42/quiet]/${QUIET_FRAMES}, channel drops: ${drops}    console=True

    Should Be Equal As Integers    ${drops}[quiet]    0
    Should Be True    ${drops}[noisy] > 0
    Should Be True    ${counts}[truck42/quiet] >= ${QUIET_FLOOR}

A Quiet Agent Is Served While Others Never Stop Writing
    Create VCAN On ${LOCAL_SERVER}    quiet
    Create VCAN On ${LOCAL_SERVER}    mirror
    ${hub_cfg}=    Benchmark Hub Configuration
    ${hub}=    Start CAN HUB On ${LOCAL_SERVER} With ${hub_cfg}
    ${agent_cfg}=    Agent Configuration    tls://127.0.0.1:7227    truck42    quiet
    ${agent}=    Start CAN Agent On ${LOCAL_SERVER} With ${agent_cfg}
    Wait Until Agent ${agent} Registered On ${hub}    8
    ${client_cfg}=    Client Configuration    attach    truck42/quiet    mirror    connect=tls://127.0.0.1:7227
    Start CAN Client On ${LOCAL_SERVER} With ${client_cfg}
    Wait Until 1 Channels Open On ${hub}    12
    ${capture}=    Start Candump On ${LOCAL_SERVER}    mirror
    Start 3 Flooding Agents On ${LOCAL_SERVER}

    ${sent}=    Stream Timestamped Frames On ${LOCAL_SERVER} quiet    can_id=7AA    gap=0.01    duration=${3}
    Wait Until Capture ${capture} Settles    can_id=7AA

    ${ages}=    Frame Age Stats Of ${capture} For 7AA
    Log    quiet agent: ${ages}[count]/${sent} frames, p95=${ages}[p95_ms]ms    console=True
    Should Be Equal As Integers    ${ages}[count]    ${sent}
    Should Be True    ${ages}[p95_ms] < 50
