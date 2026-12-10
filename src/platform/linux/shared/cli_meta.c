#include "platform/linux/shared/cli_meta.h"

#include <stdint.h>
#include <string.h>

#include "platform/linux/shared/log.h"
#include "version.h"

#define FLAG_PREFIX '-'

/* ---------- public ---------- */

bool CliMeta_HandleVersionAndHelp(int argc, char **argv, const char *name, CliUsageFn usage)
{
    int32_t i;

    for(i=1; i<argc; i++) {
        if (strcmp(argv[i], "--version") == 0) {
            printf("%s %s\n", name, Version_String());
            return true;
        }
        if (strcmp(argv[i], "--help") == 0) {
            usage(stdout, argv[0]);
            return true;
        }
    }

    return false;
}

bool CliMeta_IsFlag(const char *argument)
{
    return argument[0] == FLAG_PREFIX && argument[1] != '\0';
}

bool CliMeta_IsLogLevelOption(int argc, char **argv, int32_t index)
{
    LogLevel level;

    if (strcmp(argv[index], "--log-level") != 0 || index + 1 >= argc) {
        return false;
    }

    return Log_ParseLevel(argv[index + 1], &level);
}
