#pragma once

#include <stdbool.h>
#include <stdio.h>

FILE *DurableFile_CreateReplacement(const char *replacement_path);
bool DurableFile_Commit(FILE *replacement, const char *replacement_path, const char *path);
