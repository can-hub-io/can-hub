#include "form.h"

#include <stdint.h>
#include <string.h>

#define FIELD_SEPARATOR '&'
#define ESCAPED_LENGTH 3

static const char hex_digits[] = "0123456789ABCDEF";

static const char *findValue(const char *form, const char *field);
static bool decode(const char *encoded, char *value, size_t value_size);
static bool decodeCharacter(const char **encoded, char *character);
static int8_t hexValue(char digit);
static bool isPlain(char character);
static size_t encodedLength(const char *value);
static char *encode(char *target, const char *value);

/* ---------- public ---------- */

bool Form_Read(const char *form, const char *field, char *value, size_t value_size)
{
    const char *encoded = findValue(form, field);

    return encoded != NULL && decode(encoded, value, value_size);
}

bool Form_Append(char *form, size_t form_size, const char *field, const char *value)
{
    size_t length = strlen(form);
    size_t separator_length = length > 0 ? 1 : 0;
    size_t added = separator_length + encodedLength(field) + 1 + encodedLength(value);
    char *target = form + length;

    if (length + added >= form_size) {
        return false;
    }

    if (separator_length > 0) {
        *target++ = FIELD_SEPARATOR;
    }
    target = encode(target, field);
    *target++ = '=';
    target = encode(target, value);
    *target = '\0';

    return true;
}

/* ---------- private ---------- */

static const char *findValue(const char *form, const char *field)
{
    size_t field_length = strlen(field);
    const char *position = form;

    while (position != NULL) {
        if (strncmp(position, field, field_length) == 0 && position[field_length] == '=') {
            return position + field_length + 1;
        }
        position = strchr(position, FIELD_SEPARATOR);
        if (position != NULL) {
            position++;
        }
    }

    return NULL;
}

static bool decode(const char *encoded, char *value, size_t value_size)
{
    size_t length = 0;

    while (*encoded != '\0' && *encoded != FIELD_SEPARATOR) {
        if (length + 1 >= value_size || !decodeCharacter(&encoded, &value[length])) {
            return false;
        }
        length++;
    }
    value[length] = '\0';

    return true;
}

static bool decodeCharacter(const char **encoded, char *character)
{
    const char *source = *encoded;
    int8_t high;
    int8_t low;

    if (*source != '%') {
        *character = *source == '+' ? ' ' : *source;
        *encoded = source + 1;
        return true;
    }

    high = hexValue(source[1]);
    low = high < 0 ? -1 : hexValue(source[2]);
    if (low < 0 || (high == 0 && low == 0)) {
        return false;
    }
    *character = (char)(high * 16 + low);
    *encoded = source + ESCAPED_LENGTH;

    return true;
}

static int8_t hexValue(char digit)
{
    if (digit >= '0' && digit <= '9') {
        return (int8_t)(digit - '0');
    }
    if (digit >= 'a' && digit <= 'f') {
        return (int8_t)(digit - 'a' + 10);
    }
    if (digit >= 'A' && digit <= 'F') {
        return (int8_t)(digit - 'A' + 10);
    }

    return -1;
}

static bool isPlain(char character)
{
    return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'z')
        || (character >= 'A' && character <= 'Z') || character == '-' || character == '_' || character == '.';
}

static size_t encodedLength(const char *value)
{
    size_t length = 0;

    for(; *value != '\0'; value++) {
        length += isPlain(*value) ? 1 : ESCAPED_LENGTH;
    }

    return length;
}

static char *encode(char *target, const char *value)
{
    uint8_t byte;

    for(; *value != '\0'; value++) {
        if (isPlain(*value)) {
            *target++ = *value;
            continue;
        }
        byte = (uint8_t)*value;
        *target++ = '%';
        *target++ = hex_digits[byte >> 4];
        *target++ = hex_digits[byte & 0x0F];
    }

    return target;
}
