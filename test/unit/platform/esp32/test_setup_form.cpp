#include <cest>

extern "C" {
#include "form.h"
}

#include <string>

static char value[16];
static char form[32];

describe("Setup form", []() {
    beforeEach([]() {
        value[0] = '\0';
        form[0] = '\0';
    });

    it("reads a field by its whole name", []() {
        bool found = Form_Read("ssidx=no&ssid=yes&hub=h", "ssid", value, sizeof(value));

        expect(found).toBeTruthy();
        expect(std::string(value)).toBe("yes");
    });

    it("decodes spaces, symbols and UTF-8", []() {
        Form_Read("ssid=a+b%26%c3%B1", "ssid", value, sizeof(value));

        expect(std::string(value)).toBe("a b&\xC3\xB1");
    });

    it("refuses what is missing, too long or badly escaped", []() {
        expect(Form_Read("hub=h", "ssid", value, sizeof(value))).toBeFalsy();
        expect(Form_Read("ssid=0123456789abcdef", "ssid", value, sizeof(value))).toBeFalsy();
        expect(Form_Read("ssid=%4", "ssid", value, sizeof(value))).toBeFalsy();
        expect(Form_Read("ssid=%", "ssid", value, sizeof(value))).toBeFalsy();
        expect(Form_Read("ssid=a%00b", "ssid", value, sizeof(value))).toBeFalsy();
    });

    it("writes what it can read back", []() {
        Form_Append(form, sizeof(form), "a", "1");
        Form_Append(form, sizeof(form), "b", "x&=%+ <");

        Form_Read(form, "b", value, sizeof(value));

        expect(std::string(form)).toBe("a=1&b=x%26%3D%25%2B%20%3C");
        expect(std::string(value)).toBe("x&=%+ <");
    });

    it("leaves the form as it was when a field does not fit", []() {
        Form_Append(form, sizeof(form), "a", "1");

        expect(Form_Append(form, sizeof(form), "b", "&&&&&&&&&&&&")).toBeFalsy();
        expect(std::string(form)).toBe("a=1");
    });

    it("fills the form to its last byte and no further", []() {
        char exact[4] = "";
        char short_by_one[3] = "";

        expect(Form_Append(exact, sizeof(exact), "a", "1")).toBeTruthy();
        expect(Form_Append(short_by_one, sizeof(short_by_one), "a", "1")).toBeFalsy();
    });
});
