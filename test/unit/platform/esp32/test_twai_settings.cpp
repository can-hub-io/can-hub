#include <cest>

extern "C" {
#include "platform/esp32/twai_settings.h"
}

#include <string>

static InterfaceSettings current;
static InterfaceSettings requested;
static InterfaceSettings merged;
static char detail[IFCONFIG_DETAIL_SIZE];

static bool mergeOnClassicChip();
static bool mergeOnFdChip();

describe("TWAI settings", []() {
    beforeEach([]() {
        current = {};
        current.fields = INTERFACE_FIELD_BITRATE | INTERFACE_FIELD_LINK;
        current.bitrate = 500000;
        current.link_up = true;
        requested = {};
        merged = {};
        detail[0] = '\0';
    });

    it("changes only what the request names", []() {
        requested.fields = INTERFACE_FIELD_BITRATE;
        requested.bitrate = 250000;

        bool accepted = mergeOnClassicChip();

        expect(accepted).toBeTruthy();
        expect(merged.bitrate).toBe(250000u);
        expect(merged.link_up).toBeTruthy();
    });

    it("changes only the control modes the mask names", []() {
        current.ctrlmode_flags = INTERFACE_CTRLMODE_ONE_SHOT;
        requested.fields = INTERFACE_FIELD_CTRLMODE;
        requested.ctrlmode_mask = INTERFACE_CTRLMODE_LISTEN_ONLY;
        requested.ctrlmode_flags = INTERFACE_CTRLMODE_LISTEN_ONLY;

        mergeOnClassicChip();

        expect(TwaiSettings_HasMode(&merged, INTERFACE_CTRLMODE_LISTEN_ONLY)).toBeTruthy();
        expect(TwaiSettings_HasMode(&merged, INTERFACE_CTRLMODE_ONE_SHOT)).toBeTruthy();
    });

    it("refuses CAN FD on a chip without it", []() {
        requested.fields = INTERFACE_FIELD_DATA_BITRATE;
        requested.data_bitrate = 2000000;

        bool accepted = mergeOnClassicChip();

        expect(accepted).toBeFalsy();
        expect(std::string(detail)).toBe("this chip has no CAN FD");
    });

    it("refuses CAN FD without a data bitrate", []() {
        requested.fields = INTERFACE_FIELD_CTRLMODE;
        requested.ctrlmode_mask = INTERFACE_CTRLMODE_FD;
        requested.ctrlmode_flags = INTERFACE_CTRLMODE_FD;

        bool accepted = mergeOnFdChip();

        expect(accepted).toBeFalsy();
        expect(std::string(detail)).toBe("CAN FD needs a data bitrate");
    });

    it("refuses a bitrate of zero", []() {
        requested.fields = INTERFACE_FIELD_BITRATE;

        bool accepted = mergeOnClassicChip();

        expect(accepted).toBeFalsy();
        expect(std::string(detail)).toBe("a bus needs a bitrate");
    });

    it("refuses the settings the driver does not have, saying which", []() {
        requested.fields = INTERFACE_FIELD_TERMINATION;

        bool accepted = mergeOnFdChip();

        expect(accepted).toBeFalsy();
        expect(std::string(detail)).toBe("no switchable termination");
    });
});

static bool mergeOnClassicChip()
{
    return TwaiSettings_Merge(&current, &requested, false, &merged, detail);
}

static bool mergeOnFdChip()
{
    return TwaiSettings_Merge(&current, &requested, true, &merged, detail);
}
