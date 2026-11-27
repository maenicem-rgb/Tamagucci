#ifndef TAMAGUCCI_RENDERER3D_H
#define TAMAGUCCI_RENDERER3D_H

#include "tamagucci.h"

#include <stddef.h>

#define R3D_W 216
#define R3D_H 76

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} R3DBuffer;

typedef struct {
    float cam_x;
    float cam_y;
    float cam_z;
    float pitch;
    bool initialized;
    /* Animation lissée d'une frame à l'autre */
    double last_time;
    float vis_hour;     /* heure affichée, rattrape world_hour en douceur (-1 = pas encore calée) */
    float flap_phase;
    float flap_amp;
    float tail_phase;
    float move_blend;   /* 0 = immobile, 1 = en marche */
} Renderer3D;

void r3d_init(Renderer3D *r);
void r3d_buf_init(R3DBuffer *b, size_t cap);
void r3d_buf_free(R3DBuffer *b);

/* Renders one full 216x76 3D chiaroscuro micro-ASCII frame into SSE or raw HTML buffer. */
void r3d_render_frame(Renderer3D *r, const DragonState *d, double time_sec,
                      R3DBuffer *out, bool sse_prefix);

#endif
