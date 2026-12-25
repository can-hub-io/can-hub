#include <cest>

extern "C" {
#include "fake_nvs.h"
#include "platform/esp32/nvs_pin_store.h"
#include "platform/linux/shared/pin_store.h"
}

#include <string>

static const std::string hub(64, 'a');
static const std::string other_hub(64, 'b');
static char pinned[PIN_STORE_FINGERPRINT_HEX_SIZE];

static bool pin(const std::string &fingerprint);
static bool lookup(const char *address);

describe("NVS pin store", []() {
    beforeEach([]() {
        FakeNvs_Erase();
        pinned[0] = '\0';
    });

    it("trusts no hub at first", []() {
        expect(PinStore_IsEmpty(NVS_PIN_STORE_PATH)).toBeTruthy();
        expect(lookup("hub")).toBeFalsy();
    });

    it("finds the pinned hub under any address", []() {
        pin(hub);

        expect(lookup("another-address")).toBeTruthy();
        expect(std::string(pinned)).toBe(hub);
        expect(PinStore_IsEmpty(NVS_PIN_STORE_PATH)).toBeFalsy();
    });

    it("knows the pinned hub from another one", []() {
        pin(hub);

        expect(PinStore_KnowsFingerprint(NVS_PIN_STORE_PATH, hub.c_str())).toBeTruthy();
        expect(PinStore_KnowsFingerprint(NVS_PIN_STORE_PATH, other_hub.c_str())).toBeFalsy();
    });

    it("trusts no hub again once told to forget it", []() {
        pin(hub);

        expect(NvsPinStore_Forget()).toBeTruthy();
        expect(PinStore_IsEmpty(NVS_PIN_STORE_PATH)).toBeTruthy();
    });

    it("matches no hub when the pin cannot be read", []() {
        pin(hub);
        FakeNvs_FailReads(true);

        expect(lookup("hub")).toBeTruthy();
        expect(std::string(pinned)).toBe("");
        expect(PinStore_IsEmpty(NVS_PIN_STORE_PATH)).toBeFalsy();
    });

    it("says when it could not store the pin", []() {
        FakeNvs_FailWrites(true);

        expect(pin(hub)).toBeFalsy();
    });
});

static bool pin(const std::string &fingerprint)
{
    return PinStore_Pin(NVS_PIN_STORE_PATH, "hub", fingerprint.c_str());
}

static bool lookup(const char *address)
{
    return PinStore_Lookup(NVS_PIN_STORE_PATH, address, pinned);
}
