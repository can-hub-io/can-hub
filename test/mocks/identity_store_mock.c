#include "identity_store_mock.h"

#include <stdio.h>
#include <string.h>

static bool mockLookup(void *context, const char *agent_name, char *fingerprint_hex);
static bool mockKnows(void *context, const char *fingerprint_hex);
static uint32_t mockCountFirstContact(void *context);
static bool mockPin(void *context, const char *agent_name, const char *fingerprint_hex);
static bool mockEnroll(void *context, const char *agent_name, const char *fingerprint_hex);
static void addEntry(IdentityStoreMock *self, const char *agent_name, const char *fingerprint_hex, bool enrolled);
static bool mockReplace(void *context, const char *agent_name, const char *fingerprint_hex);
static bool mockForget(void *context, const char *agent_name);
static uint8_t mockList(void *context, uint16_t offset, IdentityPin *pins, uint8_t max_pins, bool *more);

void IdentityStoreMock_Reset(IdentityStoreMock *self)
{
    memset(self, 0, sizeof(*self));
    self->port.context = self;
    self->port.lookup = mockLookup;
    self->port.knows = mockKnows;
    self->port.count_first_contact = mockCountFirstContact;
    self->port.pin = mockPin;
    self->port.enroll = mockEnroll;
    self->port.replace = mockReplace;
    self->port.forget = mockForget;
    self->port.list = mockList;
    self->pin_result = true;
}

void IdentityStoreMock_Preload(IdentityStoreMock *self, const char *agent_name, const char *fingerprint_hex)
{
    addEntry(self, agent_name, fingerprint_hex, true);
}

static bool mockLookup(void *context, const char *agent_name, char *fingerprint_hex)
{
    IdentityStoreMock *self = context;
    int i;

    self->lookup_calls++;
    for(i=0; i<self->entry_count; i++) {
        if (strcmp(self->names[i], agent_name) == 0) {
            snprintf(fingerprint_hex, IDENTITY_FINGERPRINT_HEX_SIZE, "%s", self->fingerprints[i]);
            return true;
        }
    }

    return false;
}

static bool mockKnows(void *context, const char *fingerprint_hex)
{
    IdentityStoreMock *self = context;
    int i;

    for(i=0; i<self->entry_count; i++) {
        if (self->enrolled[i] && strcmp(self->fingerprints[i], fingerprint_hex) == 0) {
            return true;
        }
    }

    return false;
}

static uint32_t mockCountFirstContact(void *context)
{
    IdentityStoreMock *self = context;
    uint32_t count = self->earlier_first_contact_pins;
    int i;

    for(i=0; i<self->entry_count; i++) {
        if (!self->enrolled[i]) {
            count++;
        }
    }

    return count;
}

static bool mockPin(void *context, const char *agent_name, const char *fingerprint_hex)
{
    IdentityStoreMock *self = context;

    self->pin_calls++;
    if (!self->pin_result) {
        return false;
    }

    addEntry(self, agent_name, fingerprint_hex, false);

    return true;
}

static bool mockEnroll(void *context, const char *agent_name, const char *fingerprint_hex)
{
    IdentityStoreMock *self = context;
    int i;

    self->enroll_calls++;
    if (!self->pin_result) {
        return false;
    }
    for(i=0; i<self->entry_count; i++) {
        if (strcmp(self->names[i], agent_name) == 0) {
            self->enrolled[i] = strcmp(self->fingerprints[i], fingerprint_hex) == 0;
            return self->enrolled[i];
        }
    }

    addEntry(self, agent_name, fingerprint_hex, true);

    return true;
}

static bool mockReplace(void *context, const char *agent_name, const char *fingerprint_hex)
{
    IdentityStoreMock *self = context;
    int i;

    self->replace_calls++;
    if (!self->pin_result) {
        return false;
    }
    for(i=0; i<self->entry_count; i++) {
        if (strcmp(self->names[i], agent_name) == 0) {
            snprintf(self->fingerprints[i], sizeof(self->fingerprints[i]), "%s", fingerprint_hex);
            self->enrolled[i] = true;
            return true;
        }
    }

    addEntry(self, agent_name, fingerprint_hex, true);

    return true;
}

static bool mockForget(void *context, const char *agent_name)
{
    IdentityStoreMock *self = context;
    int i;

    self->forget_calls++;
    for(i=0; i<self->entry_count; i++) {
        if (strcmp(self->names[i], agent_name) == 0) {
            memmove(&self->names[i], &self->names[i + 1], (self->entry_count - i - 1) * sizeof(self->names[0]));
            memmove(&self->enrolled[i], &self->enrolled[i + 1], (self->entry_count - i - 1) * sizeof(self->enrolled[0]));
            memmove(
                &self->fingerprints[i],
                &self->fingerprints[i + 1],
                (self->entry_count - i - 1) * sizeof(self->fingerprints[0])
            );
            self->entry_count--;
            return true;
        }
    }

    return false;
}

static uint8_t mockList(void *context, uint16_t offset, IdentityPin *pins, uint8_t max_pins, bool *more)
{
    IdentityStoreMock *self = context;
    uint8_t count = 0;
    int i;

    self->list_calls++;
    *more = false;
    for(i=offset; i<self->entry_count; i++) {
        if (count == max_pins) {
            *more = true;
            break;
        }
        snprintf(pins[count].agent_name, sizeof(pins[count].agent_name), "%s", self->names[i]);
        snprintf(pins[count].fingerprint_hex, sizeof(pins[count].fingerprint_hex), "%s", self->fingerprints[i]);
        count++;
    }

    return count;
}

static void addEntry(IdentityStoreMock *self, const char *agent_name, const char *fingerprint_hex, bool enrolled)
{
    snprintf(self->names[self->entry_count], sizeof(self->names[0]), "%s", agent_name);
    snprintf(self->fingerprints[self->entry_count], sizeof(self->fingerprints[0]), "%s", fingerprint_hex);
    self->enrolled[self->entry_count] = enrolled;
    self->entry_count++;
}
