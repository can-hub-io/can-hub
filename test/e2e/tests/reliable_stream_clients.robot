*** Settings ***
Documentation     A reliable channel loses nothing when the client reaches the hub
...               over a stream (unix, tcp or tls) and the link to the agent is
...               slower than the writer. The hub leaves the frames it cannot
...               relay on the client's socket until the agent's stream has room;
...               it used to drop them without telling anyone.
Library           BenchKeywords
Variables         bench_variables.py
Suite Setup       Setup Bench ${BENCH} With The Python Package On ${LOCAL_SERVER}
Suite Teardown    Teardown Bench    ${BENCH}
Test Teardown     Reset Bench    ${BENCH}
Test Template     Every Frame Written To A Slow Agent Reaches The Bus

*** Variables ***
${WRITER}        /work/test/e2e/scripts/reliable_write.py
${COUNT}         6000
${AGENT_RATE}    1mbit

*** Test Cases ***
Unix Client Loses Nothing    unix
TCP Client Loses Nothing     tcp
TLS Client Loses Nothing     tls

*** Keywords ***
Every Frame Written To A Slow Agent Reaches The Bus
    [Arguments]    ${scheme}
    Create VCAN On ${WAN_SERVER}    vcan0
    ${hub_cfg}=    Hub Configuration
    ${hub}=    Start CAN HUB On ${LOCAL_SERVER} With ${hub_cfg}
    ${agent_cfg}=    Agent Configuration    quic://local:7227    edge    vcan0
    ${agent}=    Start CAN Agent On ${WAN_SERVER} With ${agent_cfg}
    Wait Until Agent ${agent} Registered On ${hub}    12
    Run CLI On Hub ${hub}    acl    add    *    */*    rw
    ${urls}=    Create Dictionary    unix=unix://${hub.unix_socket}    tcp=tcp://127.0.0.1:7228    tls=tls://127.0.0.1:7227
    Limit Egress On ${LOCAL_SERVER} To ${AGENT_RATE}
    ${capture}=    Start Candump On ${WAN_SERVER}    vcan0

    ${writer}=    Start Python ${WRITER} On ${LOCAL_SERVER}    ${urls}[${scheme}]    edge/vcan0    123    ${COUNT}
    Wait Until Frames Captured By ${capture} Reaches ${COUNT}    timeout=30
    ${result}=    Sequence Integrity Of ${capture} Over ${COUNT} Frames

    Should Be True    ${result}[in_order]
    Should Be True    ${result}[complete]
