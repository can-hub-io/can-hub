#include "platform/linux/shared/pin_store.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "platform/linux/shared/durable_file.h"

#define LINE_BUFFER_SIZE 2048
#define FINGERPRINT_HEX_LENGTH (PIN_STORE_FINGERPRINT_HEX_SIZE - 1)
#define KEY_SEPARATOR ','
#define REWRITE_SUFFIX ".tmp"
#define REWRITE_PATH_MAX 1024
#define ENTRY_PUNCTUATION_LENGTH 3

typedef struct {
    char keys[LINE_BUFFER_SIZE];
    char fingerprint[PIN_STORE_FINGERPRINT_HEX_SIZE];
} PinEntry;

static char lowercase(char character);
static bool isHexDigit(char character);
static bool readEntry(FILE *file, char *line, PinEntry *entry, bool *parsed);
static bool hasKey(const char *keys, const char *key);
static bool copyWithKeyAdded(FILE *source, FILE *target, const char *key, const char *fingerprint_hex);
static bool writePinned(const char *path, FILE *target, const char *key, const char *fingerprint_hex);

/* ---------- public ---------- */

void PinStore_HubKey(const char *host, const char *port_text, char *key, size_t key_size)
{
    size_t host_length = strlen(host);
    size_t position = 0;
    size_t i;

    while (host_length > 0 && host[host_length - 1] == '.') {
        host_length--;
    }

    for(i=0; i<host_length && position + 1 < key_size; i++) {
        key[position++] = lowercase(host[i]);
    }
    key[position] = '\0';

    snprintf(key + position, key_size - position, ":%s", port_text);
}

bool PinStore_ParseFingerprint(const char *text, char *fingerprint_hex)
{
    size_t i;

    if (strlen(text) != FINGERPRINT_HEX_LENGTH) {
        return false;
    }

    for(i=0; i<FINGERPRINT_HEX_LENGTH; i++) {
        if (!isHexDigit(text[i])) {
            return false;
        }
        fingerprint_hex[i] = lowercase(text[i]);
    }
    fingerprint_hex[FINGERPRINT_HEX_LENGTH] = '\0';

    return true;
}

bool PinStore_Lookup(const char *path, const char *key, char *fingerprint_hex)
{
    char line[LINE_BUFFER_SIZE];
    PinEntry entry;
    FILE *file = fopen(path, "r");
    bool parsed;
    bool found = false;

    if (file == NULL) {
        return false;
    }

    while (!found && readEntry(file, line, &entry, &parsed)) {
        if (parsed && hasKey(entry.keys, key)) {
            snprintf(fingerprint_hex, PIN_STORE_FINGERPRINT_HEX_SIZE, "%s", entry.fingerprint);
            found = true;
        }
    }

    fclose(file);

    return found;
}

bool PinStore_KnowsFingerprint(const char *path, const char *fingerprint_hex)
{
    char line[LINE_BUFFER_SIZE];
    PinEntry entry;
    FILE *file = fopen(path, "r");
    bool parsed;
    bool found = false;

    if (file == NULL) {
        return false;
    }

    while (!found && readEntry(file, line, &entry, &parsed)) {
        found = parsed && strcmp(entry.fingerprint, fingerprint_hex) == 0;
    }

    fclose(file);

    return found;
}

bool PinStore_IsEmpty(const char *path)
{
    char line[LINE_BUFFER_SIZE];
    PinEntry entry;
    FILE *file = fopen(path, "r");
    bool parsed;
    bool empty = true;

    if (file == NULL) {
        return true;
    }

    while (empty && readEntry(file, line, &entry, &parsed)) {
        empty = !parsed;
    }

    fclose(file);

    return empty;
}

bool PinStore_Pin(const char *path, const char *key, const char *fingerprint_hex)
{
    char replacement_path[REWRITE_PATH_MAX];
    FILE *replacement;

    snprintf(replacement_path, sizeof(replacement_path), "%s%s", path, REWRITE_SUFFIX);
    replacement = DurableFile_CreateReplacement(replacement_path);
    if (replacement == NULL) {
        return false;
    }
    if (!writePinned(path, replacement, key, fingerprint_hex)) {
        fclose(replacement);
        remove(replacement_path);
        return false;
    }

    return DurableFile_Commit(replacement, replacement_path, path);
}

/* ---------- private ---------- */

static char lowercase(char character)
{
    if (character >= 'A' && character <= 'Z') {
        return (char)(character - 'A' + 'a');
    }

    return character;
}

static bool isHexDigit(char character)
{
    char folded = lowercase(character);

    return (folded >= '0' && folded <= '9') || (folded >= 'a' && folded <= 'f');
}

static bool readEntry(FILE *file, char *line, PinEntry *entry, bool *parsed)
{
    if (fgets(line, LINE_BUFFER_SIZE, file) == NULL) {
        return false;
    }

    *parsed = sscanf(line, "%2047s %64s", entry->keys, entry->fingerprint) == 2;

    return true;
}

static bool hasKey(const char *keys, const char *key)
{
    size_t key_length = strlen(key);
    const char *segment = keys;
    const char *separator;
    size_t segment_length;

    while (segment != NULL) {
        separator = strchr(segment, KEY_SEPARATOR);
        segment_length = (separator != NULL) ? (size_t)(separator - segment) : strlen(segment);
        if (segment_length == key_length && memcmp(segment, key, key_length) == 0) {
            return true;
        }
        segment = (separator != NULL) ? separator + 1 : NULL;
    }

    return false;
}

static bool copyWithKeyAdded(FILE *source, FILE *target, const char *key, const char *fingerprint_hex)
{
    char line[LINE_BUFFER_SIZE];
    PinEntry entry;
    bool parsed;
    bool added = false;
    bool line_ended = true;

    while (readEntry(source, line, &entry, &parsed)) {
        if (!added && parsed && strcmp(entry.fingerprint, fingerprint_hex) == 0
            && strlen(entry.keys) + strlen(key) + FINGERPRINT_HEX_LENGTH + ENTRY_PUNCTUATION_LENGTH < LINE_BUFFER_SIZE) {
            fprintf(target, "%s%c%s %s\n", entry.keys, KEY_SEPARATOR, key, entry.fingerprint);
            added = true;
            continue;
        }
        fputs(line, target);
        line_ended = strchr(line, '\n') != NULL;
    }
    if (!line_ended) {
        fputc('\n', target);
    }

    return added;
}

static bool writePinned(const char *path, FILE *target, const char *key, const char *fingerprint_hex)
{
    FILE *source = fopen(path, "r");
    bool added = false;

    if (source == NULL && errno != ENOENT) {
        return false;
    }
    if (source != NULL) {
        added = copyWithKeyAdded(source, target, key, fingerprint_hex);
        fclose(source);
    }
    if (!added) {
        fprintf(target, "%s %s\n", key, fingerprint_hex);
    }

    return ferror(target) == 0;
}
