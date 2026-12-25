#include "agent/domain/bus_detector.h"

#include <stddef.h>
#include <string.h>

#define RECESSIVE_MIN_MILLIVOLTS       1500
#define RECESSIVE_MAX_MILLIVOLTS       3500
#define PAIR_DIFFERENCE_MAX_MILLIVOLTS 2000
#define DANGEROUS_MILLIVOLTS           18000
#define SLOW_BUS_WINDOWS_MAX           4

typedef struct {
    uint32_t bitrate;
    uint32_t data_bitrate;
} BusBitrate;

typedef struct {
    int32_t lowest;
    int32_t highest;
} BusSpread;

/* A controller listening for CAN FD hears classic frames too, so the classic rates come with a data rate. */
static const BusBitrate bitrates[] = {
    {500000, 2000000},
    {250000, 2000000},
    {125000, 500000},
    {1000000, 4000000},
    {500000, 4000000},
    {500000, 1000000},
    {1000000, 2000000},
    {250000, 1000000},
    {100000, 0},
    {50000, 0},
    {83333, 0},
    {800000, 0},
};

#define BITRATE_COUNT ((uint8_t)(sizeof(bitrates) / sizeof(bitrates[0])))

static bool startWithRemembered(BusDetector *self);
static bool matchesBitrate(const BusWiring *wiring, const BusBitrate *bitrate);
static bool findNextCandidate(BusDetector *self, const BusReading *reading);
static bool isCandidate(const BusDetector *self, const BusReading *reading, uint8_t *ground_line);
static bool isUnplugged(const BusDetector *self, const BusReading *reading);
static bool hasDrivenLines(const BusReading *reading);
static bool isAnyDriven(const BusLineReading *lines, uint8_t count);
static bool isPairPlausible(const BusDetector *self, const BusReading *reading, const BusPair *pair);
static uint8_t findGround(const BusDetector *self, const BusReading *reading, const BusPair *pair);
static bool hasGroundToMeasure(const BusDetector *self, const BusReading *reading, const BusPair *pair);
static bool isUsableGround(
    const BusDetector *self,
    const BusReading *reading,
    const BusPair *pair,
    uint8_t ground_line
);
static bool isRecessive(int32_t millivolts);
static bool isDangerous(const BusReading *reading);
static BusSpread measureSpread(const BusReading *reading);
static void widenSpread(BusSpread *spread, const BusLineReading *lines, uint8_t count);
static void fillTrying(BusDetector *self, uint8_t ground_line);
static void nextBitrate(BusDetector *self);
static void keepNoisyBus(BusDetector *self);
static void nextPair(BusDetector *self);
static void forgetHeard(BusDetector *self);
static void finishSearch(BusDetector *self, const BusReading *reading);
static bool isFound(const BusListening *heard);
static bool isSlowBus(const BusDetector *self);
static void keepResult(BusDetector *self, TBUS_DETECTION outcome);
static uint8_t evidenceOf(TBUS_DETECTION outcome);

/* ---------- public ---------- */

void BusDetector_Start(BusDetector *self, TBUS_COUPLER coupler, const BusWiring *remembered)
{
    memset(self, 0, sizeof(*self));
    self->coupler = BusCoupler_Get(coupler);
    self->trying.coupler = coupler;
    self->result.coupler = coupler;
    self->result.high_line = BUS_LINE_NONE;
    self->result.low_line = BUS_LINE_NONE;
    self->result.ground_line = BUS_LINE_NONE;

    if (self->coupler == NULL) {
        self->outcome = kBUS_DETECTION_NOTHING_CONNECTED;
        return;
    }
    if (remembered != NULL && remembered->coupler == coupler) {
        self->remembered = *remembered;
        if (startWithRemembered(self)) {
            return;
        }
    }

    self->search = kBUS_SEARCH_WITH_GROUND;
}

bool BusDetector_Next(BusDetector *self, const BusReading *reading, BusWiring *wiring)
{
    if (self->outcome == kBUS_DETECTION_FOUND || self->coupler == NULL) {
        return false;
    }
    if (isUnplugged(self, reading)) {
        self->outcome = kBUS_DETECTION_NOTHING_CONNECTED;
        self->search = kBUS_SEARCH_MAX;
        return false;
    }

    self->has_driven_lines = hasDrivenLines(reading);
    if (!findNextCandidate(self, reading)) {
        finishSearch(self, reading);
        return false;
    }

    *wiring = self->trying;
    return true;
}

void BusDetector_Heard(BusDetector *self, const BusListening *listening)
{
    if (self->search >= kBUS_SEARCH_MAX || self->outcome == kBUS_DETECTION_FOUND) {
        return;
    }

    self->heard.frames += listening->frames;
    self->heard.fd_frames += listening->fd_frames;
    self->heard.errors += listening->errors;
    self->windows++;

    if (isFound(&self->heard)) {
        keepResult(self, kBUS_DETECTION_FOUND);
        return;
    }
    if (isSlowBus(self)) {
        return;
    }
    if (self->heard.errors == 0) {
        keepResult(self, self->has_driven_lines ? kBUS_DETECTION_SILENT : kBUS_DETECTION_NOTHING_CONNECTED);
        nextPair(self);
        return;
    }

    keepResult(self, kBUS_DETECTION_UNREADABLE);
    keepNoisyBus(self);
    nextBitrate(self);
}

TBUS_DETECTION BusDetector_Outcome(const BusDetector *self, BusWiring *wiring)
{
    bool is_final = self->outcome == kBUS_DETECTION_FOUND || self->coupler == NULL;

    *wiring = self->result;
    if (!is_final && self->search < kBUS_SEARCH_MAX) {
        return kBUS_DETECTION_SEARCHING;
    }

    return self->outcome;
}

/* ---------- private ---------- */

static bool startWithRemembered(BusDetector *self)
{
    uint8_t i;

    for(i=0; i<self->coupler->pair_count; i++) {
        if (self->coupler->pairs[i].high_line == self->remembered.high_line &&
            self->coupler->pairs[i].low_line == self->remembered.low_line) {
            break;
        }
    }
    self->pair_index = i;

    for(i=0; i<BITRATE_COUNT; i++) {
        if (matchesBitrate(&self->remembered, &bitrates[i])) {
            break;
        }
    }
    self->bitrate_index = i;

    if (self->pair_index < self->coupler->pair_count && self->bitrate_index < BITRATE_COUNT) {
        return true;
    }

    self->pair_index = 0;
    self->bitrate_index = 0;
    return false;
}

static bool matchesBitrate(const BusWiring *wiring, const BusBitrate *bitrate)
{
    if (wiring->bitrate != bitrate->bitrate) {
        return false;
    }

    return wiring->data_bitrate == 0 || wiring->data_bitrate == bitrate->data_bitrate;
}

static bool findNextCandidate(BusDetector *self, const BusReading *reading)
{
    uint8_t ground_line;

    while (self->search < kBUS_SEARCH_MAX) {
        if (self->pair_index < self->coupler->pair_count && isCandidate(self, reading, &ground_line)) {
            fillTrying(self, ground_line);
            return true;
        }
        nextPair(self);
    }

    return false;
}

static bool isCandidate(const BusDetector *self, const BusReading *reading, uint8_t *ground_line)
{
    const BusPair *pair = &self->coupler->pairs[self->pair_index];

    if (!isPairPlausible(self, reading, pair)) {
        return false;
    }

    *ground_line = findGround(self, reading, pair);
    if (*ground_line != BUS_LINE_NONE) {
        return self->search != kBUS_SEARCH_WITHOUT_GROUND;
    }
    if (self->search == kBUS_SEARCH_WITH_GROUND) {
        return false;
    }

    return !hasGroundToMeasure(self, reading, pair) && !isDangerous(reading);
}

static bool isUnplugged(const BusDetector *self, const BusReading *reading)
{
    return self->has_driven_lines && !hasDrivenLines(reading);
}

static bool hasDrivenLines(const BusReading *reading)
{
    return isAnyDriven(reading->high, BUS_HIGH_LINES_MAX) || isAnyDriven(reading->low, BUS_LOW_LINES_MAX);
}

static bool isAnyDriven(const BusLineReading *lines, uint8_t count)
{
    for(uint8_t i=0; i<count; i++) {
        if (lines[i].is_driven) {
            return true;
        }
    }

    return false;
}

static bool isPairPlausible(const BusDetector *self, const BusReading *reading, const BusPair *pair)
{
    const BusLineReading *high = &reading->high[pair->high_line];
    const BusLineReading *low = &reading->low[pair->low_line];
    int32_t difference = high->millivolts - low->millivolts;

    if (self->has_driven_lines && (!high->is_driven || !low->is_driven)) {
        return false;
    }

    return difference <= PAIR_DIFFERENCE_MAX_MILLIVOLTS && difference >= -PAIR_DIFFERENCE_MAX_MILLIVOLTS;
}

static uint8_t findGround(const BusDetector *self, const BusReading *reading, const BusPair *pair)
{
    int32_t high = reading->high[pair->high_line].millivolts;
    int32_t low = reading->low[pair->low_line].millivolts;
    int32_t ground;

    for(uint8_t i=0; i<BUS_GROUND_LINES_MAX; i++) {
        ground = reading->ground[i].millivolts;
        if (isUsableGround(self, reading, pair, i) && isRecessive(high - ground) && isRecessive(low - ground)) {
            return i;
        }
    }

    return BUS_LINE_NONE;
}

static bool hasGroundToMeasure(const BusDetector *self, const BusReading *reading, const BusPair *pair)
{
    for(uint8_t i=0; i<BUS_GROUND_LINES_MAX; i++) {
        if (isUsableGround(self, reading, pair, i)) {
            return true;
        }
    }

    return false;
}

static bool isUsableGround(
    const BusDetector *self,
    const BusReading *reading,
    const BusPair *pair,
    uint8_t ground_line
)
{
    uint8_t pin = self->coupler->ground_pins[ground_line];

    if (pin == BUS_PIN_NOT_WIRED || !reading->ground[ground_line].is_driven) {
        return false;
    }

    return pin != self->coupler->high_pins[pair->high_line] && pin != self->coupler->low_pins[pair->low_line];
}

static bool isRecessive(int32_t millivolts)
{
    return millivolts >= RECESSIVE_MIN_MILLIVOLTS && millivolts <= RECESSIVE_MAX_MILLIVOLTS;
}

static bool isDangerous(const BusReading *reading)
{
    BusSpread spread = measureSpread(reading);

    return spread.highest - spread.lowest > DANGEROUS_MILLIVOLTS;
}

static BusSpread measureSpread(const BusReading *reading)
{
    BusSpread spread = {INT32_MAX, INT32_MIN};

    widenSpread(&spread, reading->high, BUS_HIGH_LINES_MAX);
    widenSpread(&spread, reading->low, BUS_LOW_LINES_MAX);
    widenSpread(&spread, reading->ground, BUS_GROUND_LINES_MAX);
    return spread;
}

static void widenSpread(BusSpread *spread, const BusLineReading *lines, uint8_t count)
{
    for(uint8_t i=0; i<count; i++) {
        if (lines[i].millivolts < spread->lowest) {
            spread->lowest = lines[i].millivolts;
        }
        if (lines[i].millivolts > spread->highest) {
            spread->highest = lines[i].millivolts;
        }
    }
}

static void fillTrying(BusDetector *self, uint8_t ground_line)
{
    const BusPair *pair = &self->coupler->pairs[self->pair_index];

    self->trying.high_line = pair->high_line;
    self->trying.low_line = pair->low_line;
    self->trying.ground_line = ground_line;
    self->trying.bitrate = bitrates[self->bitrate_index].bitrate;
    self->trying.data_bitrate = bitrates[self->bitrate_index].data_bitrate;
}

static void nextBitrate(BusDetector *self)
{
    forgetHeard(self);
    self->bitrate_index++;
    if (self->search != kBUS_SEARCH_REMEMBERED && self->bitrate_index < BITRATE_COUNT) {
        return;
    }
    if (self->noisy_bus.bitrate != 0) {
        self->outcome = kBUS_DETECTION_FOUND;
        self->result = self->noisy_bus;
        return;
    }

    nextPair(self);
}

/*
 * Several valid frames among errors: the bitrate is right, and either the bus is
 * bad or its FD frames use another data rate. A cleaner match may still follow.
 */
static void keepNoisyBus(BusDetector *self)
{
    if (self->heard.frames < BUS_DETECTOR_ENOUGH_FRAMES || self->heard.frames <= self->noisy_frames) {
        return;
    }

    self->noisy_frames = self->heard.frames;
    self->noisy_bus = self->trying;
    if (self->heard.fd_frames == 0) {
        self->noisy_bus.data_bitrate = 0;
    }
}

static void nextPair(BusDetector *self)
{
    forgetHeard(self);
    self->bitrate_index = 0;
    self->pair_index++;
    if (self->search == kBUS_SEARCH_REMEMBERED || self->pair_index >= self->coupler->pair_count) {
        self->pair_index = 0;
        self->search++;
    }
}

static void forgetHeard(BusDetector *self)
{
    memset(&self->heard, 0, sizeof(self->heard));
    self->windows = 0;
}

static void finishSearch(BusDetector *self, const BusReading *reading)
{
    if (self->outcome != kBUS_DETECTION_SEARCHING) {
        return;
    }

    self->outcome = isDangerous(reading) ? kBUS_DETECTION_DANGEROUS_VOLTAGE : kBUS_DETECTION_NOT_CAN;
}

static bool isFound(const BusListening *heard)
{
    return heard->frames >= BUS_DETECTOR_ENOUGH_FRAMES && heard->errors == 0;
}

static bool isSlowBus(const BusDetector *self)
{
    return self->heard.frames > 0 && self->heard.errors == 0 && self->windows < SLOW_BUS_WINDOWS_MAX;
}

/* The more a pair says, the more it counts: traffic nobody understood over silence, silence over nothing there. */
static void keepResult(BusDetector *self, TBUS_DETECTION outcome)
{
    if (evidenceOf(outcome) <= evidenceOf(self->outcome)) {
        return;
    }

    self->outcome = outcome;
    if (outcome == kBUS_DETECTION_NOTHING_CONNECTED) {
        return;
    }

    self->result = self->trying;
    if (outcome != kBUS_DETECTION_FOUND) {
        self->result.bitrate = 0;
    }
    if (outcome != kBUS_DETECTION_FOUND || self->heard.fd_frames == 0) {
        self->result.data_bitrate = 0;
    }
}

static uint8_t evidenceOf(TBUS_DETECTION outcome)
{
    switch (outcome) {
        case kBUS_DETECTION_FOUND:
            return 4;
        case kBUS_DETECTION_UNREADABLE:
            return 3;
        case kBUS_DETECTION_SILENT:
            return 2;
        case kBUS_DETECTION_NOTHING_CONNECTED:
            return 1;
        default:
            return 0;
    }
}
