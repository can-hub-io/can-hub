"""Reads data from isotp_ecu.py with one ISO-TP transaction step.

usage: isotp_read.py <url> <channel> --length N [--state-dir D]

Sends ReadDataByIdentifier (22 N), which the ECU answers with N bytes.

Prints "done steps=N frame=HEX", the start of the answer (exit 0), or
"aborted reason=R step=S" (exit 2).
"""

import argparse
import sys

import can

from canhub import IsotpLink, Match, Response, TransactionAborted

REQUEST_ID = 0x7E0
RESPONSE_ID = 0x7E8
READ_DATA = 0x22
POSITIVE_READ = 0x62
PADDING = 0xCC
TIMEOUT_S = 0.5
EXIT_ABORTED = 2


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("url")
    parser.add_argument("channel")
    parser.add_argument("--length", type=int, required=True)
    parser.add_argument("--state-dir")
    arguments = parser.parse_args()

    bus = can.Bus(interface="canhub", channel=arguments.channel, url=arguments.url, state_dir=arguments.state_dir, reliable=True)
    try:
        result = read(bus, arguments.length)
    except TransactionAborted as aborted:
        print(f"aborted reason={aborted.result.reason} step={aborted.result.failing_step}", flush=True)
        sys.exit(EXIT_ABORTED)
    finally:
        bus.shutdown()

    print(f"done steps={result.completed_steps} frame={result.frame.data.hex()}", flush=True)


def read(bus, length):
    link = IsotpLink(REQUEST_ID, RESPONSE_ID, padding=PADDING)
    positive = Response(Match(RESPONSE_ID, data={0: POSITIVE_READ}), timeout=TIMEOUT_S)
    with bus.transaction() as transaction:
        transaction.send_message(link, bytes([READ_DATA, length]), positive)
    return transaction.result


main()
