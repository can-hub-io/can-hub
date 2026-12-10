#include <cest>

#include <sys/resource.h>

extern "C" {
#include "platform/linux/shared/descriptor_limit.h"
}

#define LOWERED_SOFT_LIMIT 128
#define NEEDED_DESCRIPTORS 256

static struct rlimit original_limit;
static uint64_t granted;
static uint64_t soft_limit;
static bool raised;

static void lowerSoftLimit(void);
static void raiseLimit(uint64_t needed);

describe("DescriptorLimit_Raise", []() {
    beforeEach([]() {
        getrlimit(RLIMIT_NOFILE, &original_limit);
    });

    afterEach([]() {
        setrlimit(RLIMIT_NOFILE, &original_limit);
    });

    it("raises a low soft limit to what is needed", []() {
        lowerSoftLimit();

        raiseLimit(NEEDED_DESCRIPTORS);

        expect(raised).toBe(true);
        expect(granted).toBe((uint64_t)NEEDED_DESCRIPTORS);
        expect(soft_limit).toBe((uint64_t)NEEDED_DESCRIPTORS);
    });

    it("leaves a soft limit that already covers the need", []() {
        lowerSoftLimit();

        raiseLimit(LOWERED_SOFT_LIMIT / 2);

        expect(raised).toBe(true);
        expect(soft_limit).toBe((uint64_t)LOWERED_SOFT_LIMIT);
    });

    it("stops at the hard limit and reports the shortfall", []() {
        lowerSoftLimit();

        raiseLimit((uint64_t)original_limit.rlim_max + 1);

        expect(raised).toBe(false);
        expect(granted).toBe((uint64_t)original_limit.rlim_max);
        expect(soft_limit).toBe((uint64_t)original_limit.rlim_max);
    });
});

static void lowerSoftLimit(void)
{
    struct rlimit lowered = original_limit;

    lowered.rlim_cur = LOWERED_SOFT_LIMIT;
    setrlimit(RLIMIT_NOFILE, &lowered);
}

static void raiseLimit(uint64_t needed)
{
    struct rlimit current;

    raised = DescriptorLimit_Raise(needed, &granted);
    getrlimit(RLIMIT_NOFILE, &current);
    soft_limit = current.rlim_cur;
}
