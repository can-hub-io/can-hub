"""Run one-request transactions back to back, each from a client of its own.

usage: txn_repeat.py <url> <channel> <count> [--state-dir PATH]

Every client opens the bus, runs one [02 36 n] request to 0x7E0 answered by
[.. 76 n] on 0x7E8 (ecu_sim.py uds) and leaves, so the hub closes the agent's
reliable channel and the next client makes it open again at once.
Prints "completed N of N" (exit 0), or stops at the first transaction that
aborts with "transaction I aborted reason=R completed=C" (exit 2).
"""

import argparse
import sys

import can

from canhub import Match, Response, TransactionAborted

REQUEST_ID = 0x7E0
RESPONSE_ID = 0x7E8
SERVICE = 0x36
POSITIVE_SERVICE = 0x76
BYTE_MASK = 0xFF
RESPONSE_TIMEOUT_S = 1.0
EXIT_ABORTED = 2


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("url")
    parser.add_argument("channel")
    parser.add_argument("count", type=int)
    parser.add_argument("--state-dir")
    arguments = parser.parse_args()

    for index in range(arguments.count):
        try:
            run_request(arguments, index & BYTE_MASK)
        except TransactionAborted as aborted:
            report = aborted.result
            print(
                f"transaction {index + 1} aborted reason={report.reason} completed={report.completed_steps}",
                flush=True,
            )
            sys.exit(EXIT_ABORTED)
    print(f"completed {arguments.count} of {arguments.count}", flush=True)


def run_request(arguments, counter):
    answer = Response(Match(RESPONSE_ID, data={1: POSITIVE_SERVICE, 2: counter}), timeout=RESPONSE_TIMEOUT_S)
    bus = can.Bus(
        interface="canhub",
        channel=arguments.channel,
        url=arguments.url,
        state_dir=arguments.state_dir,
        reliable=True,
    )
    try:
        with bus.transaction() as transaction:
            transaction.send(REQUEST_ID, bytes([0x02, SERVICE, counter]), answer)
    finally:
        bus.shutdown()


main()
