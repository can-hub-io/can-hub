#include "platform/linux/shared/descriptor_limit.h"

#include <sys/resource.h>

bool DescriptorLimit_Raise(uint64_t needed, uint64_t *granted)
{
    struct rlimit limit;

    *granted = 0;
    if (getrlimit(RLIMIT_NOFILE, &limit) != 0) {
        return false;
    }
    if (limit.rlim_cur < needed) {
        limit.rlim_cur = limit.rlim_max < needed ? limit.rlim_max : needed;
        setrlimit(RLIMIT_NOFILE, &limit);
        getrlimit(RLIMIT_NOFILE, &limit);
    }
    *granted = limit.rlim_cur;

    return *granted >= needed;
}
