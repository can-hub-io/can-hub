#include "platform/linux/shared/durable_file.h"

#include <io.h>
#include <windows.h>

static bool flushToDisk(FILE *file);

FILE *DurableFile_CreateReplacement(const char *replacement_path)
{
    return fopen(replacement_path, "w");
}

bool DurableFile_Commit(FILE *replacement, const char *replacement_path, const char *path)
{
    bool flushed = flushToDisk(replacement);

    if (fclose(replacement) != 0 || !flushed) {
        remove(replacement_path);
        return false;
    }
    if (!MoveFileExA(replacement_path, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        remove(replacement_path);
        return false;
    }

    return true;
}

static bool flushToDisk(FILE *file)
{
    return fflush(file) == 0 && _commit(_fileno(file)) == 0;
}
