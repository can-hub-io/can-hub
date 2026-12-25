#include <cest>

extern "C" {
#include "fake_nvs.h"
#include "settings.h"
}

#include <cstring>
#include <string>

#define VALID "ssid=home&password=12345678&hub=hub.example.com&port=7227&fingerprint=&name=truck42"

static Settings firmware;
static Settings settings;

static void reset();
static std::string apply(const std::string &form);

describe("Setup settings", []() {
    describe("storage", []() {
        beforeEach(reset);

        it("starts with what the firmware declares", []() {
            Settings_Load(&firmware, &settings);

            expect(std::string(settings.agent_name)).toBe("esp32-a1b2c3");
            expect(Settings_AreComplete(&settings, true)).toBeFalsy();
        });

        it("gives back what was saved", []() {
            Settings loaded = {};
            apply(VALID);

            Settings_Save(&firmware, &settings);
            Settings_Load(&firmware, &loaded);

            expect(std::string(loaded.hub_host)).toBe("hub.example.com");
            expect(Settings_AreComplete(&loaded, true)).toBeTruthy();
        });

        it("forgets it when the firmware declares something else", []() {
            Settings rebuilt = firmware;
            Settings loaded = {};
            apply(VALID);
            strcpy(rebuilt.hub_host, "other");

            Settings_Save(&firmware, &settings);
            Settings_Load(&rebuilt, &loaded);

            expect(std::string(loaded.hub_host)).toBe("other");
        });

        it("asks for the setup page once", []() {
            Settings_RequestSetup();

            expect(Settings_TakeSetupRequest()).toBeTruthy();
            expect(Settings_TakeSetupRequest()).toBeFalsy();
        });
    });

    describe("form", []() {
        beforeEach(reset);

        it("takes every field", []() {
            std::string problem = apply(VALID);

            expect(problem).toBe("");
            expect(std::string(settings.wifi_ssid)).toBe("home");
            expect(std::string(settings.wifi_password)).toBe("12345678");
            expect(std::string(settings.hub_port)).toBe("7227");
            expect(std::string(settings.agent_name)).toBe("truck42");
        });

        it("keeps the password of a network that stays the same", []() {
            apply(VALID);

            apply("ssid=home&password=&hub=h&port=1&fingerprint=&name=a");

            expect(std::string(settings.wifi_password)).toBe("12345678");
        });

        it("drops the password when the network changes to an open one", []() {
            apply(VALID);

            apply("ssid=cafe&password=&hub=h&port=1&fingerprint=&name=a");

            expect(std::string(settings.wifi_password)).toBe("");
        });

        it("needs no Wi-Fi on a wired board", []() {
            const char *problem = Settings_ApplyForm(&settings, "hub=10.0.0.1&port=7227&fingerprint=&name=a", false);

            expect(problem == NULL).toBeTruthy();
            expect(Settings_AreComplete(&settings, false)).toBeTruthy();
        });

        it("takes a fingerprint in capitals", []() {
            apply("ssid=home&password=&hub=h&port=1&name=a&fingerprint=" + std::string(64, 'A'));

            expect(std::string(settings.hub_fingerprint)).toBe(std::string(64, 'a'));
        });

        it("changes nothing when a field is wrong", []() {
            const char *wrong[] = {
                "ssid=&password=&hub=h&port=1&fingerprint=&name=a",
                "ssid=home&password=short&hub=h&port=1&fingerprint=&name=a",
                "ssid=home&password=&hub=&port=1&fingerprint=&name=a",
                "ssid=home&password=&hub=quic%3A%2F%2Fh&port=1&fingerprint=&name=a",
                "ssid=home&password=&hub=h&port=0&fingerprint=&name=a",
                "ssid=home&password=&hub=h&port=65536&fingerprint=&name=a",
                "ssid=home&password=&hub=h&port=1x&fingerprint=&name=a",
                "ssid=home&password=&hub=h&port=1&fingerprint=abc&name=a",
                "ssid=home&password=&hub=h&port=1&fingerprint=&name=a%2Fb",
                "ssid=home&password=&hub=h&port=1&fingerprint=&name=",
                "",
            };

            for (const char *form : wrong) {
                expect(apply(form) != "").toBeTruthy();
            }
            expect(std::string(settings.wifi_ssid)).toBe("");
            expect(std::string(settings.hub_host)).toBe("");
        });
    });
});

static void reset()
{
    FakeNvs_Erase();
    firmware = {};
    strcpy(firmware.hub_port, "7227");
    strcpy(firmware.agent_name, "esp32-a1b2c3");
    settings = firmware;
}

static std::string apply(const std::string &form)
{
    const char *problem = Settings_ApplyForm(&settings, form.c_str(), true);

    return problem == NULL ? "" : problem;
}
