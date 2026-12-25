#pragma once

#include <stdbool.h>
#include <stddef.h>

/*
 * Forms as browsers send them (application/x-www-form-urlencoded), which is
 * also how the setup page gets its data: one encoding both ways.
 */

/* False when the form has no such field or its value does not fit. */
bool Form_Read(const char *form, const char *field, char *value, size_t value_size);

/* Adds field=value to the form. False, leaving it as it was, when it does not fit. */
bool Form_Append(char *form, size_t form_size, const char *field, const char *value);
