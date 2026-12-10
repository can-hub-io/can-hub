#pragma once

#include <stdbool.h>
#include <stdint.h>

bool DescriptorLimit_Raise(uint64_t needed, uint64_t *granted);
