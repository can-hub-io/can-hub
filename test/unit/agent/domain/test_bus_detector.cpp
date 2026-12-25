#include <cest>

#include <cstring>

extern "C" {
#include "agent/domain/bus_detector.h"
}

#define PINS_MAX             16
#define STEPS_MAX            500
#define IDLE_MILLIVOLTS      2500
#define BOARD_REFERENCE      (-4200)
#define FRAMES_PER_WINDOW    5

/* A connector with something behind it, and what a controller would hear on each pair of pins. */
typedef struct {
    int32_t millivolts[PINS_MAX];
    bool is_driven[PINS_MAX];
    uint8_t can_high_pin;
    uint8_t can_low_pin;
    uint32_t bitrate;
    uint32_t data_bitrate;
    uint32_t frames_per_window;
    uint32_t errors_per_window;
    uint8_t noise_pin;
} FakeConnector;

static FakeConnector connector;
static BusDetector detector;
static BusWiring found;
static TBUS_DETECTION outcome;
static uint32_t steps;
static uint32_t unplug_at_step;
static uint32_t shorted_steps;

static void givenWire(uint8_t pin, int32_t millivolts);
static void givenCanBus(uint8_t high_pin, uint8_t low_pin, uint8_t ground_pin, uint32_t bitrate);
static void whenDetecting(TBUS_COUPLER coupler);
static void whenDetectingWithMemory(TBUS_COUPLER coupler, const BusWiring *remembered);
static BusReading measure(const BusCoupler *coupler);
static BusLineReading measurePin(const BusCoupler *coupler, uint8_t pin);
static bool isGroundConnected(const BusCoupler *coupler);
static int32_t middleOfConnected();
static BusListening listen(const BusCoupler *coupler, const BusWiring *wiring);
static bool isShorted(const BusCoupler *coupler, const BusWiring *wiring);
static uint8_t foundHighPin();
static uint8_t foundLowPin();
static uint8_t foundGroundPin();

describe("bus_detector", []() {
    beforeEach([]() {
        memset(&connector, 0, sizeof(connector));
        unplug_at_step = STEPS_MAX;
    });

    it("finds Victron VE.Can on an RJ45", []() {
        givenCanBus(7, 8, 3, 250000);

        whenDetecting(kBUS_COUPLER_RJ45);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(7);
        expect(foundLowPin()).toBe(8);
        expect(foundGroundPin()).toBe(3);
        expect(found.bitrate).toBe(250000);
    });

    it("finds VE.Can that also carries a 12 V supply", []() {
        givenCanBus(7, 8, 3, 250000);
        givenWire(6, 12000);

        whenDetecting(kBUS_COUPLER_RJ45);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(7);
        expect(foundGroundPin()).toBe(3);
    });

    it("finds a battery with ground on pin 6", []() {
        givenCanBus(4, 5, 6, 500000);

        whenDetecting(kBUS_COUPLER_RJ45);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(4);
        expect(foundLowPin()).toBe(5);
        expect(foundGroundPin()).toBe(6);
    });

    it("finds a battery with ground on pin 2", []() {
        givenCanBus(4, 5, 2, 500000);

        whenDetecting(kBUS_COUPLER_RJ45);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(4);
        expect(foundGroundPin()).toBe(2);
    });

    it("finds CANopen on an RJ45 with its 24 V supply", []() {
        givenCanBus(1, 2, 3, 1000000);
        givenWire(8, 24000);

        whenDetecting(kBUS_COUPLER_RJ45);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(1);
        expect(foundLowPin()).toBe(2);
        expect(foundGroundPin()).toBe(3);
        expect(found.bitrate).toBe(1000000);
    });

    it("finds a battery on pins 1 and 5 with ground on 8", []() {
        givenCanBus(1, 5, 8, 500000);

        whenDetecting(kBUS_COUPLER_RJ45);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(1);
        expect(foundLowPin()).toBe(5);
        expect(foundGroundPin()).toBe(8);
    });

    it("finds the main bus of a car", []() {
        givenCanBus(6, 14, 5, 500000);

        whenDetecting(kBUS_COUPLER_OBD2);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(6);
        expect(foundLowPin()).toBe(14);
    });

    it("finds the second bus of a car when the main one is silent", []() {
        givenCanBus(3, 11, 5, 125000);
        givenWire(6, IDLE_MILLIVOLTS);
        givenWire(14, IDLE_MILLIVOLTS);

        whenDetecting(kBUS_COUPLER_OBD2);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(3);
        expect(found.bitrate).toBe(125000);
    });

    it("finds a bus on a DB9", []() {
        givenCanBus(7, 2, 3, 100000);

        whenDetecting(kBUS_COUPLER_DB9);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(7);
        expect(found.bitrate).toBe(100000);
    });

    it("finds bare wires connected the right way", []() {
        givenCanBus(1, 2, 3, 500000);

        whenDetecting(kBUS_COUPLER_WIRES);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(1);
        expect(foundLowPin()).toBe(2);
    });

    it("corrects swapped bare wires", []() {
        givenCanBus(2, 1, 3, 500000);

        whenDetecting(kBUS_COUPLER_WIRES);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(2);
        expect(foundLowPin()).toBe(1);
    });

    it("finds bare wires whatever terminal the ground is in", []() {
        givenCanBus(3, 2, 1, 500000);

        whenDetecting(kBUS_COUPLER_WIRES);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(3);
        expect(foundLowPin()).toBe(2);
        expect(foundGroundPin()).toBe(1);
    });

    it("never connects two lines of the same pin", []() {
        givenCanBus(7, 8, 3, 250000);
        givenWire(1, IDLE_MILLIVOLTS);
        givenWire(2, 0);
        givenWire(4, IDLE_MILLIVOLTS);
        givenWire(5, IDLE_MILLIVOLTS);
        givenWire(6, 0);
        connector.frames_per_window = 0;

        whenDetecting(kBUS_COUPLER_RJ45);

        expect(outcome).toBe(kBUS_DETECTION_SILENT);
        expect(shorted_steps).toBe(0);
    });

    it("finds two bare wires without ground", []() {
        givenCanBus(1, 2, BUS_PIN_NOT_WIRED, 500000);

        whenDetecting(kBUS_COUPLER_WIRES);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(found.ground_line).toBe(BUS_LINE_NONE);
    });

    it("finds an RJ45 bus whose ground is not wired", []() {
        givenCanBus(4, 5, BUS_PIN_NOT_WIRED, 500000);

        whenDetecting(kBUS_COUPLER_RJ45);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(4);
        expect(found.ground_line).toBe(BUS_LINE_NONE);
    });

    it("reports no data bitrate on a classic bus", []() {
        givenCanBus(7, 2, 3, 500000);

        whenDetecting(kBUS_COUPLER_DB9);

        expect(found.bitrate).toBe(500000);
        expect(found.data_bitrate).toBe(0);
    });

    it("finds the data bitrate of an FD bus", []() {
        givenCanBus(7, 2, 3, 500000);
        connector.data_bitrate = 4000000;

        whenDetecting(kBUS_COUPLER_DB9);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(found.bitrate).toBe(500000);
        expect(found.data_bitrate).toBe(4000000);
    });

    it("waits for a bus that sends little", []() {
        givenCanBus(7, 2, 3, 250000);
        connector.frames_per_window = 1;

        whenDetecting(kBUS_COUPLER_DB9);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(found.bitrate).toBe(250000);
    });

    it("accepts a bus with some errors when no bitrate is cleaner", []() {
        givenCanBus(7, 2, 3, 250000);
        connector.errors_per_window = 1;

        whenDetecting(kBUS_COUPLER_DB9);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(found.bitrate).toBe(250000);
    });

    it("says a silent bus looks like CAN", []() {
        givenCanBus(7, 8, 3, 250000);
        connector.frames_per_window = 0;

        whenDetecting(kBUS_COUPLER_RJ45);

        expect(outcome).toBe(kBUS_DETECTION_SILENT);
        expect(foundHighPin()).toBe(7);
        expect(foundLowPin()).toBe(8);
        expect(found.bitrate).toBe(0);
    });

    it("does not take a talking RS485 for CAN", []() {
        givenWire(4, IDLE_MILLIVOLTS + 100);
        givenWire(5, IDLE_MILLIVOLTS - 100);
        givenWire(6, 0);
        connector.noise_pin = 4;

        whenDetecting(kBUS_COUPLER_RJ45);

        expect(outcome).toBe(kBUS_DETECTION_UNREADABLE);
        expect(foundHighPin()).toBe(4);
    });

    it("finds CAN next to a talking RS485", []() {
        givenCanBus(7, 8, 3, 500000);
        givenWire(4, IDLE_MILLIVOLTS + 100);
        givenWire(5, IDLE_MILLIVOLTS - 100);
        connector.noise_pin = 4;

        whenDetecting(kBUS_COUPLER_RJ45);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(7);
    });

    it("never connects to passive PoE", []() {
        givenWire(4, 24000);
        givenWire(5, 24000);
        givenWire(7, 0);
        givenWire(8, 0);

        whenDetecting(kBUS_COUPLER_RJ45);

        expect(outcome).toBe(kBUS_DETECTION_DANGEROUS_VOLTAGE);
        expect(steps).toBe(0);
    });

    it("never connects to a battery", []() {
        givenWire(1, 48000);
        givenWire(2, 0);

        whenDetecting(kBUS_COUPLER_WIRES);

        expect(outcome).toBe(kBUS_DETECTION_DANGEROUS_VOLTAGE);
        expect(steps).toBe(0);
    });

    it("refuses fault-tolerant CAN", []() {
        givenWire(1, 100);
        givenWire(2, 4900);
        givenWire(3, 0);

        whenDetecting(kBUS_COUPLER_WIRES);

        expect(outcome).toBe(kBUS_DETECTION_NOT_CAN);
        expect(steps).toBe(0);
    });

    it("refuses a pair at the voltage of a car battery", []() {
        givenWire(1, 12000);
        givenWire(2, 12000);
        givenWire(3, 0);

        whenDetecting(kBUS_COUPLER_WIRES);

        expect(outcome).toBe(kBUS_DETECTION_NOT_CAN);
        expect(steps).toBe(0);
    });

    it("says when nothing is connected", []() {
        whenDetecting(kBUS_COUPLER_RJ45);

        expect(outcome).toBe(kBUS_DETECTION_NOTHING_CONNECTED);
        expect(found.high_line).toBe(BUS_LINE_NONE);
    });

    it("stops when the cable is unplugged halfway", []() {
        givenCanBus(7, 2, 3, 50000);
        unplug_at_step = 2;

        whenDetecting(kBUS_COUPLER_DB9);

        expect(outcome).toBe(kBUS_DETECTION_NOTHING_CONNECTED);
        expect(steps).toBe(2);
    });

    it("tries the remembered wiring first", []() {
        BusWiring remembered;

        givenCanBus(1, 2, 3, 100000);
        whenDetecting(kBUS_COUPLER_RJ45);
        remembered = found;

        whenDetectingWithMemory(kBUS_COUPLER_RJ45, &remembered);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(steps).toBe(1);
        expect(found.bitrate).toBe(100000);
    });

    it("searches again when the bus is another one", []() {
        BusWiring remembered;

        givenCanBus(1, 2, 3, 100000);
        whenDetecting(kBUS_COUPLER_RJ45);
        remembered = found;
        memset(&connector, 0, sizeof(connector));
        givenCanBus(7, 8, 3, 250000);

        whenDetectingWithMemory(kBUS_COUPLER_RJ45, &remembered);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(foundHighPin()).toBe(7);
        expect(found.bitrate).toBe(250000);
    });

    it("searches again when only the bitrate changed", []() {
        BusWiring remembered;

        givenCanBus(7, 2, 3, 100000);
        whenDetecting(kBUS_COUPLER_DB9);
        remembered = found;
        connector.bitrate = 500000;

        whenDetectingWithMemory(kBUS_COUPLER_DB9, &remembered);

        expect(outcome).toBe(kBUS_DETECTION_FOUND);
        expect(found.bitrate).toBe(500000);
    });
});

static void givenWire(uint8_t pin, int32_t millivolts)
{
    connector.millivolts[pin] = millivolts;
    connector.is_driven[pin] = true;
}

static void givenCanBus(uint8_t high_pin, uint8_t low_pin, uint8_t ground_pin, uint32_t bitrate)
{
    givenWire(high_pin, IDLE_MILLIVOLTS + 200);
    givenWire(low_pin, IDLE_MILLIVOLTS - 200);
    if (ground_pin != BUS_PIN_NOT_WIRED) {
        givenWire(ground_pin, 0);
    }
    connector.can_high_pin = high_pin;
    connector.can_low_pin = low_pin;
    connector.bitrate = bitrate;
    connector.frames_per_window = FRAMES_PER_WINDOW;
}

static void whenDetecting(TBUS_COUPLER coupler)
{
    whenDetectingWithMemory(coupler, NULL);
}

static void whenDetectingWithMemory(TBUS_COUPLER coupler, const BusWiring *remembered)
{
    const BusCoupler *wired = BusCoupler_Get(coupler);
    BusReading reading = measure(wired);
    BusListening listening;
    BusWiring wiring;

    steps = 0;
    shorted_steps = 0;
    BusDetector_Start(&detector, coupler, remembered);
    while (steps < STEPS_MAX && BusDetector_Next(&detector, &reading, &wiring)) {
        shorted_steps += isShorted(wired, &wiring) ? 1 : 0;
        listening = listen(wired, &wiring);
        BusDetector_Heard(&detector, &listening);
        steps++;
        if (steps == unplug_at_step) {
            memset(&connector, 0, sizeof(connector));
        }
        reading = measure(wired);
    }

    outcome = BusDetector_Outcome(&detector, &found);
}

static BusReading measure(const BusCoupler *coupler)
{
    BusReading reading;

    for(uint8_t i=0; i<BUS_HIGH_LINES_MAX; i++) {
        reading.high[i] = measurePin(coupler, coupler->high_pins[i]);
    }
    for(uint8_t i=0; i<BUS_LOW_LINES_MAX; i++) {
        reading.low[i] = measurePin(coupler, coupler->low_pins[i]);
    }
    for(uint8_t i=0; i<BUS_GROUND_LINES_MAX; i++) {
        reading.ground[i] = measurePin(coupler, coupler->ground_pins[i]);
    }

    return reading;
}

static BusLineReading measurePin(const BusCoupler *coupler, uint8_t pin)
{
    BusLineReading reading = {middleOfConnected() + BOARD_REFERENCE, false};

    if (pin != BUS_PIN_NOT_WIRED && connector.is_driven[pin]) {
        reading.millivolts = connector.millivolts[pin] + BOARD_REFERENCE;
        reading.is_driven = isGroundConnected(coupler);
    }

    return reading;
}

static bool isGroundConnected(const BusCoupler *coupler)
{
    uint8_t pin;

    for(uint8_t i=0; i<BUS_GROUND_LINES_MAX; i++) {
        pin = coupler->ground_pins[i];
        if (pin != BUS_PIN_NOT_WIRED && connector.is_driven[pin]) {
            return true;
        }
    }

    return false;
}

static int32_t middleOfConnected()
{
    int32_t total = 0;
    int32_t count = 0;

    for(uint8_t pin=0; pin<PINS_MAX; pin++) {
        if (connector.is_driven[pin]) {
            total += connector.millivolts[pin];
            count++;
        }
    }

    return count == 0 ? 0 : total / count;
}

static BusListening listen(const BusCoupler *coupler, const BusWiring *wiring)
{
    BusListening listening = {0, 0, 0};
    uint8_t high_pin = coupler->high_pins[wiring->high_line];
    uint8_t low_pin = coupler->low_pins[wiring->low_line];
    bool is_can_pair = high_pin == connector.can_high_pin && low_pin == connector.can_low_pin;
    bool is_swapped = high_pin == connector.can_low_pin && low_pin == connector.can_high_pin;
    bool is_right_data_rate = connector.data_bitrate == 0 || connector.data_bitrate == wiring->data_bitrate;

    if (connector.noise_pin != BUS_PIN_NOT_WIRED && high_pin == connector.noise_pin) {
        listening.errors = BUS_DETECTOR_ENOUGH_ERRORS;
        return listening;
    }
    if (connector.frames_per_window == 0 || (!is_can_pair && !is_swapped)) {
        return listening;
    }
    if (is_swapped || wiring->bitrate != connector.bitrate || !is_right_data_rate) {
        listening.errors = BUS_DETECTOR_ENOUGH_ERRORS;
        return listening;
    }

    listening.frames = connector.frames_per_window;
    listening.fd_frames = connector.data_bitrate == 0 ? 0 : connector.frames_per_window;
    listening.errors = connector.errors_per_window;
    return listening;
}

static bool isShorted(const BusCoupler *coupler, const BusWiring *wiring)
{
    uint8_t high_pin = coupler->high_pins[wiring->high_line];
    uint8_t low_pin = coupler->low_pins[wiring->low_line];
    uint8_t ground_pin = BUS_PIN_NOT_WIRED;

    if (wiring->ground_line != BUS_LINE_NONE) {
        ground_pin = coupler->ground_pins[wiring->ground_line];
    }

    return high_pin == low_pin || high_pin == ground_pin || low_pin == ground_pin;
}

static uint8_t foundHighPin()
{
    return BusCoupler_Get(found.coupler)->high_pins[found.high_line];
}

static uint8_t foundLowPin()
{
    return BusCoupler_Get(found.coupler)->low_pins[found.low_line];
}

static uint8_t foundGroundPin()
{
    return BusCoupler_Get(found.coupler)->ground_pins[found.ground_line];
}
