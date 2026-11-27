#ifndef TAMAGUCCI_ASCII_WORLD_H
#define TAMAGUCCI_ASCII_WORLD_H

#include "renderer3d.h"
#include "tamagucci.h"

/* Builds the complete HTML document for GET / with initial 3D ASCII frame embedded. */
char *ascii_world_build_page(Renderer3D *r, const DragonState *d, double time_sec);

#endif
