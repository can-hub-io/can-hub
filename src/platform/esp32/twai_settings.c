#include "platform/esp32/twai_settings.h"

#include <stddef.h>

#include "shared/bounded_string.h"

#define UNSUPPORTED_CTRLMODES (INTERFACE_CTRLMODE_TRIPLE_SAMPLING | INTERFACE_CTRLMODE_BERR_REPORTING)

static const char *refusalOf(const InterfaceSettings *requested, bool supports_fd);
static const char *conflictIn(const InterfaceSettings *merged);
static void mergeFields(InterfaceSettings *merged, const InterfaceSettings *requested);

/* ---------- public ---------- */

bool TwaiSettings_Merge(
    const InterfaceSettings *current,
    const InterfaceSettings *requested,
    bool supports_fd,
    InterfaceSettings *merged,
    char *detail
)
{
    const char *problem = refusalOf(requested, supports_fd);

    if (problem == NULL) {
        *merged = *current;
        mergeFields(merged, requested);
        problem = conflictIn(merged);
    }
    if (problem != NULL) {
        BoundedString_Copy(detail, IFCONFIG_DETAIL_SIZE, problem);
        return false;
    }

    return true;
}

bool TwaiSettings_HasMode(const InterfaceSettings *self, uint32_t ctrlmode)
{
    return (self->ctrlmode_flags & ctrlmode) != 0;
}

/* ---------- private ---------- */

static const char *refusalOf(const InterfaceSettings *requested, bool supports_fd)
{
    uint32_t enabled_modes = 0;

    if (requested->fields & INTERFACE_FIELD_CTRLMODE) {
        enabled_modes = requested->ctrlmode_mask & requested->ctrlmode_flags;
    }

    if (requested->fields & (INTERFACE_FIELD_BIT_TIMING | INTERFACE_FIELD_DATA_BIT_TIMING)) {
        return "raw bit timing not supported, set a bitrate";
    }
    if (requested->fields & INTERFACE_FIELD_TXQUEUELEN) {
        return "the TX queue of this agent is fixed";
    }
    if (requested->fields & INTERFACE_FIELD_TERMINATION) {
        return "no switchable termination";
    }
    if (enabled_modes & UNSUPPORTED_CTRLMODES) {
        return "control mode not supported by this agent";
    }
    if (!supports_fd && ((enabled_modes & INTERFACE_CTRLMODE_FD) || (requested->fields & INTERFACE_FIELDS_DATA_RATE))) {
        return "this chip has no CAN FD";
    }

    return NULL;
}

static const char *conflictIn(const InterfaceSettings *merged)
{
    if (merged->bitrate == 0) {
        return "a bus needs a bitrate";
    }
    if (TwaiSettings_HasMode(merged, INTERFACE_CTRLMODE_FD) && merged->data_bitrate == 0) {
        return "CAN FD needs a data bitrate";
    }

    return NULL;
}

static void mergeFields(InterfaceSettings *merged, const InterfaceSettings *requested)
{
    merged->fields |= requested->fields;
    if (requested->fields & INTERFACE_FIELD_BITRATE) {
        merged->bitrate = requested->bitrate;
    }
    if (requested->fields & INTERFACE_FIELD_SAMPLE_POINT) {
        merged->sample_point = requested->sample_point;
    }
    if (requested->fields & INTERFACE_FIELD_DATA_BITRATE) {
        merged->data_bitrate = requested->data_bitrate;
    }
    if (requested->fields & INTERFACE_FIELD_DATA_SAMPLE_POINT) {
        merged->data_sample_point = requested->data_sample_point;
    }
    if (requested->fields & INTERFACE_FIELD_CTRLMODE) {
        merged->ctrlmode_mask = INTERFACE_CTRLMODES_KNOWN;
        merged->ctrlmode_flags &= ~requested->ctrlmode_mask;
        merged->ctrlmode_flags |= requested->ctrlmode_flags & requested->ctrlmode_mask;
    }
    if (requested->fields & INTERFACE_FIELD_RESTART_MS) {
        merged->restart_ms = requested->restart_ms;
    }
    if (requested->fields & INTERFACE_FIELD_LINK) {
        merged->link_up = requested->link_up;
    }
}
