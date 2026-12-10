#define _GNU_SOURCE

#include "platform/linux/shared/durable_file.h"

#include <fcntl.h>
#include <libgen.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

#define OWNER_ONLY_MODE 0600
#define DIRECTORY_PATH_MAX 1024

static bool flushToDisk(FILE *file);
static bool syncDirectoryOf(const char *path);

FILE *DurableFile_CreateReplacement(const char *replacement_path)
{
    FILE *file;
    int32_t fd = open(replacement_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, OWNER_ONLY_MODE);

    if (fd < 0) {
        return NULL;
    }
    if (fchmod(fd, OWNER_ONLY_MODE) != 0) {
        close(fd);
        unlink(replacement_path);
        return NULL;
    }
    file = fdopen(fd, "w");
    if (file == NULL) {
        close(fd);
        unlink(replacement_path);
    }

    return file;
}

bool DurableFile_Commit(FILE *replacement, const char *replacement_path, const char *path)
{
    bool flushed = flushToDisk(replacement);

    if (fclose(replacement) != 0 || !flushed || rename(replacement_path, path) != 0) {
        unlink(replacement_path);
        return false;
    }

    return syncDirectoryOf(path);
}

static bool flushToDisk(FILE *file)
{
    return fflush(file) == 0 && fsync(fileno(file)) == 0;
}

static bool syncDirectoryOf(const char *path)
{
    char directory[DIRECTORY_PATH_MAX];
    int32_t fd;
    bool synced;

    snprintf(directory, sizeof(directory), "%s", path);
    fd = open(dirname(directory), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    synced = fsync(fd) == 0;
    close(fd);

    return synced;
}
