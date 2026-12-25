#pragma once

#include <stdbool.h>

/* NVS in memory, with one namespace. */
void FakeNvs_Erase(void);
void FakeNvs_FailReads(bool fail);
void FakeNvs_FailWrites(bool fail);
