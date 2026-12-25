#include <cest>

extern "C" {
#include "fake_twai.h"
#include "platform/esp32/nvs_bus_settings.h"
#include "platform/esp32/twai_adapter.h"
#include "platform/esp32/wakeup.h"
}

#define CONFIGURED_BUS 0
#define UNUSABLE_BUS 1

static const CanHubAgentBus buses[] = {
    { "can0", 4, 5, 500000, 0, true },
    { "can1", 6, 7, 500000, 0, true },
};

static void openRememberedBuses();
static InterfaceSettings firmwareSettings();
static InterfaceSettings effectiveSettings(uint8_t interface_index);

describe("TWAI adapter, buses configured before a restart", []() {
    beforeEach(openRememberedBuses);

    it("starts a bus as it was configured", []() {
        InterfaceSettings effective = effectiveSettings(CONFIGURED_BUS);

        expect(effective.bitrate).toBe(250000u);
        expect(effective.ctrlmode_flags & INTERFACE_CTRLMODE_LISTEN_ONLY).toBe(0u);
    });

    it("starts a bus as the firmware declares when the controller refuses the rest", []() {
        InterfaceSettings effective = effectiveSettings(UNUSABLE_BUS);

        expect(effective.bitrate).toBe(500000u);
        expect(effective.ctrlmode_flags).toBe(INTERFACE_CTRLMODE_LISTEN_ONLY);
    });

    it("remembers what is configured from then on", []() {
        CanPort *port = TwaiAdapter_Port();
        InterfaceSettings firmware = firmwareSettings();
        InterfaceSettings requested = {};
        InterfaceSettings remembered = {};
        char detail[IFCONFIG_DETAIL_SIZE];
        requested.fields = INTERFACE_FIELD_BITRATE;
        requested.bitrate = 125000;

        port->configure(port->context, UNUSABLE_BUS, &requested, detail);
        NvsBusSettings_Load("can1", &firmware, &remembered);

        expect(remembered.bitrate).toBe(125000u);
        expect(remembered.ctrlmode_flags).toBe(INTERFACE_CTRLMODE_LISTEN_ONLY);
    });
});

extern "C" void Wakeup_Signal(void)
{
}

static void openRememberedBuses()
{
    static bool opened = false;
    InterfaceSettings firmware = firmwareSettings();
    InterfaceSettings configured = firmware;

    if (opened) {
        return;
    }

    configured.ctrlmode_flags = 0;
    configured.bitrate = 250000;
    NvsBusSettings_Store("can0", &firmware, &configured);
    configured.bitrate = FAKE_TWAI_REFUSED_BITRATE;
    NvsBusSettings_Store("can1", &firmware, &configured);
    opened = TwaiAdapter_Open(buses, 2);
}

static InterfaceSettings firmwareSettings()
{
    InterfaceSettings settings = {};

    settings.fields = INTERFACE_FIELD_BITRATE | INTERFACE_FIELD_CTRLMODE | INTERFACE_FIELD_RESTART_MS | INTERFACE_FIELD_LINK;
    settings.bitrate = 500000;
    settings.ctrlmode_mask = INTERFACE_CTRLMODES_KNOWN;
    settings.ctrlmode_flags = INTERFACE_CTRLMODE_LISTEN_ONLY;
    settings.restart_ms = 100;
    settings.link_up = true;

    return settings;
}

static InterfaceSettings effectiveSettings(uint8_t interface_index)
{
    CanPort *port = TwaiAdapter_Port();
    InterfaceSettings effective = {};

    port->query(port->context, interface_index, &effective);

    return effective;
}
