#include <cest>

extern "C" {
#include "fake_nvs.h"
#include "platform/esp32/nvs_bus_settings.h"
}

static InterfaceSettings loaded;

static InterfaceSettings settingsAt(uint32_t bitrate);

describe("NVS bus settings", []() {
    beforeEach([]() {
        FakeNvs_Erase();
        loaded = {};
    });

    it("has nothing for a bus that was never configured", []() {
        InterfaceSettings firmware = settingsAt(500000);

        expect(NvsBusSettings_Load("can0", &firmware, &loaded)).toBeFalsy();
    });

    it("gives back what was configured on each bus", []() {
        InterfaceSettings firmware = settingsAt(500000);
        InterfaceSettings first = settingsAt(250000);
        InterfaceSettings second = settingsAt(125000);

        NvsBusSettings_Store("can0", &firmware, &first);
        NvsBusSettings_Store("a-name-of-15-ch", &firmware, &second);

        expect(NvsBusSettings_Load("can0", &firmware, &loaded)).toBeTruthy();
        expect(loaded.bitrate).toBe(250000u);
        expect(NvsBusSettings_Load("a-name-of-15-ch", &firmware, &loaded)).toBeTruthy();
        expect(loaded.bitrate).toBe(125000u);
    });

    it("forgets it when the firmware declares the bus otherwise", []() {
        InterfaceSettings firmware = settingsAt(500000);
        InterfaceSettings rebuilt = settingsAt(1000000);
        InterfaceSettings configured = settingsAt(250000);

        NvsBusSettings_Store("can0", &firmware, &configured);

        expect(NvsBusSettings_Load("can0", &rebuilt, &loaded)).toBeFalsy();
    });

    it("says when it could not store", []() {
        InterfaceSettings firmware = settingsAt(500000);

        FakeNvs_FailWrites(true);

        expect(NvsBusSettings_Store("can0", &firmware, &firmware)).toBeFalsy();
    });
});

static InterfaceSettings settingsAt(uint32_t bitrate)
{
    InterfaceSettings settings = {};

    settings.fields = INTERFACE_FIELD_BITRATE;
    settings.bitrate = bitrate;

    return settings;
}
