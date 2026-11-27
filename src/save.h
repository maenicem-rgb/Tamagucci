#ifndef TAMAGUCCI_SAVE_H
#define TAMAGUCCI_SAVE_H

#include "tamagucci.h"

#include <stdbool.h>

bool tamagucci_save_write(DragonState *d, const char *path);
bool tamagucci_save_load(DragonState *d, const char *path);

#endif
