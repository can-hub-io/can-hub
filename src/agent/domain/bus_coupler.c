#include "agent/domain/bus_coupler.h"

#include <stddef.h>

static const BusCoupler couplers[kBUS_COUPLER_MAX] = {
    [kBUS_COUPLER_RJ45] = {
        .high_pins = {7, 4, 1},
        .low_pins = {8, 5, 2},
        .ground_pins = {3, 6, 2, 8},
        .pairs = {{1, 1}, {0, 0}, {2, 2}, {2, 1}},
        .pair_count = 4,
    },
    [kBUS_COUPLER_OBD2] = {
        .high_pins = {6, 3, 12},
        .low_pins = {14, 11, 13},
        .ground_pins = {5},
        .pairs = {{0, 0}, {1, 1}, {2, 2}},
        .pair_count = 3,
    },
    [kBUS_COUPLER_DB9] = {
        .high_pins = {7},
        .low_pins = {2},
        .ground_pins = {3, 6},
        .pairs = {{0, 0}},
        .pair_count = 1,
    },
    [kBUS_COUPLER_WIRES] = {
        .high_pins = {1, 2, 3},
        .low_pins = {2, 1, 3},
        .ground_pins = {3, 1, 2},
        .pairs = {{0, 0}, {1, 1}, {0, 2}, {2, 1}, {1, 2}, {2, 0}},
        .pair_count = 6,
    },
};

/* ---------- public ---------- */

const BusCoupler *BusCoupler_Get(TBUS_COUPLER kind)
{
    if (kind >= kBUS_COUPLER_MAX) {
        return NULL;
    }

    return &couplers[kind];
}
