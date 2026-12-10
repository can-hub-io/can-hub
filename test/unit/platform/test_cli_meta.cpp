#include <cest>

extern "C" {
#include "platform/linux/shared/cli_meta.h"
}

static char program[] = "can-hub";
static char log_level_flag[] = "--log-level";
static char debug_level[] = "debug";
static char unknown_level[] = "verbose";

describe("cli_meta_is_flag", []() {
    it("takes a double-dash word for a flag", []() {
        expect(CliMeta_IsFlag("--require-known-peer")).toBe(true);
    });

    it("takes a single-dash word for a flag", []() {
        expect(CliMeta_IsFlag("-x")).toBe(true);
    });

    it("leaves a lone dash as a value", []() {
        expect(CliMeta_IsFlag("-")).toBe(false);
    });

    it("leaves a plain word as a value", []() {
        expect(CliMeta_IsFlag("can0")).toBe(false);
    });
});

describe("cli_meta_is_log_level_option", []() {
    it("accepts a known level", []() {
        char *argv[] = { program, log_level_flag, debug_level };

        expect(CliMeta_IsLogLevelOption(3, argv, 1)).toBe(true);
    });

    it("rejects an unknown level", []() {
        char *argv[] = { program, log_level_flag, unknown_level };

        expect(CliMeta_IsLogLevelOption(3, argv, 1)).toBe(false);
    });

    it("rejects the flag without its value", []() {
        char *argv[] = { program, log_level_flag };

        expect(CliMeta_IsLogLevelOption(2, argv, 1)).toBe(false);
    });

    it("does not take another word for the option", []() {
        char *argv[] = { program, debug_level, log_level_flag };

        expect(CliMeta_IsLogLevelOption(3, argv, 1)).toBe(false);
    });
});
