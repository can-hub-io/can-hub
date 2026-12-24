#include "platform/linux/shared/durable_file.h"

/* ---------- public ---------- */

FILE *DurableFile_CreateReplacement(const char *replacement_path)
{
    (void)replacement_path;

    return NULL;
}

bool DurableFile_Commit(FILE *replacement, const char *replacement_path, const char *path)
{
    (void)replacement;
    (void)replacement_path;
    (void)path;

    return false;
}
