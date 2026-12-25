#pragma once

#include <stdint.h>

#define BUS_HIGH_LINES_MAX   3
#define BUS_LOW_LINES_MAX    3
#define BUS_GROUND_LINES_MAX 4
#define BUS_PAIRS_MAX        6
#define BUS_PIN_NOT_WIRED    0

typedef enum tbus_coupler_e {
    kBUS_COUPLER_RJ45 = 0,
    kBUS_COUPLER_OBD2,
    kBUS_COUPLER_DB9,
    kBUS_COUPLER_WIRES,
    kBUS_COUPLER_MAX,
} TBUS_COUPLER;

typedef struct {
    uint8_t high_line;
    uint8_t low_line;
} BusPair;

/*
 * How a coupler wires the pins of its connector to the lines the board can
 * switch to CAN_H, CAN_L and ground. A pin may reach several lines: RJ45 pin 2
 * is CAN_L for CANopen and ground for some batteries. Two lines of one pin must
 * never be connected at once: they would short the bus. Pairs and grounds are
 * in the order they are tried.
 */
typedef struct {
    uint8_t high_pins[BUS_HIGH_LINES_MAX];
    uint8_t low_pins[BUS_LOW_LINES_MAX];
    uint8_t ground_pins[BUS_GROUND_LINES_MAX];
    BusPair pairs[BUS_PAIRS_MAX];
    uint8_t pair_count;
} BusCoupler;

const BusCoupler *BusCoupler_Get(TBUS_COUPLER kind);
