*** Settings ***
Documentation     Transactions one right after another, each from a new client. The
...               agent is on QUIC behind a link that loses packets, so its reliable
...               stream of the previous transaction is often still closing when the
...               next one starts. The steps handed over meanwhile must wait for the
...               new stream: a transaction whose steps are lost on the way aborts as
...               starved. Whatever the client's transport, all of them complete.
Library           BenchKeywords
Variables         bench_variables.py
Suite Setup       Setup Bench ${BENCH} With The Python Package On ${LOCAL_SERVER}
Suite Teardown    Teardown Bench    ${BENCH}
Test Teardown     Reset Bench And Link
Test Template     Transactions Back To Back All Complete

*** Variables ***
${REPEAT}         /work/test/e2e/scripts/txn_repeat.py
${ECU}            /work/test/e2e/scripts/ecu_sim.py
${LOSS_PERCENT}   20
${COUNT}          60

*** Test Cases ***    URL
Over A Unix Client    unix
Over A TCP Client     tcp://127.0.0.1:7228
Over A TLS Client     tls://127.0.0.1:7227
Over A QUIC Client    quic://127.0.0.1:7227

*** Keywords ***
Transactions Back To Back All Complete
    [Arguments]    ${url}
    ${hub}=    Start CAN HUB Open To Writers On ${LOCAL_SERVER}
    ${client_state}=    Fresh State Directory For client
    Start CAN Agent truck42 On ${LAN_SERVER} Exporting vcan0 Into ${hub}
    ${ecu}=    Start Python ${ECU} On ${LAN_SERVER}    vcan0    uds
    Log Of ${ecu} Should Contain ready
    ${url}=    Set Variable If    "${url}" == "unix"    unix://${hub.unix_socket}    ${url}
    Set Link Loss On ${LAN_SERVER} To ${LOSS_PERCENT} Keeping Its Latency

    ${result}=    Run Python ${REPEAT} On ${LOCAL_SERVER}    ${url}    truck42/vcan0    ${COUNT}    --state-dir    ${client_state}

    Should Be True    ${result.ok}    ${result.stdout}${result.stderr}
    Should Contain    ${result.stdout}    completed ${COUNT} of ${COUNT}

Reset Bench And Link
    Restore Link Latency On ${LAN_SERVER}
    Reset Bench    ${BENCH}
