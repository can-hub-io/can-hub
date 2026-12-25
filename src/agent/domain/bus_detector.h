#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "agent/domain/bus_coupler.h"

#define BUS_LINE_NONE              0xFF
#define BUS_DETECTOR_LISTEN_MS     2500
#define BUS_DETECTOR_ENOUGH_FRAMES 3
#define BUS_DETECTOR_ENOUGH_ERRORS 5

typedef enum tbus_detection_e {
    kBUS_DETECTION_SEARCHING = 0,
    kBUS_DETECTION_FOUND,
    kBUS_DETECTION_SILENT,
    kBUS_DETECTION_UNREADABLE,
    kBUS_DETECTION_NOT_CAN,
    kBUS_DETECTION_DANGEROUS_VOLTAGE,
    kBUS_DETECTION_NOTHING_CONNECTED,
    kBUS_DETECTION_MAX,
} TBUS_DETECTION;

/*
 * Voltages share one arbitrary reference: the board floats, so only their
 * differences mean something. A line left in the air reads the middle of the
 * others, so its voltage alone cannot tell it from a connected one. A line is
 * driven when that was proven: with one ground line connected, it holds its
 * voltage against a push. Without any ground, no line can be proven.
 */
typedef struct {
    int32_t millivolts;
    bool is_driven;
} BusLineReading;

typedef struct {
    BusLineReading high[BUS_HIGH_LINES_MAX];
    BusLineReading low[BUS_LOW_LINES_MAX];
    BusLineReading ground[BUS_GROUND_LINES_MAX];
} BusReading;

/* data_bitrate is 0 on a bus where no CAN FD frame was heard. */
typedef struct {
    TBUS_COUPLER coupler;
    uint8_t high_line;
    uint8_t low_line;
    uint8_t ground_line;
    uint32_t bitrate;
    uint32_t data_bitrate;
} BusWiring;

typedef struct {
    uint32_t frames;
    uint32_t fd_frames;
    uint32_t errors;
} BusListening;

typedef enum tbus_search_e {
    kBUS_SEARCH_REMEMBERED = 0,
    kBUS_SEARCH_WITH_GROUND,
    kBUS_SEARCH_WITHOUT_GROUND,
    kBUS_SEARCH_MAX,
} TBUS_SEARCH;

/*
 * Finds which lines carry CAN and at what bitrate, without ever transmitting.
 * The caller measures with every switch open and asks what to try; it connects
 * those lines, listens in silence up to BUS_DETECTOR_LISTEN_MS, or until there
 * are enough frames or errors, opens the switches and tells what it heard:
 *
 *     while (BusDetector_Next(&detector, &reading, &wiring)) {
 *         ... BusDetector_Heard(&detector, &listening); ... measure again ...
 *     }
 *
 * With nothing proven to be connected it listens on every pair just the same:
 * they may be two bare wires without ground, and listening harms nobody.
 *
 * Only valid frames make a bus found: idle RS485 has the voltages of CAN.
 */
typedef struct {
    const BusCoupler *coupler;
    BusWiring remembered;
    BusWiring trying;
    BusWiring result;
    BusWiring noisy_bus;
    uint32_t noisy_frames;
    BusListening heard;
    bool has_driven_lines;
    TBUS_DETECTION outcome;
    TBUS_SEARCH search;
    uint8_t pair_index;
    uint8_t bitrate_index;
    uint8_t windows;
} BusDetector;

void BusDetector_Start(BusDetector *self, TBUS_COUPLER coupler, const BusWiring *remembered);
bool BusDetector_Next(BusDetector *self, const BusReading *reading, BusWiring *wiring);
void BusDetector_Heard(BusDetector *self, const BusListening *listening);
TBUS_DETECTION BusDetector_Outcome(const BusDetector *self, BusWiring *wiring);
