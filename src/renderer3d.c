#define _POSIX_C_SOURCE 200809L

#include "renderer3d.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    float x, y, z;
} Vec3;

typedef struct {
    float r, g, b;
} RGB;

typedef struct {
    char ch;
    uint8_t r, g, b;
    float depth;
} Cell;

typedef struct {
    RGB sky_top;
    RGB sky_bot;
    RGB fog;
    RGB ambient;
    RGB sun_col;
    RGB water_deep;
    RGB water_shallow;
    Vec3 light_dir;    /* normalized vector pointing TOWARD primary light (sun or moon) */
    float sun_vis;     /* 0..1 daytime sun visibility */
    float moon_vis;    /* 0..1 night moon visibility */
    float star_vis;    /* 0..1 star visibility */
    float fire_gain;   /* 0.45 (day) .. 1.35 (night) point-light intensity */
    float shadow_str;  /* 0.22..0.38 darkness inside cast shadows */
    Vec3 cel_pos;      /* 3D position of Sun or Moon in distant sky */
    float cel_radius;
} SkyEnv;

typedef struct {
    float sql_wx, sql_wy, sql_wz;
    float sql_scale;
    float sql_yaw;
    float wing_flap;   /* radians: -0.55 .. +0.85 */
    float breath;
    float tail_wave;
    float fire_glow;
    float wind_speed;
    float wind_amp;
    float time_sec;
    float move_blend;
} FrameCtx;

static Cell g_fb[R3D_H][R3D_W];
static Cell g_above[R3D_H][R3D_W]; /* snapshot for true real-time water reflection sampling */
static uint8_t g_dragon_mask[R3D_H][R3D_W];
static bool g_marking_dragon = false;
static int  g_bank_sy[R3D_W];

/* ---------- Math & Color Helpers ---------- */

static inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

static inline float smoothstepf(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static inline Vec3 v3(float x, float y, float z) {
    Vec3 v = {x, y, z};
    return v;
}

static inline Vec3 v3_add(Vec3 a, Vec3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline Vec3 v3_sub(Vec3 a, Vec3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline Vec3 v3_mul(Vec3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static inline float v3_dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

static inline Vec3 v3_norm(Vec3 a) {
    float l = sqrtf(a.x * a.x + a.y * a.y + a.z * a.z);
    if (l < 1e-6f) return v3(0.0f, 1.0f, 0.0f);
    return v3(a.x / l, a.y / l, a.z / l);
}

static inline RGB rgb(float r, float g, float b) {
    RGB c = {r, g, b};
    return c;
}

static inline RGB rgb_lerp(RGB a, RGB b, float t) {
    return rgb(lerpf(a.r, b.r, t), lerpf(a.g, b.g, t), lerpf(a.b, b.b, t));
}

static inline RGB rgb_mul(RGB a, float s) {
    return rgb(a.r * s, a.g * s, a.b * s);
}

static inline RGB rgb_add(RGB a, RGB b) {
    return rgb(a.r + b.r, a.g + b.g, a.b + b.b);
}

static inline RGB rgb_tint(RGB a, RGB b) {
    return rgb(a.r * b.r, a.g * b.g, a.b * b.b);
}

static inline uint8_t to_u8(float v) {
    int i = (int)(clampf(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    return (uint8_t)i;
}

/* Deterministic fast hash & smooth 2D noise */
static inline uint32_t hash2i(int x, int y, uint32_t seed) {
    uint32_t h = ((uint32_t)x * 374761393u) ^ ((uint32_t)y * 668265263u) ^ seed;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

static float noise2f(float x, float y, uint32_t seed) {
    int xi = (int)floorf(x);
    int yi = (int)floorf(y);
    float xf = x - (float)xi;
    float yf = y - (float)yi;
    float u = xf * xf * (3.0f - 2.0f * xf);
    float v = yf * yf * (3.0f - 2.0f * yf);

    float a = (float)(hash2i(xi, yi, seed) & 0xFFFFu) / 65535.0f;
    float b = (float)(hash2i(xi + 1, yi, seed) & 0xFFFFu) / 65535.0f;
    float c = (float)(hash2i(xi, yi + 1, seed) & 0xFFFFu) / 65535.0f;
    float d = (float)(hash2i(xi + 1, yi + 1, seed) & 0xFFFFu) / 65535.0f;
    return a + (b - a) * u + (c - a) * v + (a - b - c + d) * u * v;
}

static float fbm2f(float x, float y, uint32_t seed) {
    float s = noise2f(x, y, seed) * 0.62f;
    s += noise2f(x * 2.07f + 5.1f, y * 2.07f + 2.3f, seed + 137u) * 0.28f;
    s += noise2f(x * 4.21f + 1.7f, y * 4.21f + 9.4f, seed + 521u) * 0.10f;
    return s;
}

/* ---------- Buffer Utilities ---------- */

void r3d_buf_init(R3DBuffer *b, size_t cap) {
    b->cap = cap ? cap : 65536;
    b->len = 0;
    b->data = malloc(b->cap);
    if (b->data) b->data[0] = '\0';
}

void r3d_buf_free(R3DBuffer *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static void buf_grow(R3DBuffer *b, size_t need) {
    if (!b->data || b->len + need + 1 <= b->cap) return;
    size_t nc = b->cap * 2;
    while (nc < b->len + need + 1) nc *= 2;
    char *p = realloc(b->data, nc);
    if (!p) return;
    b->data = p;
    b->cap = nc;
}

static inline void buf_put_n(R3DBuffer *b, const char *s, size_t n) {
    buf_grow(b, n);
    if (!b->data) return;
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static inline void buf_put_ch(R3DBuffer *b, char c) {
    buf_grow(b, 6);
    if (!b->data) return;
    switch (c) {
        case '<': memcpy(b->data + b->len, "&lt;", 4); b->len += 4; break;
        case '>': memcpy(b->data + b->len, "&gt;", 4); b->len += 4; break;
        case '&': memcpy(b->data + b->len, "&amp;", 5); b->len += 5; break;
        default:  b->data[b->len++] = c; break;
    }
    b->data[b->len] = '\0';
}

/* ---------- 3D Camera & Projection (scaled for ultra-fine 216x76 micro-ASCII) ---------- */

static const float FOV_X = 157.0f;
static const float FOV_Y = 82.8f;
static const float CY_SCR = 41.7f;

/* Multi-glyph organic painterly ASCII grain pickers (eliminates repetitive 0000/8888 bands!) */
static inline char pick_foliage_glyph(float lum, uint32_t h) {
    static const char *B0 = ".,:;'`";
    static const char *B1 = "rnvxcu~-";
    static const char *B2 = "pqbdwmo*";
    static const char *B3 = "&%$8Q0#";
    static const char *B4 = "@#WMQB%&";
    int b = (int)clampf(lum * 4.99f, 0.0f, 4.0f);
    switch (b) {
        case 0: return B0[h % 6u];
        case 1: return B1[h % 8u];
        case 2: return B2[h % 8u];
        case 3: return B3[h % 7u];
        default: return B4[h % 8u];
    }
}

static inline char pick_scale_glyph(float lum, uint32_t h) {
    static const char *S0 = ":;-=~";
    static const char *S1 = "xvc+*o";
    static const char *S2 = "o08Q%&";
    static const char *S3 = "#BWM8Q";
    static const char *S4 = "@W#MB";
    int b = (int)clampf(lum * 4.99f, 0.0f, 4.0f);
    switch (b) {
        case 0: return S0[h % 5u];
        case 1: return S1[h % 6u];
        case 2: return S2[h % 6u];
        case 3: return S3[h % 6u];
        default: return S4[h % 5u];
    }
}

static inline char pick_stone_glyph(float lum, uint32_t h) {
    static const char *R0 = ".,:'-";
    static const char *R1 = ";-=+~";
    static const char *R2 = "xo*+%";
    static const char *R3 = "8Q0#&";
    static const char *R4 = "@BM#W";
    int b = (int)clampf(lum * 4.99f, 0.0f, 4.0f);
    switch (b) {
        case 0: return R0[h % 5u];
        case 1: return R1[h % 5u];
        case 2: return R2[h % 5u];
        case 3: return R3[h % 5u];
        default: return R4[h % 5u];
    }
}

void r3d_init(Renderer3D *r) {
    r->cam_x = 0.0f;
    r->cam_y = 10.6f;
    r->cam_z = -21.2f;
    r->pitch = 0.345f;
    r->initialized = true;
    r->last_time = 0.0;
    r->vis_hour = -1.0f;
    r->flap_phase = 0.0f;
    r->flap_amp = 0.42f;
    r->tail_phase = 0.0f;
    r->move_blend = 0.0f;
}

static bool project_3d(const Renderer3D *cam, Vec3 p, float *sx, float *sy, float *cz_out) {
    float dx = p.x - cam->cam_x;
    float dy = p.y - cam->cam_y;
    float dz = p.z - cam->cam_z;

    float sp = sinf(cam->pitch);
    float cp = cosf(cam->pitch);

    float cz = -dy * sp + dz * cp;
    if (cz < 1.2f) return false;
    float cy =  dy * cp + dz * sp;

    *sx = (float)R3D_W * 0.5f + (dx / cz) * FOV_X;
    *sy = CY_SCR - (cy / cz) * FOV_Y;
    *cz_out = cz;
    return true;
}

/* Converts a screen cell (sx, sy) into a 3D world ray from the camera */
static Vec3 screen_ray_dir(const Renderer3D *cam, float sx, float sy) {
    float vx = (sx - (float)R3D_W * 0.5f) / FOV_X;
    float vy = (CY_SCR - sy) / FOV_Y;
    float vz = 1.0f;

    float sp = sinf(cam->pitch);
    float cp = cosf(cam->pitch);

    /* Inverse camera pitch rotation */
    float wx = vx;
    float wy = vy * cp - vz * sp;
    float wz = vy * sp + vz * cp;
    return v3_norm(v3(wx, wy, wz));
}

static inline void put_px(int x, int y, float depth, char ch, RGB col) {
    if (x < 0 || x >= R3D_W || y < 0 || y >= R3D_H) return;
    Cell *c = &g_fb[y][x];
    if (depth >= c->depth) return;
    c->ch = ch;
    c->r = to_u8(col.r);
    c->g = to_u8(col.g);
    c->b = to_u8(col.b);
    c->depth = depth;
    if (g_marking_dragon) {
        g_dragon_mask[y][x] = 1;
    }
}

/* Crisp Ansenjeo-style dark silhouette halo around SQL's 3D body & wings */
static void apply_dragon_silhouette_cutout(void) {
    for (int y = 1; y < R3D_H - 1; ++y) {
        for (int x = 1; x < R3D_W - 1; ++x) {
            if (g_dragon_mask[y][x]) continue;
            bool near1 = g_dragon_mask[y - 1][x] || g_dragon_mask[y + 1][x] ||
                         g_dragon_mask[y][x - 1] || g_dragon_mask[y][x + 1];
            bool near_diag = g_dragon_mask[y - 1][x - 1] || g_dragon_mask[y - 1][x + 1] ||
                             g_dragon_mask[y + 1][x - 1] || g_dragon_mask[y + 1][x + 1];
            if (near1) {
                Cell *c = &g_fb[y][x];
                c->r = (uint8_t)(c->r * 0.16f);
                c->g = (uint8_t)(c->g * 0.16f);
                c->b = (uint8_t)(c->b * 0.16f);
            } else if (near_diag) {
                Cell *c = &g_fb[y][x];
                c->r = (uint8_t)(c->r * 0.42f);
                c->g = (uint8_t)(c->g * 0.42f);
                c->b = (uint8_t)(c->b * 0.42f);
            }
        }
    }
}

/* ---------- 3D Sanctuary Terrain Geometry ---------- */

static inline float bank_z_at(float wx) {
    return -1.25f + sinf(wx * 0.14f) * 1.10f + cosf(wx * 0.28f) * 0.42f;
}

static inline float terrain_height(float wx, float wz) {
    float h = 1.60f;
    /* Gentle organic rolling moss terrace extending cleanly across full width */
    h += sinf(wx * 0.14f + 0.6f) * 0.22f + cosf(wz * 0.22f) * 0.16f;
    if (wz > 9.5f) h += (wz - 9.5f) * 0.24f;
    return h;
}

/* ---------- Continuous 24-Hour Day / Night Atmosphere & Lighting ---------- */

static void build_sky_env(const DragonState *d, float h, double time_sec, SkyEnv *env) {

    /* 4 richly distinct palette anchors:
       Dawn (6.5h), Day (13.0h), Dusk (18.8h), Night (0.5h) */
    const RGB sky_top_night = rgb(0.01f, 0.02f, 0.06f);
    const RGB sky_bot_night = rgb(0.04f, 0.08f, 0.16f);
    const RGB sky_top_dawn  = rgb(0.11f, 0.16f, 0.30f);
    const RGB sky_bot_dawn  = rgb(0.90f, 0.54f, 0.44f);
    const RGB sky_top_day   = rgb(0.12f, 0.38f, 0.68f);
    const RGB sky_bot_day   = rgb(0.50f, 0.78f, 0.94f);
    const RGB sky_top_dusk  = rgb(0.10f, 0.06f, 0.21f);
    const RGB sky_bot_dusk  = rgb(0.90f, 0.36f, 0.18f);

    const RGB amb_night = rgb(0.11f, 0.17f, 0.27f);
    const RGB amb_dawn  = rgb(0.46f, 0.40f, 0.42f);
    const RGB amb_day   = rgb(0.56f, 0.65f, 0.70f);
    const RGB amb_dusk  = rgb(0.40f, 0.27f, 0.31f);

    const RGB sun_night = rgb(0.52f, 0.68f, 0.92f);
    const RGB sun_dawn  = rgb(1.05f, 0.76f, 0.54f);
    const RGB sun_day   = rgb(1.08f, 1.02f, 0.88f);
    const RGB sun_dusk  = rgb(1.08f, 0.54f, 0.24f);

    const RGB wat_d_night = rgb(0.01f, 0.04f, 0.08f);
    const RGB wat_s_night = rgb(0.09f, 0.20f, 0.32f);
    const RGB wat_d_dawn  = rgb(0.07f, 0.13f, 0.22f);
    const RGB wat_s_dawn  = rgb(0.44f, 0.40f, 0.46f);
    const RGB wat_d_day   = rgb(0.05f, 0.28f, 0.44f);
    const RGB wat_s_day   = rgb(0.30f, 0.74f, 0.90f);
    const RGB wat_d_dusk  = rgb(0.06f, 0.05f, 0.13f);
    const RGB wat_s_dusk  = rgb(0.46f, 0.24f, 0.26f);

    /* Smooth piecewise cosine interpolation around the 24h clock */
    if (h >= 5.0f && h < 8.0f) {
        float t = smoothstepf(5.0f, 8.0f, h);
        env->sky_top = rgb_lerp(sky_top_night, sky_top_dawn, t);
        env->sky_bot = rgb_lerp(sky_bot_night, sky_bot_dawn, t);
        env->ambient = rgb_lerp(amb_night, amb_dawn, t);
        env->sun_col = rgb_lerp(sun_night, sun_dawn, t);
        env->water_deep = rgb_lerp(wat_d_night, wat_d_dawn, t);
        env->water_shallow = rgb_lerp(wat_s_night, wat_s_dawn, t);
    } else if (h >= 8.0f && h < 11.5f) {
        float t = smoothstepf(8.0f, 11.5f, h);
        env->sky_top = rgb_lerp(sky_top_dawn, sky_top_day, t);
        env->sky_bot = rgb_lerp(sky_bot_dawn, sky_bot_day, t);
        env->ambient = rgb_lerp(amb_dawn, amb_day, t);
        env->sun_col = rgb_lerp(sun_dawn, sun_day, t);
        env->water_deep = rgb_lerp(wat_d_dawn, wat_d_day, t);
        env->water_shallow = rgb_lerp(wat_s_dawn, wat_s_day, t);
    } else if (h >= 11.5f && h < 16.5f) {
        env->sky_top = sky_top_day;
        env->sky_bot = sky_bot_day;
        env->ambient = amb_day;
        env->sun_col = sun_day;
        env->water_deep = wat_d_day;
        env->water_shallow = wat_s_day;
    } else if (h >= 16.5f && h < 19.2f) {
        float t = smoothstepf(16.5f, 19.2f, h);
        env->sky_top = rgb_lerp(sky_top_day, sky_top_dusk, t);
        env->sky_bot = rgb_lerp(sky_bot_day, sky_bot_dusk, t);
        env->ambient = rgb_lerp(amb_day, amb_dusk, t);
        env->sun_col = rgb_lerp(sun_day, sun_dusk, t);
        env->water_deep = rgb_lerp(wat_d_day, wat_d_dusk, t);
        env->water_shallow = rgb_lerp(wat_s_day, wat_s_dusk, t);
    } else if (h >= 19.2f && h < 21.2f) {
        float t = smoothstepf(19.2f, 21.2f, h);
        env->sky_top = rgb_lerp(sky_top_dusk, sky_top_night, t);
        env->sky_bot = rgb_lerp(sky_bot_dusk, sky_bot_night, t);
        env->ambient = rgb_lerp(amb_dusk, amb_night, t);
        env->sun_col = rgb_lerp(sun_dusk, sun_night, t);
        env->water_deep = rgb_lerp(wat_d_dusk, wat_d_night, t);
        env->water_shallow = rgb_lerp(wat_s_dusk, wat_s_night, t);
    } else {
        env->sky_top = sky_top_night;
        env->sky_bot = sky_bot_night;
        env->ambient = amb_night;
        env->sun_col = sun_night;
        env->water_deep = wat_d_night;
        env->water_shallow = wat_s_night;
    }

    /* Rain overcast softening */
    if (d->weather == WEATHER_RAIN) {
        RGB overcast = rgb(0.22f, 0.28f, 0.35f);
        env->sky_top = rgb_lerp(env->sky_top, rgb_mul(overcast, 0.55f), 0.45f);
        env->sky_bot = rgb_lerp(env->sky_bot, overcast, 0.40f);
        env->sun_col = rgb_mul(env->sun_col, 0.65f);
    }

    env->fog = rgb_lerp(env->sky_bot, env->sky_top, 0.35f);

    /* Sun & Moon celestial arcs */
    if (h >= 5.5f && h <= 19.8f) {
        float u = (h - 5.5f) / (19.8f - 5.5f); /* 0=East, 0.5=Noon, 1=West */
        float ang = u * (float)M_PI;
        env->sun_vis = sinf(ang);
        env->moon_vis = 0.0f;
        env->star_vis = clampf(1.0f - env->sun_vis * 2.5f, 0.0f, 0.7f);
        env->cel_pos = v3(cosf(ang) * 26.0f, 11.5f + sinf(ang) * 14.5f, 44.0f);
        env->cel_radius = 4.2f;
        /* Light vector rotates cleanly from East -> Overhead -> West! */
        Vec3 arc_dir = v3(cosf(ang) * 1.15f, 0.45f + sinf(ang) * 1.25f, 0.35f);
        float edge = clampf(sinf(ang) * 6.0f, 0.0f, 1.0f); /* 0 à l'horizon : raccord continu avec la lune */
        env->light_dir = v3_norm(v3_add(v3_mul(arc_dir, edge), v3_mul(v3(0.0f, 1.0f, 0.35f), 1.0f - edge)));
        env->fire_gain = lerpf(1.15f, 0.42f, clampf(env->sun_vis * 1.4f, 0.0f, 1.0f));
        env->shadow_str = lerpf(0.22f, 0.14f, env->sun_vis);
    } else {
        float nh = (h > 19.8f) ? (h - 19.8f) : (h + 4.2f);
        float u = clampf(nh / 9.7f, 0.0f, 1.0f);
        float ang = u * (float)M_PI;
        env->sun_vis = 0.0f;
        float edge = clampf(sinf(ang) * 6.0f, 0.0f, 1.0f); /* lune qui se lève / se couche en fondu */
        env->moon_vis = (0.35f + 0.65f * sinf(ang)) * edge;
        env->star_vis = 0.70f + 0.30f * sinf(ang);
        env->cel_pos = v3(cosf(ang) * 20.0f, 14.5f + sinf(ang) * 9.5f, 44.0f);
        env->cel_radius = 4.9f;
        Vec3 arc_dir = v3(cosf(ang) * 0.95f, 0.65f + sinf(ang) * 0.85f, 0.40f);
        env->light_dir = v3_norm(v3_add(v3_mul(arc_dir, edge), v3_mul(v3(0.0f, 1.0f, 0.35f), 1.0f - edge)));
        env->fire_gain = lerpf(1.15f, 1.32f + 0.08f * sinf((float)time_sec * 9.0f), edge);
        env->shadow_str = lerpf(0.22f, 0.15f, edge);
    }
}

/* ---------- Real-Time 3D Point Lights + Analytical Cast Shadows ---------- */

static const Vec3 BRAZIER_POS = {11.8f, 3.6f, 4.4f};
static const Vec3 LANTERN_POS = {-8.2f, 6.2f, 5.2f};

static RGB compute_point_lights(Vec3 p, Vec3 nrm, const SkyEnv *env, const FrameCtx *ctx) {
    RGB acc = rgb(0, 0, 0);

    /* 1. Flickering Stone Brazier Warm Firelight (rich chiaroscuro amber spill!) */
    float flick = 0.90f + 0.13f * sinf(ctx->time_sec * 10.3f) + 0.07f * cosf(ctx->time_sec * 17.7f);
    Vec3 db = v3_sub(BRAZIER_POS, p);
    float d2b = v3_dot(db, db) + 2.8f;
    float att_b = (36.0f / d2b) * env->fire_gain * flick;
    if (att_b > 0.02f) {
        float ndl = clampf(v3_dot(nrm, v3_norm(db)) * 0.75f + 0.32f, 0.12f, 1.0f);
        acc = rgb_add(acc, rgb(1.12f * att_b * ndl, 0.58f * att_b * ndl, 0.16f * att_b * ndl));
    }

    /* 2. Glowing Hanging Shrine Lantern under the Blossom Tree */
    float lpulse = 0.94f + 0.06f * sinf(ctx->time_sec * 3.8f + 1.0f);
    Vec3 dl = v3_sub(LANTERN_POS, p);
    float d2l = v3_dot(dl, dl) + 3.4f;
    float att_l = (28.0f / d2l) * env->fire_gain * lpulse;
    if (att_l > 0.02f) {
        float ndl = clampf(v3_dot(nrm, v3_norm(dl)) * 0.70f + 0.35f, 0.12f, 1.0f);
        acc = rgb_add(acc, rgb(1.10f * att_l * ndl, 0.78f * att_l * ndl, 0.26f * att_l * ndl));
    }

    /* 3. SQL's Subtle Dragon Ember Aura (brightens dramatically when breathing fire!) */
    Vec3 ds = v3_sub(v3(ctx->sql_wx, ctx->sql_wy + 1.4f, ctx->sql_wz), p);
    float d2s = v3_dot(ds, ds) + 3.0f;
    float aura = (4.5f + ctx->fire_glow * 18.0f) / d2s;
    if (aura > 0.02f) {
        acc = rgb_add(acc, rgb(0.95f * aura, 0.68f * aura, 0.28f * aura));
    }

    return acc;
}

/* Evaluates crisp cast directional shadow on the ground at (wx, wy, wz)
   Returns 1.0 = fully lit, down to env->shadow_str = crisp deep shadow */
static float compute_ground_shadow(float wx, float wy, float wz, const SkyEnv *env,
                                   const FrameCtx *ctx, const DragonState *d) {
    float lit = 1.0f;
    float inv_ly = 1.0f / fmaxf(env->light_dir.y, 0.35f);
    float sx_off = -env->light_dir.x * inv_ly;
    float sz_off = -env->light_dir.z * inv_ly;

    /* 1. SQL's Crisp Articulated Shadow (body + live flapping wings or stage-adapted sleeping nest!) */
    if (d->alive) {
        bool asleep = (d->sleeping && d->stage != STAGE_EGG);
        bool playing = (!asleep && d->stage != STAGE_EGG &&
                        (d->activity == ACT_PLAY || d->activity == ACT_FIREFLIES));
        float play_lift = playing ? fabsf(sinf(ctx->time_sec * 5.2f)) * 1.10f : 0.0f;
        float sh_rx = 1.85f * ctx->sql_scale;
        float sh_rz = 1.35f * ctx->sql_scale;
        float dh    = (ctx->sql_wy + ((asleep ? 0.62f : 1.40f) + play_lift) * ctx->sql_scale) - wy;
        if (asleep) {
            if (d->stage == STAGE_BABY) {
                sh_rx = 1.60f * ctx->sql_scale;
                sh_rz = 1.30f * ctx->sql_scale;
            } else if (d->stage == STAGE_YOUNG) {
                sh_rx = 2.45f * ctx->sql_scale;
                sh_rz = 1.38f * ctx->sql_scale;
            } else {
                sh_rx = 3.10f * ctx->sql_scale;
                sh_rz = 2.20f * ctx->sql_scale;
            }
        }
        float cx = ctx->sql_wx + sx_off * dh;
        float cz = ctx->sql_wz + sz_off * dh;

        /* Contact shadow directly underneath SQL (softens naturally when jumping airborne!) */
        float c_scale = 1.0f - play_lift * 0.22f;
        float cdx = (wx - ctx->sql_wx) / (sh_rx * c_scale);
        float cdz = (wz - ctx->sql_wz) / (sh_rz * c_scale);
        float cr2 = cdx * cdx + cdz * cdz;
        if (cr2 < 1.3f) {
            float c_str = lerpf(env->shadow_str * (asleep ? 0.78f : 0.85f), 0.72f, play_lift * 0.65f);
            lit = fminf(lit, lerpf(c_str, 1.0f, smoothstepf(0.35f, 1.3f, cr2)));
        }

        /* Projected directional body shadow */
        float bdx = (wx - cx) / (sh_rx * 1.08f);
        float bdz = (wz - cz) / (sh_rz * 1.08f);
        float br2 = bdx * bdx + bdz * bdz;
        if (br2 < 1.25f) {
            lit = fminf(lit, lerpf(env->shadow_str, 1.0f, smoothstepf(0.45f, 1.25f, br2)));
        }

        /* Live Flapping Wing Shadows (for Baby, Young, Adult when awake!) */
        if (d->stage != STAGE_EGG && !d->sleeping) {
            float wing_reach = (2.1f + 1.1f * cosf(ctx->wing_flap)) * ctx->sql_scale;
            float wing_h = (2.2f + 1.2f * sinf(ctx->wing_flap)) * ctx->sql_scale;
            float rx = -sinf(ctx->sql_yaw);
            float rz =  cosf(ctx->sql_yaw);
            for (int side = -1; side <= 1; side += 2) {
                float wpx = ctx->sql_wx + rx * wing_reach * (float)side + sx_off * wing_h;
                float wpz = ctx->sql_wz + rz * wing_reach * (float)side + sz_off * wing_h;
                float wdx = (wx - wpx) / (1.55f * ctx->sql_scale);
                float wdz = (wz - wpz) / (0.95f * ctx->sql_scale);
                float wr2 = wdx * wdx + wdz * wdz;
                if (wr2 < 1.1f) {
                    lit = fminf(lit, lerpf(env->shadow_str + 0.08f, 1.0f, smoothstepf(0.30f, 1.1f, wr2)));
                }
            }
        }
    }

    /* 2. Ancient Blossom Tree Canopy Dappled Moving Shadow (Left) */
    float sway = sinf(ctx->time_sec * ctx->wind_speed * 0.9f) * ctx->wind_amp * 0.65f;
    float tcx = -11.5f + sway + sx_off * 6.5f;
    float tcz =   6.4f        + sz_off * 6.5f;
    float tdx = (wx - tcx) / 7.8f;
    float tdz = (wz - tcz) / 5.4f;
    float tr2 = tdx * tdx + tdz * tdz;
    if (tr2 < 1.2f) {
        /* Dappled leaf openings moving gently in wind */
        float dapple = noise2f(wx * 0.55f - sway, wz * 0.55f, 0x313u);
        float sh = lerpf(env->shadow_str + 0.05f, 0.85f, smoothstepf(0.45f, 0.78f, dapple));
        lit = fminf(lit, lerpf(sh, 1.0f, smoothstepf(0.45f, 1.2f, tr2)));
    }

    /* 3. Right Cedar Canopy Shadow */
    float rcx = 16.5f + sway + sx_off * 6.8f;
    float rcz =  7.5f        + sz_off * 6.8f;
    float rdx = (wx - rcx) / 7.2f;
    float rdz = (wz - rcz) / 5.2f;
    float rr2 = rdx * rdx + rdz * rdz;
    if (rr2 < 1.15f) {
        lit = fminf(lit, lerpf(env->shadow_str + 0.10f, 1.0f, smoothstepf(0.40f, 1.15f, rr2)));
    }

    /* 4. Stone Brazier Pedestal Shadow */
    float fdx = (wx - (BRAZIER_POS.x + sx_off * 1.4f)) / 2.2f;
    float fdz = (wz - (BRAZIER_POS.z + sz_off * 1.4f)) / 1.6f;
    float fr2 = fdx * fdx + fdz * fdz;
    if (fr2 < 1.1f) {
        lit = fminf(lit, lerpf(env->shadow_str + 0.14f, 1.0f, smoothstepf(0.35f, 1.1f, fr2)));
    }

    return lit;
}

/* ---------- Pass 1: Sky, Stars, Sun/Moon, Clouds, Mountains, Torii & 3D Terrain ---------- */

static void render_sky_and_terrain(const Renderer3D *cam, const SkyEnv *env,
                                   const FrameCtx *ctx, const DragonState *d) {
    static const char *CLOUD_RAMP = " .,:;-=+*ox#%@";

    /* Precompute projected Sun/Moon screen center */
    float cel_sx = (float)R3D_W * 0.5f, cel_sy = 10.0f, cel_cz = 50.0f;
    bool cel_on_screen = project_3d(cam, env->cel_pos, &cel_sx, &cel_sy, &cel_cz);
    float cel_rx = (env->cel_radius / fmaxf(cel_cz, 1.0f)) * FOV_X;
    float cel_ry = (env->cel_radius / fmaxf(cel_cz, 1.0f)) * FOV_Y;

    for (int x = 0; x < R3D_W; ++x) {
        g_bank_sy[x] = 52;
    }

    for (int y = 0; y < R3D_H; ++y) {
        float v_sky = clampf((float)y / 37.0f, 0.0f, 1.0f);
        RGB sky_row = rgb_lerp(env->sky_top, env->sky_bot, powf(v_sky, 0.85f));

        for (int x = 0; x < R3D_W; ++x) {
            Cell *out = &g_fb[y][x];
            out->depth = 1e6f;
            out->ch = ' ';
            out->r = to_u8(sky_row.r);
            out->g = to_u8(sky_row.g);
            out->b = to_u8(sky_row.b);

            Vec3 ray = screen_ray_dir(cam, (float)x, (float)y);

            /* 1. Sky details (stars, Sun / Cratered Moon, drifting 3D clouds) */
            if (y < 39) {
                /* Twinkling night/dusk stars */
                if (env->star_vis > 0.08f && y < 23) {
                    uint32_t sh = hash2i(x, y, 0x9182u);
                    if ((sh % 127u) == 0) {
                        float tw = 0.52f + 0.48f * sinf(ctx->time_sec * (2.0f + (float)(sh % 5u)) + (float)(sh & 31u));
                        float br = env->star_vis * tw;
                        char sc = br > 0.72f ? '*' : (br > 0.42f ? '+' : '.');
                        RGB scol = rgb_lerp(sky_row, rgb(0.94f, 0.97f, 1.00f), br);
                        out->ch = sc;
                        out->r = to_u8(scol.r);
                        out->g = to_u8(scol.g);
                        out->b = to_u8(scol.b);
                    }
                }

                /* Sun or High-Res Organic-Grain Cratered Full Moon */
                if (cel_on_screen && (env->sun_vis > 0.05f || env->moon_vis > 0.05f)) {
                    float nx = ((float)x - cel_sx) / fmaxf(cel_rx, 1.0f);
                    float ny = ((float)y - cel_sy) / fmaxf(cel_ry, 1.0f);
                    float r2 = nx * nx + ny * ny;

                    if (env->sun_vis > 0.05f) {
                        if (r2 < 1.0f) {
                            float core = 1.0f - sqrtf(r2) * 0.45f;
                            RGB c = rgb_lerp(env->sun_col, rgb(1.0f, 0.99f, 0.92f), core);
                            out->ch = pick_stone_glyph(clampf(0.55f + core * 0.45f, 0.0f, 1.0f), hash2i(x, y, 0x50Au));
                            out->r = to_u8(c.r);
                            out->g = to_u8(c.g);
                            out->b = to_u8(c.b);
                        } else if (r2 < 3.6f) {
                            float halo = (1.0f - (r2 - 1.0f) / 2.6f) * 0.55f * env->sun_vis;
                            RGB c = rgb_lerp(sky_row, env->sun_col, halo);
                            if (halo > 0.22f && ((x + y) & 1) == 0) out->ch = (halo > 0.38f) ? '+' : '.';
                            out->r = to_u8(c.r);
                            out->g = to_u8(c.g);
                            out->b = to_u8(c.b);
                        }
                    } else if (env->moon_vis > 0.05f) {
                        if (r2 < 1.0f) {
                            float maria = fbm2f(nx * 2.7f + 1.3f, ny * 2.7f + 3.4f, 0xE1Eu);
                            float contrast = (maria - 0.5f) * 2.15f + 0.5f;
                            float limb = 1.0f - sqrtf(r2) * 0.32f;
                            float lum = clampf(limb * 0.46f + contrast * 0.64f, 0.10f, 0.99f);
                            RGB mcol = rgb_lerp(rgb(0.42f, 0.54f, 0.70f), rgb(0.97f, 0.99f, 1.00f), lum);
                            mcol = rgb_lerp(sky_row, mcol, env->moon_vis);
                            out->ch = pick_stone_glyph(lum, hash2i(x, y, 0xE77u));
                            out->r = to_u8(mcol.r);
                            out->g = to_u8(mcol.g);
                            out->b = to_u8(mcol.b);
                        } else if (r2 < 2.8f) {
                            float halo = (1.0f - (r2 - 1.0f) / 1.8f) * 0.30f * env->moon_vis;
                            RGB c = rgb_lerp(sky_row, rgb(0.65f, 0.78f, 0.95f), halo);
                            if (halo > 0.14f && ((x + y) % 3 == 0)) out->ch = '.';
                            out->r = to_u8(c.r);
                            out->g = to_u8(c.g);
                            out->b = to_u8(c.b);
                        }
                    }
                }

                /* Drifting volumetric ASCII clouds */
                if (y >= 1 && y <= 21) {
                    float cx = (float)x * 0.045f - ctx->time_sec * (0.06f + ctx->wind_speed * 0.04f);
                    float cy = (float)y * 0.18f;
                    float cn = fbm2f(cx, cy, 0xC10u);
                    float thresh = (d->weather == WEATHER_RAIN) ? 0.48f : 0.60f;
                    if (cn > thresh) {
                        float d_cl = clampf((cn - thresh) / (1.0f - thresh), 0.0f, 1.0f);
                        RGB cl_col = rgb_lerp(env->sky_bot, rgb(0.95f, 0.97f, 1.00f),
                                              env->sun_vis * 0.82f + 0.12f);
                        if (d->weather == WEATHER_RAIN) cl_col = rgb_mul(cl_col, 0.52f);
                        int ci = 1 + (int)(d_cl * 12.0f);
                        if (ci > 13) ci = 13;
                        out->ch = CLOUD_RAMP[ci];
                        out->r = to_u8(cl_col.r);
                        out->g = to_u8(cl_col.g);
                        out->b = to_u8(cl_col.b);
                    }
                }
            }

            /* 2. Far & Near Misty Mountain Ranges (scaled cleanly for 216x76) */
            float m_ang = (float)x * 0.034f + cam->cam_x * 0.018f;
            float far_h = 15.0f - sinf(m_ang + 0.4f) * 4.6f - cosf(m_ang * 2.1f - 0.7f) * 2.3f
                          - fbm2f(m_ang * 1.6f, 1.0f, 0x301u) * 3.4f;
            float near_h = 20.2f + sinf(m_ang * 1.25f + 1.9f) * 2.7f
                           - fbm2f(m_ang * 2.4f, 3.0f, 0x401u) * 3.1f;

            if ((float)y >= far_h && (float)y < near_h + 2.5f && y < 34) {
                float n = fbm2f((float)x * 0.11f, (float)y * 0.21f, 0x331u);
                float rim = clampf(1.0f - ((float)y - far_h) / 7.5f, 0.0f, 1.0f);
                RGB mcol = rgb_lerp(rgb_mul(env->fog, 0.72f), rgb_lerp(env->ambient, env->sun_col, 0.35f), rim * 0.45f);
                char mc = ((float)y - far_h < 1.1f) ? (((x & 1) ? '/' : '\\')) :
                          pick_stone_glyph(clampf(n * 0.72f + rim * 0.28f, 0.05f, 0.92f), hash2i(x, y, 0x339u));
                put_px(x, y, 46.0f, mc, mcol);
            }
            if ((float)y >= near_h && y < 36) {
                float n = fbm2f((float)x * 0.16f, (float)y * 0.26f, 0x441u);
                RGB ncol = rgb_lerp(rgb_tint(rgb(0.11f, 0.24f, 0.19f), env->ambient),
                                    env->fog, 0.34f);
                put_px(x, y, 36.0f, pick_foliage_glyph(clampf(0.18f + n * 0.65f, 0.05f, 0.90f), hash2i(x, y, 0x449u)), ncol);
            }

            /* 3. Exact 3D Ground Plane Raycast (Sanctuary Meadow + Curved Embankment) */
            if (ray.y < -0.02f) {
                /* First intersect the terrace plane wy ≈ 1.60 */
                float t_ter = (1.60f - cam->cam_y) / ray.y;
                if (t_ter > 2.0f && t_ter < 46.0f) {
                    float wx = cam->cam_x + ray.x * t_ter;
                    float wz = cam->cam_z + ray.z * t_ter;
                    float bz = bank_z_at(wx);

                    if (wz >= bz && wz <= 16.5f) {
                        /* Refine with actual rolling terrain height */
                        float th = terrain_height(wx, wz);
                        t_ter = (th - cam->cam_y) / ray.y;
                        wx = cam->cam_x + ray.x * t_ter;
                        wz = cam->cam_z + ray.z * t_ter;

                        /* Track bottommost terrace row per column for exact water reflection shoreline */
                        if (y > g_bank_sy[x]) g_bank_sy[x] = y;

                        Vec3 nrm = v3_norm(v3(-cosf(wx * 0.14f) * 0.12f, 1.0f, sinf(wz * 0.22f) * 0.10f));
                        float ndl = clampf(v3_dot(nrm, env->light_dir), 0.15f, 1.0f);
                        float sh = compute_ground_shadow(wx, th, wz, env, ctx, d);
                        RGB pt = compute_point_lights(v3(wx, th, wz), nrm, env, ctx);

                        /* Stepping stones winding across the lush mossy meadow */
                        float path_z = 3.2f + sinf(wx * 0.24f) * 1.8f;
                        float on_path = fabsf(wz - path_z);
                        bool is_stone = (wx > -11.0f && wx < 9.5f && on_path < 0.72f &&
                                         sinf(wx * 1.45f) > 0.22f);

                        RGB albedo;
                        char ch;
                        float n = fbm2f(wx * 0.55f, wz * 0.55f, 0x555u);
                        if (is_stone) {
                            albedo = rgb_lerp(rgb(0.32f, 0.36f, 0.39f), rgb(0.56f, 0.60f, 0.58f), n);
                            ch = (n > 0.5f) ? '=' : '#';
                        } else {
                            /* Lush mossy ground floor beneath 3D grass blades */
                            albedo = rgb_lerp(rgb(0.08f, 0.24f, 0.15f), rgb(0.18f, 0.44f, 0.26f), n);
                            uint32_t gh = hash2i((int)(wx * 4.0f), (int)(wz * 4.0f), 0x616u);
                            ch = (gh % 4u == 0) ? ';' : ((gh % 3u == 0) ? ',' : ((gh & 1u) ? ':' : '.'));
                        }

                        RGB direct = rgb_mul(env->sun_col, powf(ndl, 1.25f) * sh * 1.05f);
                        RGB light = rgb_add(rgb_add(rgb_mul(env->ambient, 0.45f + 0.35f * sh), direct), pt);
                        RGB col = rgb_tint(albedo, light);

                        /* Distance atmospheric fog */
                        float fog_t = smoothstepf(26.0f, 44.0f, t_ter) * 0.55f;
                        col = rgb_lerp(col, env->fog, fog_t);

                        float cz_depth = t_ter;
                        put_px(x, y, cz_depth, ch, col);
                    } else if (wz < bz && wz > bz - 2.3f) {
                        /* Vertical Carved Mossy Stone Embankment dropping down into water! */
                        float drop = (bz - wz) / 2.3f;
                        if (y > g_bank_sy[x]) g_bank_sy[x] = y;
                        float n = fbm2f(wx * 0.8f, drop * 3.0f, 0x717u);
                        RGB albedo = (drop < 0.26f && n > 0.42f)
                            ? rgb(0.14f, 0.36f, 0.22f)
                            : rgb_lerp(rgb(0.18f, 0.23f, 0.27f), rgb(0.46f, 0.52f, 0.54f), n);
                        Vec3 nrm = v3(0.0f, 0.35f, -0.93f);
                        RGB pt = compute_point_lights(v3(wx, 1.0f - drop, bz), nrm, env, ctx);
                        RGB light = rgb_add(rgb_mul(env->ambient, 0.55f),
                                            rgb_add(rgb_mul(env->sun_col, 0.50f * (1.0f - drop * 0.45f)), pt));
                        RGB col = rgb_tint(albedo, light);
                        char ch = pick_stone_glyph(clampf(0.25f + (1.0f - drop) * 0.48f + n * 0.26f, 0.05f, 0.96f),
                                                   hash2i(x, y, 0x737u));
                        put_px(x, y, t_ter, ch, col);
                    }
                }
            }
        }
    }
}

/* ---------- 3D Geometric Primitives (Shaded Ellipsoids, Segments, Wings) ---------- */

static void draw_shaded_sphere(const Renderer3D *cam, const SkyEnv *env, const FrameCtx *ctx,
                               Vec3 center, float rx, float ry, float rz,
                               RGB albedo, const char *ramp, int ramp_len,
                               float self_glow, bool use_light) {
    float sx, sy, cz;
    if (!project_3d(cam, center, &sx, &sy, &cz)) return;

    float px_rx = (rx / cz) * FOV_X;
    float px_ry = (ry / cz) * FOV_Y;
    int x0 = (int)floorf(sx - px_rx - 1.0f);
    int x1 = (int)ceilf(sx + px_rx + 1.0f);
    int y0 = (int)floorf(sy - px_ry - 1.0f);
    int y1 = (int)ceilf(sy + px_ry + 1.0f);
    if (x0 < 0) x0 = 0;
    if (x1 >= R3D_W) x1 = R3D_W - 1;
    if (y0 < 0) y0 = 0;
    if (y1 >= R3D_H) y1 = R3D_H - 1;

    for (int y = y0; y <= y1; ++y) {
        float ny = (sy - (float)y) / fmaxf(px_ry, 0.6f);
        for (int x = x0; x <= x1; ++x) {
            float nx = ((float)x - sx) / fmaxf(px_rx, 0.6f);
            float r2 = nx * nx + ny * ny;
            if (r2 > 1.0f) continue;

            float nz = -sqrtf(fmaxf(0.0f, 1.0f - r2));
            Vec3 nrm = v3_norm(v3(nx, ny, nz));
            float z_here = cz + nz * rz;

            RGB col;
            float lum;
            if (use_light) {
                float ndl = clampf(v3_dot(nrm, env->light_dir), 0.0f, 1.0f);
                float ndl_c = powf(ndl, 1.28f); /* richer chiaroscuro 3D relief */
                Vec3 view = v3(0.0f, 0.25f, -0.96f);
                Vec3 halfv = v3_norm(v3_add(env->light_dir, view));
                float spec = powf(clampf(v3_dot(nrm, halfv), 0.0f, 1.0f), 16.0f) * 0.55f;
                float rim = powf(clampf(1.0f - fabsf(nz), 0.0f, 1.0f), 2.2f) * 0.38f;

                Vec3 wp = v3(center.x + nx * rx, center.y + ny * ry, center.z + nz * rz);
                RGB pt = compute_point_lights(wp, nrm, env, ctx);

                RGB light = rgb_add(rgb_mul(env->ambient, 0.48f + 0.32f * (ny * 0.5f + 0.5f)),
                                    rgb_add(rgb_mul(env->sun_col, ndl_c * 1.08f + spec + rim), pt));
                col = rgb_add(rgb_tint(albedo, light), rgb_mul(albedo, self_glow));
                lum = clampf(0.18f + ndl_c * 0.60f + spec * 0.65f + rim * 0.30f + self_glow * 0.48f, 0.06f, 0.99f);
            } else {
                col = albedo;
                lum = clampf(0.55f + 0.44f * (-nz), 0.1f, 0.99f);
            }

            char ch;
            if (!ramp || ramp_len <= 0) {
                ch = pick_scale_glyph(lum, hash2i(x, y, 0xD4Au));
            } else {
                int idx = (int)(lum * (float)(ramp_len - 1));
                if (idx < 0) idx = 0;
                if (idx >= ramp_len) idx = ramp_len - 1;
                ch = ramp[idx];
            }
            put_px(x, y, z_here, ch, col);
        }
    }
}

static void draw_3d_point_glyph(const Renderer3D *cam, Vec3 p, char ch, RGB col, float z_bias) {
    float sx, sy, cz;
    if (!project_3d(cam, p, &sx, &sy, &cz)) return;
    put_px((int)lroundf(sx), (int)lroundf(sy), cz + z_bias, ch, col);
}

/* ---------- Pass 2: 3D Swaying Grass Field, Rustling Trees, Torii & Brazier ---------- */

static void render_torii_3d(const Renderer3D *cam, const SkyEnv *env, const FrameCtx *ctx) {
    static const char *STONE = ".:-=+8%#BM@";
    float z = 14.2f;
    float base_y = terrain_height(0.0f, z);
    RGB st_col = rgb(0.46f, 0.30f, 0.28f);

    /* Twin carved stone pillars */
    for (int side = -1; side <= 1; side += 2) {
        float px = (float)side * 3.1f;
        for (int i = 0; i <= 12; ++i) {
            float py = base_y + (float)i * 0.46f;
            draw_shaded_sphere(cam, env, ctx, v3(px, py, z), 0.34f, 0.32f, 0.34f, st_col, STONE, 11, 0.0f, true);
        }
    }
    /* Curved upper lintels */
    for (int i = -10; i <= 10; ++i) {
        float px = (float)i * 0.48f;
        float curve = (fabsf(px) > 3.2f) ? (fabsf(px) - 3.2f) * 0.22f : 0.0f;
        draw_shaded_sphere(cam, env, ctx, v3(px, base_y + 5.7f + curve, z), 0.36f, 0.28f, 0.36f,
                           rgb(0.62f, 0.28f, 0.26f), STONE, 11, 0.0f, true);
        if (abs(i) <= 7) {
            draw_shaded_sphere(cam, env, ctx, v3(px, base_y + 4.4f, z), 0.28f, 0.22f, 0.28f,
                               st_col, STONE, 11, 0.0f, true);
        }
    }
    /* Central glowing shrine talisman */
    draw_shaded_sphere(cam, env, ctx, v3(0.0f, base_y + 5.05f, z - 0.1f), 0.30f, 0.42f, 0.25f,
                       rgb(1.0f, 0.80f, 0.35f), "o*#@", 4, 0.55f, false);
}

/* Dense, solid, organically textured 3D tree canopy dome with painterly Ansenjeo leaf grain */
static void draw_foliage_dome_3d(const Renderer3D *cam, const SkyEnv *env, const FrameCtx *ctx,
                                 Vec3 center, float rx, float ry, float rz,
                                 RGB col_dark, RGB col_bright, bool with_berries, uint32_t seed) {
    float t = ctx->time_sec;

    /* Subtle calm breeze shift of the canopy mass */
    float sway_x = sinf(t * (0.75f + ctx->wind_speed * 0.45f) + (float)(seed & 31u)) * 0.18f * ctx->wind_amp;
    float sway_y = cosf(t * (0.90f + ctx->wind_speed * 0.35f) + (float)(seed & 15u)) * 0.06f * ctx->wind_amp;
    Vec3 cpos = v3(center.x + sway_x, center.y + sway_y, center.z);

    float sx, sy, cz;
    if (!project_3d(cam, cpos, &sx, &sy, &cz)) return;

    float px_rx = (rx / cz) * FOV_X;
    float px_ry = (ry / cz) * FOV_Y;
    int x0 = (int)floorf(sx - px_rx * 1.18f);
    int x1 = (int)ceilf(sx + px_rx * 1.18f);
    int y0 = (int)floorf(sy - px_ry * 1.18f);
    int y1 = (int)ceilf(sy + px_ry * 1.18f);
    if (x0 < 0) x0 = 0;
    if (x1 >= R3D_W) x1 = R3D_W - 1;
    if (y0 < 0) y0 = 0;
    if (y1 >= R3D_H) y1 = R3D_H - 1;

    for (int y = y0; y <= y1; ++y) {
        float ny = (sy - (float)y) / fmaxf(px_ry, 0.8f);
        for (int x = x0; x <= x1; ++x) {
            float nx = ((float)x - sx) / fmaxf(px_rx, 0.8f);
            float r2 = nx * nx + ny * ny;
            if (r2 > 1.28f) continue;

            float leaf_n = fbm2f(nx * 3.1f + (float)(seed & 15u) * 0.37f,
                                 ny * 3.1f + (float)((seed >> 4) & 15u) * 0.41f, seed);
            float edge = 0.72f + leaf_n * 0.56f;
            if (r2 > edge) continue;

            uint32_t h = hash2i(x, y, seed ^ 0x51A5u);
            if (r2 > edge - 0.10f && (h % 5u) == 0) continue;

            float nz = -sqrtf(fmaxf(0.04f, 1.0f - clampf(r2 / edge, 0.0f, 0.96f)));
            Vec3 nrm = v3_norm(v3(nx * 0.85f, ny * 0.85f + 0.15f, nz));
            float z_here = cz + nz * rz;

            Vec3 wp = v3(cpos.x + nx * rx, cpos.y + ny * ry, cpos.z + nz * rz);
            float ndl = powf(clampf(v3_dot(nrm, env->light_dir), 0.04f, 1.0f), 1.30f);
            RGB pt = compute_point_lights(wp, nrm, env, ctx);

            bool is_berry = with_berries && (ny < 0.25f) && ((h % 47u) == 0);
            RGB base = is_berry
                ? rgb(1.00f, 0.78f, 0.26f)
                : rgb_lerp(col_dark, col_bright, clampf(nrm.y * 0.50f + leaf_n * 0.55f, 0.0f, 1.0f));

            RGB light = rgb_add(rgb_mul(env->ambient, 0.38f + 0.30f * leaf_n),
                                rgb_add(rgb_mul(env->sun_col, ndl * 1.15f), pt));
            RGB col = is_berry ? rgb_add(rgb_tint(base, light), rgb(0.35f, 0.20f, 0.04f))
                               : rgb_tint(base, light);

            /* Organic painterly multi-glyph grain with very subtle serene leaf shimmer */
            float rustle_rate = 0.45f + ctx->wind_speed * 0.65f;
            uint32_t shimmer = ((h % 9u) == 0) ? (uint32_t)(t * rustle_rate + (float)(h & 15u)) : 0u;
            float gl_lum = clampf(0.14f + ndl * 0.54f + leaf_n * 0.36f, 0.04f, 0.99f);
            char glyph = is_berry ? 'o' : pick_foliage_glyph(gl_lum, h ^ shimmer);
            put_px(x, y, z_here, glyph, col);
        }
    }
}

static void render_trees_3d(const Renderer3D *cam, const SkyEnv *env, const FrameCtx *ctx) {
    static const char *BARK = ":%#WB@";
    float t = ctx->time_sec;

    /* === LEFT GRAND ANCIENT BLOSSOM-PINE SHRINE TREE (lush dense foliage to left edge) === */
    float tx0 = -13.2f, tz0 = 6.2f;
    float by = terrain_height(tx0, tz0);

    /* Gnarled curved 3D trunk */
    for (int i = 0; i <= 16; ++i) {
        float u = (float)i / 16.0f;
        float wx = tx0 + sinf(u * 2.5f) * 1.15f + u * 0.8f;
        float wy = by + u * 7.6f;
        float wz = tz0 + cosf(u * 1.8f) * 0.35f;
        float rad = lerpf(1.25f, 0.52f, u);
        draw_shaded_sphere(cam, env, ctx, v3(wx, wy, wz), rad, 0.55f, rad,
                           rgb(0.36f, 0.26f, 0.20f), BARK, 6, 0.0f, true);
    }
    /* Sweeping bough reaching right to hold the glowing hanging lantern */
    for (int i = 0; i <= 10; ++i) {
        float u = (float)i / 10.0f;
        float bx = lerpf(tx0 + 1.0f, LANTERN_POS.x, u);
        float bwy = lerpf(by + 5.8f, LANTERN_POS.y + 1.4f, u) + sinf(u * (float)M_PI) * 0.6f;
        float bz = lerpf(tz0, LANTERN_POS.z, u);
        draw_shaded_sphere(cam, env, ctx, v3(bx, bwy, bz), 0.42f - u * 0.16f, 0.28f, 0.35f,
                           rgb(0.35f, 0.25f, 0.19f), BARK, 6, 0.0f, true);
    }

    /* Hanging Sanctuary Lantern swaying gently */
    float l_sway = sinf(t * (1.1f + ctx->wind_speed * 0.35f)) * 0.18f * ctx->wind_amp;
    Vec3 lp = v3(LANTERN_POS.x + l_sway, LANTERN_POS.y, LANTERN_POS.z);
    draw_3d_point_glyph(cam, v3(LANTERN_POS.x + l_sway * 0.4f, LANTERN_POS.y + 1.0f, LANTERN_POS.z), '|', rgb(0.5f, 0.4f, 0.3f), 0.0f);
    draw_shaded_sphere(cam, env, ctx, lp, 0.62f, 0.78f, 0.62f,
                       rgb(1.0f, 0.78f, 0.32f), "+*#@", 4, 0.78f, false);

    /* 7 Dense Overlapping Sculpted Crimson-Rose Blossom Canopy Domes (left framing grove) */
    const RGB left_dark   = rgb(0.46f, 0.12f, 0.14f);
    const RGB left_bright = rgb(0.96f, 0.44f, 0.32f);
    draw_foliage_dome_3d(cam, env, ctx, v3(-19.2f, by + 7.4f, 6.8f), 4.6f, 3.0f, 3.6f, left_dark, left_bright, false, 0x701u);
    draw_foliage_dome_3d(cam, env, ctx, v3(-16.2f, by + 8.8f, 6.2f), 4.8f, 3.2f, 3.6f, left_dark, left_bright, true,  0x702u);
    draw_foliage_dome_3d(cam, env, ctx, v3(-13.0f, by + 9.6f, 5.8f), 4.9f, 3.2f, 3.6f, left_dark, left_bright, true,  0x703u);
    draw_foliage_dome_3d(cam, env, ctx, v3( -9.4f, by + 9.0f, 6.0f), 4.2f, 2.8f, 3.4f, left_dark, left_bright, true,  0x704u);
    draw_foliage_dome_3d(cam, env, ctx, v3( -7.4f, by + 7.5f, 5.4f), 3.3f, 2.2f, 2.8f, left_dark, left_bright, true,  0x705u);
    draw_foliage_dome_3d(cam, env, ctx, v3(-17.8f, by + 5.6f, 5.6f), 4.2f, 2.4f, 3.0f, left_dark, left_bright, false, 0x706u);
    draw_foliage_dome_3d(cam, env, ctx, v3(-11.8f, by + 7.2f, 5.2f), 3.8f, 2.3f, 3.0f, left_dark, left_bright, true,  0x707u);

    /* === RIGHT FRAMING MOUNTAIN CEDAR (lush dense autumn foliage) === */
    float rx0 = 16.4f, rz0 = 7.4f;
    float rby = terrain_height(rx0, rz0);
    for (int i = 0; i <= 15; ++i) {
        float u = (float)i / 15.0f;
        draw_shaded_sphere(cam, env, ctx,
                           v3(rx0 + sinf(u * 2.0f) * 0.6f, rby + u * 7.8f, rz0),
                           lerpf(1.10f, 0.48f, u), 0.55f, 0.9f,
                           rgb(0.33f, 0.24f, 0.19f), BARK, 6, 0.0f, true);
    }
    const RGB right_dark   = rgb(0.50f, 0.17f, 0.13f);
    const RGB right_bright = rgb(0.98f, 0.52f, 0.26f);
    draw_foliage_dome_3d(cam, env, ctx, v3(19.6f, rby + 7.6f, 7.6f), 4.8f, 3.1f, 3.6f, right_dark, right_bright, false, 0x801u);
    draw_foliage_dome_3d(cam, env, ctx, v3(16.2f, rby + 9.2f, 6.8f), 4.8f, 3.1f, 3.6f, right_dark, right_bright, false, 0x802u);
    draw_foliage_dome_3d(cam, env, ctx, v3(12.8f, rby + 8.1f, 7.0f), 3.9f, 2.5f, 3.0f, right_dark, right_bright, false, 0x803u);
    draw_foliage_dome_3d(cam, env, ctx, v3(17.6f, rby + 6.4f, 6.4f), 4.2f, 2.4f, 3.0f, right_dark, right_bright, false, 0x804u);
}

static void render_brazier_3d(const Renderer3D *cam, const SkyEnv *env, const FrameCtx *ctx) {
    static const char *STONE = ".:-=+8%#BM@";
    float by = terrain_height(BRAZIER_POS.x, BRAZIER_POS.z);

    /* Carved volcanic basalt pedestal & bowl */
    draw_shaded_sphere(cam, env, ctx, v3(BRAZIER_POS.x, by + 0.45f, BRAZIER_POS.z), 1.45f, 0.52f, 1.35f,
                       rgb(0.32f, 0.36f, 0.40f), STONE, 11, 0.0f, true);
    draw_shaded_sphere(cam, env, ctx, v3(BRAZIER_POS.x, by + 1.15f, BRAZIER_POS.z), 0.72f, 0.65f, 0.72f,
                       rgb(0.28f, 0.32f, 0.36f), STONE, 11, 0.0f, true);
    draw_shaded_sphere(cam, env, ctx, v3(BRAZIER_POS.x, by + 1.80f, BRAZIER_POS.z), 1.35f, 0.48f, 1.25f,
                       rgb(0.42f, 0.36f, 0.34f), STONE, 11, 0.08f, true);

    /* Glowing ember coal bed */
    draw_shaded_sphere(cam, env, ctx, v3(BRAZIER_POS.x, by + 2.15f, BRAZIER_POS.z), 0.95f, 0.28f, 0.85f,
                       rgb(1.00f, 0.48f, 0.14f), "*#@", 3, 0.85f, false);

    /* Dynamic rising 3D ASCII flame tongues */
    float t = ctx->time_sec;
    const char *fglyphs = "^*#@+~";
    for (int i = 0; i < 16; ++i) {
        float phase = (float)i * 0.73f;
        float life = fmodf(t * (2.6f + (float)(i % 3) * 0.55f) + phase, 1.0f);
        float ang = phase * 3.1f + sinf(t * 6.0f + phase) * 0.6f;
        float rad = (1.0f - life) * 0.78f;
        Vec3 fp = v3(
            BRAZIER_POS.x + cosf(ang) * rad + sinf(t * 4.5f + life * 4.0f) * 0.18f * ctx->wind_amp,
            by + 2.18f + life * 2.15f,
            BRAZIER_POS.z + sinf(ang) * rad * 0.6f
        );
        RGB fc = rgb_lerp(rgb(1.00f, 0.95f, 0.62f), rgb(0.95f, 0.32f, 0.08f), life);
        char gc = (life < 0.35f) ? '@' : (life < 0.68f ? '#' : fglyphs[(i + (int)(t * 8.0f)) % 6]);
        draw_3d_point_glyph(cam, fp, gc, fc, -0.2f);
    }
}

/* ~1,750 Individual 3D Swaying Grass Blades & Wildflowers with Physical SQL Trampling! */
static void render_grass_field_3d(const Renderer3D *cam, const SkyEnv *env,
                                  const FrameCtx *ctx, const DragonState *d) {
    float t = ctx->time_sec;

    /* Walk Z back-to-front across the ENTIRE sanctuary meadow (~2,960 ultra-fine serene micro-blades!) */
    for (int iz = 0; iz < 40; ++iz) {
        float wz_base = 12.8f - (float)iz * 0.36f;
        for (int ix = 0; ix < 74; ++ix) {
            uint32_t h = hash2i(ix, iz, 0x4242u);
            float jx = ((float)(h & 255u) / 255.0f - 0.5f) * 0.58f;
            float jz = ((float)((h >> 8) & 255u) / 255.0f - 0.5f) * 0.32f;

            float wx = -23.5f + (float)ix * 0.63f + jx;
            float wz = wz_base + jz;

            float bz = bank_z_at(wx);
            if (wz < bz + 0.25f) continue;
            /* Keep stone brazier base clear */
            float dbx = wx - BRAZIER_POS.x, dbz = wz - BRAZIER_POS.z;
            if (dbx * dbx + dbz * dbz < 2.2f) continue;
            /* Keep stepping stones mostly clear */
            float path_z = 3.2f + sinf(wx * 0.24f) * 1.8f;
            if (wx > -11.0f && wx < 9.5f && fabsf(wz - path_z) < 0.52f && sinf(wx * 1.45f) > 0.35f) continue;

            float wy = terrain_height(wx, wz);

            /* Gentle serene wind wave across the grass (noticeably stronger only in Breeze/Rain) */
            float gust = sinf(wx * 0.25f + wz * 0.16f - t * ctx->wind_speed) * ctx->wind_amp
                       + sinf(wx * 0.55f - wz * 0.25f - t * ctx->wind_speed * 1.5f) * (ctx->wind_amp * 0.30f);

            /* Physical grass trampling & cozy nest flattening around SQL! */
            float bend_x = gust;
            float height_scale = 1.0f;
            if (d->alive) {
                float ddx = wx - ctx->sql_wx;
                float ddz = wz - ctx->sql_wz;
                float dist2 = ddx * ddx + ddz * ddz;
                float trample_r = 2.5f * ctx->sql_scale;
                if (d->sleeping && d->stage != STAGE_EGG) {
                    trample_r = (d->stage == STAGE_BABY)  ? (2.15f * ctx->sql_scale) :
                                (d->stage == STAGE_YOUNG) ? (2.90f * ctx->sql_scale) :
                                                            (3.60f * ctx->sql_scale);
                }
                if (dist2 < trample_r * trample_r && dist2 > 0.01f) {
                    float dist = sqrtf(dist2);
                    float push = (1.0f - dist / trample_r);
                    bend_x += (ddx / dist) * push * 1.55f;
                    height_scale = lerpf(d->sleeping ? 0.28f : 0.35f, 1.0f, dist / trample_r);
                }
            }

            float blade_h = (0.72f + ((float)((h >> 16) & 63u) / 63.0f) * 0.72f) * height_scale;
            float sh = compute_ground_shadow(wx, wy, wz, env, ctx, d);
            RGB pt = compute_point_lights(v3(wx, wy + blade_h * 0.6f, wz), v3(0.0f, 1.0f, 0.0f), env, ctx);

            /* High-contrast chiaroscuro emerald grass (deep shadow ink vs bright jade/amber tips) */
            float tone = (float)((h >> 22) & 63u) / 63.0f;
            RGB grass_base = rgb_lerp(rgb(0.08f, 0.34f, 0.20f), rgb(0.32f, 0.80f, 0.44f), tone);
            float ndl = clampf(env->light_dir.y * 0.85f + 0.22f, 0.16f, 1.0f);
            RGB light = rgb_add(rgb_mul(env->ambient, 0.42f + 0.34f * sh),
                                rgb_add(rgb_mul(env->sun_col, ndl * sh * 1.12f), pt));
            RGB col_base = rgb_tint(grass_base, rgb_mul(light, 0.68f));
            RGB col_tip  = rgb_tint(rgb_lerp(grass_base, rgb(0.58f, 0.96f, 0.62f), 0.38f), rgb_mul(light, 1.22f));

            /* Pick real bent blade ASCII glyph from continuous wind/trample lean */
            char ch_stem = (bend_x < -0.26f) ? '\\' : ((bend_x > 0.26f) ? '/' : '|');
            char ch_tip  = (height_scale < 0.55f) ? ',' :
                           ((bend_x < -0.35f) ? '\\' : ((bend_x > 0.35f) ? '/' : ((h & 1u) ? '\'' : '|')));

            /* Wildflower blossoms swaying on tall stems! */
            bool is_flower = ((h % 19u) == 0 && height_scale > 0.72f);
            if (is_flower) {
                bool warm_fl = ((h & 3u) == 0);
                RGB fbase = warm_fl ? rgb(1.00f, 0.78f, 0.36f) : rgb(0.95f, 0.98f, 0.96f);
                col_tip = rgb_tint(fbase, rgb_add(rgb_mul(light, 1.18f), rgb(0.12f, 0.12f, 0.12f)));
                ch_tip = (h % 3u == 0) ? 'o' : '*';
            }

            /* Project base stem & bent swaying tip into Z-buffer */
            Vec3 p_base = v3(wx, wy + blade_h * 0.35f, wz);
            Vec3 p_tip  = v3(wx + bend_x * 0.46f, wy + blade_h, wz);

            float sx0, sy0, cz0, sx1, sy1, cz1;
            if (project_3d(cam, p_base, &sx0, &sy0, &cz0)) {
                put_px((int)lroundf(sx0), (int)lroundf(sy0), cz0, ch_stem, col_base);
            }
            if (project_3d(cam, p_tip, &sx1, &sy1, &cz1)) {
                put_px((int)lroundf(sx1), (int)lroundf(sy1), cz1 - 0.04f, ch_tip, col_tip);
            }
        }
    }
}

/* ---------- Pass 2b: ARTICULATED 3D DRAGON ("SQL") + GUCCI ACCESSORIES ---------- */

static void draw_3d_wing(const Renderer3D *cam, const SkyEnv *env, const FrameCtx *ctx,
                         Vec3 shoulder, Vec3 fwd, Vec3 right_side, float scale,
                         float flap_angle, RGB bone_col, RGB memb_col) {
    /* 2-joint articulated 3D dragon wing: shoulder -> elbow crest -> 3 radiating finger tips */
    float cf = cosf(flap_angle);
    float sf = sinf(flap_angle);
    float cf2 = cosf(flap_angle - 0.38f);
    float sf2 = sinf(flap_angle - 0.38f);

    Vec3 elbow = v3_add(shoulder, v3_add(
        v3_mul(right_side, 1.55f * scale * cf),
        v3_add(v3(0.0f, 1.45f * scale * sf + 0.55f * scale, 0.0f),
               v3_mul(fwd, 0.35f * scale))
    ));

    Vec3 tip_outer = v3_add(elbow, v3_add(
        v3_mul(right_side, 2.35f * scale * cf2),
        v3_add(v3(0.0f, 1.40f * scale * sf2 + 0.25f * scale, 0.0f),
               v3_mul(fwd, -0.55f * scale))
    ));
    Vec3 tip_mid = v3_add(elbow, v3_add(
        v3_mul(right_side, 1.50f * scale * cf2),
        v3_add(v3(0.0f, 0.35f * scale * sf2 - 0.45f * scale, 0.0f),
               v3_mul(fwd, -1.35f * scale))
    ));
    Vec3 root_back = v3_add(shoulder, v3_add(v3_mul(fwd, -1.45f * scale), v3(0.0f, -0.25f * scale, 0.0f)));

    /* Fill articulated translucent 3D wing membrane (higher-res 14x10 rasterization for 216x76!) */
    for (int iu = 0; iu <= 14; ++iu) {
        float u = (float)iu / 14.0f;
        Vec3 edge_top = v3_add(v3_mul(elbow, 1.0f - u), v3_mul(tip_outer, u));
        Vec3 edge_bot = v3_add(v3_mul(root_back, 1.0f - u), v3_mul(tip_mid, u));
        for (int iv = 0; iv <= 10; ++iv) {
            float v = (float)iv / 10.0f;
            Vec3 p = v3_add(v3_mul(edge_top, 1.0f - v), v3_mul(edge_bot, v));
            if (iu <= 7) {
                Vec3 p_in = v3_add(v3_mul(shoulder, 1.0f - v), v3_mul(edge_top, v));
                p_in = v3_add(v3_mul(p_in, 1.0f - u * 0.5f), v3_mul(root_back, u * 0.5f));
                float sx, sy, cz;
                if (project_3d(cam, p_in, &sx, &sy, &cz)) {
                    int ix = (int)lroundf(sx), iy = (int)lroundf(sy);
                    Vec3 nrm = v3_norm(v3(0.0f, 0.85f, -0.5f));
                    float ndl = powf(clampf(v3_dot(nrm, env->light_dir), 0.16f, 1.0f), 1.25f);
                    RGB pt = compute_point_lights(p_in, nrm, env, ctx);
                    RGB c = rgb_tint(memb_col, rgb_add(rgb_mul(env->ambient, 0.52f),
                                                       rgb_add(rgb_mul(env->sun_col, ndl * 1.05f), pt)));
                    put_px(ix, iy, cz, ((iu + iv) & 1) ? '%' : '/', c);
                }
            }
            float sx, sy, cz;
            if (project_3d(cam, p, &sx, &sy, &cz)) {
                int ix = (int)lroundf(sx), iy = (int)lroundf(sy);
                Vec3 nrm = v3_norm(v3(0.15f * sf, 0.82f, -0.52f));
                float ndl = powf(clampf(v3_dot(nrm, env->light_dir), 0.14f, 1.0f), 1.25f);
                RGB pt = compute_point_lights(p, nrm, env, ctx);
                RGB c = rgb_tint(memb_col, rgb_add(rgb_mul(env->ambient, 0.48f),
                                                   rgb_add(rgb_mul(env->sun_col, ndl * 1.08f), pt)));
                char mch = pick_foliage_glyph(clampf(ndl * 0.65f + (1.0f - v) * 0.30f, 0.08f, 0.85f),
                                              hash2i(ix, iy, 0x9F1u));
                put_px(ix, iy, cz, mch, c);
            }
        }
    }

    /* Crisp sculpted leading-edge wing arm + 3 arched finger bone ribs */
    Vec3 tip_in = v3_add(v3_mul(root_back, 0.45f), v3_mul(tip_mid, 0.55f));
    for (int i = 0; i <= 10; ++i) {
        float u = (float)i / 10.0f;
        Vec3 b1 = v3_add(v3_mul(shoulder, 1.0f - u), v3_mul(elbow, u));
        Vec3 b2 = v3_add(v3_mul(elbow, 1.0f - u), v3_mul(tip_outer, u));
        Vec3 b3 = v3_add(v3_mul(elbow, 1.0f - u), v3_mul(tip_mid, u));
        Vec3 b4 = v3_add(v3_mul(elbow, 1.0f - u), v3_mul(tip_in, u));
        draw_shaded_sphere(cam, env, ctx, b1, 0.25f * scale, 0.23f * scale, 0.25f * scale, bone_col, NULL, 0, 0.14f, true);
        draw_shaded_sphere(cam, env, ctx, b2, 0.21f * scale, 0.19f * scale, 0.21f * scale, bone_col, NULL, 0, 0.14f, true);
        draw_3d_point_glyph(cam, b3, (i & 1) ? '#' : 'W', rgb_mul(bone_col, 0.96f), -0.08f);
        draw_3d_point_glyph(cam, b4, (i & 1) ? '+' : '%', rgb_mul(bone_col, 0.84f), -0.06f);
    }
}

/* Sculpted folded 3D dragon wing draped snugly along the sleeping back/flank */
static void draw_folded_wing_3d(const Renderer3D *cam, const SkyEnv *env, const FrameCtx *ctx,
                                Vec3 shoulder, Vec3 back_dir, Vec3 out_dir,
                                float len, float arch_h, float drape_h,
                                RGB bone_col, RGB memb_col, float sc) {
    Vec3 p_sh    = shoulder;
    Vec3 p_elbow = v3_add(shoulder, v3_add(v3_mul(back_dir, len * 0.36f),
                                           v3_add(v3(0.0f, arch_h, 0.0f), v3_mul(out_dir, 0.24f * sc))));
    Vec3 p_tip   = v3_add(shoulder, v3_add(v3_mul(back_dir, len),
                                           v3_add(v3(0.0f, -drape_h * 0.14f, 0.0f), v3_mul(out_dir, 0.16f * sc))));
    Vec3 p_hem   = v3_add(shoulder, v3_add(v3_mul(back_dir, len * 0.48f),
                                           v3_add(v3(0.0f, -drape_h, 0.0f), v3_mul(out_dir, 0.44f * sc))));
    Vec3 p_root  = v3_add(shoulder, v3_add(v3(0.0f, -drape_h * 0.52f, 0.0f), v3_mul(out_dir, 0.28f * sc)));

    /* Dense tucked leathery membrane rasterization */
    for (int iu = 0; iu <= 14; ++iu) {
        Vec3 edge_top, edge_bot;
        if (iu <= 6) {
            float u = (float)iu / 6.0f;
            edge_top = v3_add(v3_mul(p_sh, 1.0f - u), v3_mul(p_elbow, u));
            edge_bot = v3_add(v3_mul(p_root, 1.0f - u), v3_mul(p_hem, u));
        } else {
            float u = (float)(iu - 6) / 8.0f;
            edge_top = v3_add(v3_mul(p_elbow, 1.0f - u), v3_mul(p_tip, u));
            edge_bot = v3_add(v3_mul(p_hem, 1.0f - u), v3_mul(p_tip, u));
        }
        for (int iv = 0; iv <= 8; ++iv) {
            float v = (float)iv / 8.0f;
            Vec3 p = v3_add(v3_mul(edge_top, 1.0f - v), v3_mul(edge_bot, v));
            float sx, sy, cz;
            if (project_3d(cam, p, &sx, &sy, &cz)) {
                int ix = (int)lroundf(sx), iy = (int)lroundf(sy);
                Vec3 nrm = v3_norm(v3(out_dir.x * 0.45f, 0.72f - v * 0.35f, out_dir.z * 0.45f - 0.35f));
                float ndl = powf(clampf(v3_dot(nrm, env->light_dir), 0.14f, 1.0f), 1.25f);
                RGB pt = compute_point_lights(p, nrm, env, ctx);
                RGB c = rgb_tint(memb_col, rgb_add(rgb_mul(env->ambient, 0.48f),
                                                   rgb_add(rgb_mul(env->sun_col, ndl * 1.08f), pt)));
                char mch = pick_foliage_glyph(clampf(ndl * 0.62f + (1.0f - v) * 0.30f, 0.08f, 0.88f),
                                              hash2i(ix, iy, 0xA3Du));
                put_px(ix, iy, cz, mch, c);
            }
        }
    }

    /* Folded leading-edge wing bone crest + tucked finger ribs */
    Vec3 p_mid_hem = v3_add(v3_mul(p_hem, 0.55f), v3_mul(p_tip, 0.45f));
    for (int i = 0; i <= 9; ++i) {
        float u = (float)i / 9.0f;
        Vec3 b1 = v3_add(v3_mul(p_sh, 1.0f - u), v3_mul(p_elbow, u));
        Vec3 b2 = v3_add(v3_mul(p_elbow, 1.0f - u), v3_mul(p_tip, u));
        Vec3 r1 = v3_add(v3_mul(p_elbow, 1.0f - u), v3_mul(p_hem, u));
        Vec3 r2 = v3_add(v3_mul(p_elbow, 1.0f - u), v3_mul(p_mid_hem, u));
        draw_shaded_sphere(cam, env, ctx, b1, 0.22f * sc, 0.20f * sc, 0.22f * sc, bone_col, NULL, 0, 0.14f, true);
        draw_shaded_sphere(cam, env, ctx, b2, (0.20f - 0.08f * u) * sc, (0.18f - 0.07f * u) * sc,
                           (0.20f - 0.08f * u) * sc, bone_col, NULL, 0, 0.14f, true);
        draw_3d_point_glyph(cam, r1, (i & 1) ? '#' : 'W', rgb_mul(bone_col, 0.92f), -0.09f);
        draw_3d_point_glyph(cam, r2, (i & 1) ? '+' : '%', rgb_mul(bone_col, 0.84f), -0.07f);
    }
}

/* Crisp glowing sleep z/Z glyph with soft 4-neighbor contrast halo (readable day & night!) */
static void draw_glowing_sleep_glyph(const Renderer3D *cam, Vec3 p, char ch, RGB col, float halo_dim) {
    float sx, sy, cz;
    if (!project_3d(cam, p, &sx, &sy, &cz)) return;
    int ix = (int)lroundf(sx);
    int iy = (int)lroundf(sy);
    if (ix < 1 || ix >= R3D_W - 1 || iy < 1 || iy >= R3D_H - 1) return;

    static const int dx[4] = {-1, 1, 0, 0};
    static const int dy[4] = {0, 0, -1, 1};
    for (int k = 0; k < 4; ++k) {
        Cell *nb = &g_fb[iy + dy[k]][ix + dx[k]];
        nb->r = (uint8_t)((float)nb->r * halo_dim);
        nb->g = (uint8_t)((float)nb->g * halo_dim);
        nb->b = (uint8_t)((float)nb->b * halo_dim);
    }
    Cell *c = &g_fb[iy][ix];
    c->ch = ch;
    c->r = to_u8(col.r);
    c->g = to_u8(col.g);
    c->b = to_u8(col.b);
    c->depth = cz - 0.85f;
}

/* Shared 3D Gucci-Inspired Accessories (adapted cleanly for both awake & sleeping SQL!) */
static void render_dragon_accessories_3d(const Renderer3D *cam, const SkyEnv *env,
                                         const FrameCtx *ctx, const DragonState *d,
                                         Vec3 head, Vec3 neck_mid, Vec3 chest,
                                         Vec3 fwd, Vec3 right, float sc, bool asleep) {
    float t = ctx->time_sec;
    if (d->accessory_equipped == ACC_NONE) return;

    if (d->accessory_equipped == ACC_SCARF) {
        /* Thick, vibrant Forest-Green / Heritage-Crimson / Radiant Gold Striped Scarf + monogram tail */
        RGB g_grn = rgb(0.14f, 0.92f, 0.56f);
        RGB g_red = rgb(1.00f, 0.24f, 0.32f);
        RGB g_gld = rgb(1.00f, 0.88f, 0.34f);
        float collar_r = asleep ? 0.84f : 0.92f;
        for (int i = -6; i <= 6; ++i) {
            float a = (float)i * 0.42f;
            Vec3 sp = v3_add(neck_mid, v3(cosf(a) * collar_r * sc, (asleep ? 0.08f : 0.16f) * sc,
                                          sinf(a) * collar_r * sc));
            RGB col = (abs(i) <= 1) ? g_red : ((abs(i) == 3 || abs(i) == 4) ? g_gld : g_grn);
            draw_shaded_sphere(cam, env, ctx, sp, 0.36f * sc, 0.32f * sc, 0.36f * sc, col, "=#@", 3, 0.58f, false);
        }
        /* Bold trailing Gucci ribbon (draped calmly across the grass when asleep!) */
        for (int k = 1; k <= 7; ++k) {
            float u = (float)k / 7.0f;
            float fl = asleep
                ? sinf(t * 1.35f - u * 1.4f) * 0.06f * sc
                : sinf(t * (2.4f + ctx->wind_speed * 0.7f) - u * 2.4f) * (0.20f + 0.18f * ctx->wind_amp) * sc;
            Vec3 tp;
            if (asleep) {
                tp = v3_add(neck_mid, v3_add(
                    v3_mul(fwd, -(0.20f + u * 1.45f) * sc),
                    v3(fl, (-0.18f - 0.30f * u) * sc, -(0.65f + u * 0.55f) * sc)
                ));
            } else {
                tp = v3_add(neck_mid, v3_add(
                    v3_mul(fwd, -(0.45f + u * 2.15f) * sc),
                    v3_add(v3_mul(right, 0.75f * sc + fl), v3(0.0f, (-0.10f - 0.35f * u) * sc, 0.0f))
                ));
            }
            RGB col = (k % 3 == 0) ? g_red : ((k == 4 || k == 5) ? g_gld : g_grn);
            draw_shaded_sphere(cam, env, ctx, tp, 0.30f * sc, 0.26f * sc, 0.28f * sc, col, "=#@", 3, 0.55f, false);
            if (k == 4 || k == 5) {
                draw_3d_point_glyph(cam, v3_add(tp, v3(0.0f, 0.0f, -0.35f * sc)), 'G', g_gld, -0.55f);
            }
        }
    } else if (d->accessory_equipped == ACC_SHADES) {
        /* Bold oversized luxury gold-framed shades resting cleanly across SQL's brow/snout */
        RGB gld  = rgb(1.00f, 0.88f, 0.32f);
        RGB lens = rgb(0.05f, 0.08f, 0.12f);
        RGB glnt = rgb(0.95f, 0.98f, 1.00f);
        Vec3 glass_c = asleep
            ? v3_add(head, v3_add(v3_mul(fwd, 0.58f * sc), v3(0.0f, 0.12f * sc, -0.68f * sc)))
            : v3_add(head, v3_add(v3_mul(fwd, 0.90f * sc), v3(0.0f, 0.20f * sc, -0.55f * sc)));
        Vec3 span = asleep ? v3_norm(v3(0.88f, 0.0f, (fwd.x >= 0.0f ? 0.32f : -0.32f))) : right;
        float lens_sc = asleep ? 0.88f : 1.0f;
        for (int side = -1; side <= 1; side += 2) {
            Vec3 lc = v3_add(glass_c, v3_mul(span, (float)side * 0.54f * sc * lens_sc));
            draw_shaded_sphere(cam, env, ctx, lc, 0.52f * sc * lens_sc, 0.38f * sc * lens_sc, 0.34f * sc * lens_sc,
                               gld, "=#@", 3, 0.68f, false);
            draw_shaded_sphere(cam, env, ctx, v3_add(lc, v3(0.0f, 0.0f, -0.18f * sc)),
                               0.36f * sc * lens_sc, 0.25f * sc * lens_sc, 0.22f * sc * lens_sc,
                               lens, "###", 3, 0.0f, false);
            draw_3d_point_glyph(cam, v3_add(lc, v3(0.11f * sc, 0.08f * sc, -0.45f * sc)), '/', glnt, -0.65f);
        }
        draw_shaded_sphere(cam, env, ctx, glass_c, 0.30f * sc * lens_sc, 0.15f * sc * lens_sc, 0.26f * sc * lens_sc,
                           gld, "=#@", 3, 0.72f, false);
    } else if (d->accessory_equipped == ACC_BUCKET) {
        /* Large, sculpted cream-gold Luxury Bucket Hat with emerald-crimson Gucci stripe & GG crest */
        RGB cream = rgb(0.96f, 0.85f, 0.58f);
        RGB g_grn = rgb(0.14f, 0.88f, 0.52f);
        RGB g_red = rgb(1.00f, 0.24f, 0.32f);
        RGB g_gld = rgb(1.00f, 0.90f, 0.40f);
        float hat_y = asleep ? 0.86f : 1.05f;
        float hsc   = asleep ? (sc * 0.92f) : sc;
        Vec3 hat_c = v3_add(head, v3(0.0f, hat_y * sc, 0.0f));
        draw_shaded_sphere(cam, env, ctx, v3_add(hat_c, v3(0.0f, 0.26f * hsc, 0.0f)),
                           1.20f * hsc, 0.60f * hsc, 1.16f * hsc, cream, "oG#@", 4, 0.40f, true);
        draw_shaded_sphere(cam, env, ctx, v3_add(hat_c, v3(0.0f, -0.04f * hsc, 0.0f)),
                           1.30f * hsc, 0.25f * hsc, 1.26f * hsc, g_grn, "=#@", 3, 0.55f, false);
        draw_shaded_sphere(cam, env, ctx, v3_add(hat_c, v3(0.0f, -0.04f * hsc, -0.10f * hsc)),
                           1.32f * hsc, 0.13f * hsc, 1.26f * hsc, g_red, "=#@", 3, 0.60f, false);
        draw_shaded_sphere(cam, env, ctx, v3_add(hat_c, v3(0.0f, -0.25f * hsc, 0.0f)),
                           1.64f * hsc, 0.22f * hsc, 1.56f * hsc, cream, "=#o@", 4, 0.35f, true);
        draw_3d_point_glyph(cam, v3_add(hat_c, v3(-0.18f * hsc, 0.12f * hsc, -1.25f * hsc)), 'G', g_gld, -0.65f);
        draw_3d_point_glyph(cam, v3_add(hat_c, v3( 0.18f * hsc, 0.12f * hsc, -1.25f * hsc)), 'G', g_gld, -0.65f);
    } else if (d->accessory_equipped == ACC_CHAIN) {
        /* Heavy sculpted Golden Cuban-Link Chain draped visibly with glowing [GG] medallion */
        RGB gld    = rgb(1.00f, 0.88f, 0.32f);
        RGB bright = rgb(1.00f, 0.97f, 0.68f);
        Vec3 anchor = asleep ? v3_add(v3_mul(neck_mid, 0.55f), v3_mul(chest, 0.45f)) : chest;
        Vec3 span   = asleep ? v3(1.0f, 0.0f, 0.0f) : right;
        for (int i = -5; i <= 5; ++i) {
            float u = (float)i / 5.0f;
            Vec3 cp;
            if (asleep) {
                cp = v3_add(anchor, v3(u * 0.92f * sc, (0.28f - (1.0f - u * u) * 0.48f) * sc, -0.88f * sc));
            } else {
                cp = v3_add(anchor, v3_add(
                    v3_mul(fwd, 0.92f * sc),
                    v3_add(v3_mul(span, u * 1.22f * sc),
                           v3(0.0f, (0.48f - (1.0f - u * u) * 0.82f) * sc, -0.58f * sc))
                ));
            }
            draw_shaded_sphere(cam, env, ctx, cp, 0.26f * sc, 0.24f * sc, 0.26f * sc,
                               (i % 2 == 0) ? gld : bright, "oO#@", 4, 0.65f, false);
        }
        Vec3 med = asleep
            ? v3_add(anchor, v3(0.0f, -0.26f * sc, -1.04f * sc))
            : v3_add(anchor, v3_add(v3_mul(fwd, 1.02f * sc), v3(0.0f, -0.45f * sc, -0.78f * sc)));
        draw_shaded_sphere(cam, env, ctx, med, 0.52f * sc, 0.52f * sc, 0.36f * sc, gld, "*#@", 3, 0.72f, false);
        draw_3d_point_glyph(cam, v3_add(med, v3(-0.15f * sc, 0.0f, -0.42f * sc)), 'G', rgb(0.14f, 0.88f, 0.50f), -0.65f);
        draw_3d_point_glyph(cam, v3_add(med, v3( 0.15f * sc, 0.0f, -0.42f * sc)), 'G', rgb(1.00f, 0.26f, 0.34f), -0.65f);
    } else if (d->accessory_equipped == ACC_CROWN) {
        /* Grand Sovereign Gold Crown in a true 3D curved circlet (readable from every angle!) */
        RGB gld = rgb(1.00f, 0.88f, 0.30f);
        RGB emr = rgb(0.18f, 0.96f, 0.58f);
        RGB rub = rgb(1.00f, 0.25f, 0.34f);
        float hover = asleep ? (sinf(t * 1.35f) * 0.03f * sc) : (sinf(t * 2.4f) * 0.10f * sc);
        float c_y   = asleep ? 0.96f : 1.22f;
        float csc   = asleep ? (sc * 0.92f) : sc;
        Vec3 cr_c   = v3_add(head, v3(0.0f, c_y * sc + hover, 0.0f));
        for (int i = -4; i <= 4; ++i) {
            float a = (float)i * 0.36f;
            Vec3 p = v3_add(cr_c, v3(sinf(a) * 1.12f * csc, 0.0f, -cosf(a) * 0.75f * csc));
            RGB bcol = (i == 0) ? emr : ((abs(i) == 2) ? rub : gld);
            draw_shaded_sphere(cam, env, ctx, p, 0.28f * csc, 0.28f * csc, 0.28f * csc, bcol, "=#@", 3, 0.72f, false);
            if (i % 2 == 0) {
                float sp_h = (i == 0) ? 0.90f : ((abs(i) == 2) ? 0.70f : 0.52f);
                draw_shaded_sphere(cam, env, ctx, v3_add(p, v3(0.0f, sp_h * 0.55f * csc, 0.0f)),
                                   0.23f * csc, 0.30f * csc, 0.23f * csc, gld, "#@^", 3, 0.74f, false);
                draw_shaded_sphere(cam, env, ctx, v3_add(p, v3(0.0f, sp_h * csc, 0.0f)),
                                   0.19f * csc, 0.19f * csc, 0.19f * csc, (i == 0) ? emr : gld, "*^@", 3, 0.85f, false);
            }
        }
        int star_n = asleep ? 2 : 3;
        float orb_spd = asleep ? 0.85f : 1.80f;
        for (int s = 0; s < star_n; ++s) {
            float a = t * orb_spd + (float)s * (6.28318f / (float)star_n);
            Vec3 sp = v3_add(cr_c, v3(cosf(a) * 1.48f * csc, 0.45f * csc + sinf(a * 2.0f) * 0.18f * csc,
                                      sinf(a) * 0.95f * csc));
            draw_3d_point_glyph(cam, sp, '*', gld, -0.60f);
        }
    }
}

static void render_dragon_3d(const Renderer3D *cam, const SkyEnv *env,
                             const FrameCtx *ctx, const DragonState *d) {
    static const char *BELLY_RAMP = ":=+o*8#B";
    float t = ctx->time_sec;
    memset(g_dragon_mask, 0, sizeof(g_dragon_mask));
    g_marking_dragon = true;

    Vec3 base = v3(ctx->sql_wx, ctx->sql_wy, ctx->sql_wz);

    /* Departed memorial wisp */
    if (!d->alive) {
        for (int i = 0; i < 18; ++i) {
            float a = t * 1.4f + (float)i * 0.7f;
            float r = 0.6f + 0.5f * sinf(a * 1.3f);
            Vec3 p = v3(base.x + cosf(a) * r, base.y + 1.2f + ((float)i * 0.18f) + sinf(t * 2.0f + i) * 0.25f,
                        base.z + sinf(a) * r * 0.6f);
            draw_3d_point_glyph(cam, p, (i % 3 == 0) ? '*' : ((i & 1) ? '+' : '.'),
                                rgb(0.88f, 0.92f, 1.00f), -0.1f);
        }
        g_marking_dragon = false;
        return;
    }

    /* STAGE 0: SCULPTED 3D SCALED DRAGON EGG IN WARM MOSS NEST */
    if (d->stage == STAGE_EGG) {
        /* Stone & moss nest ring */
        for (int i = 0; i < 12; ++i) {
            float a = (float)i * (6.28318f / 12.0f);
            draw_shaded_sphere(cam, env, ctx,
                               v3(base.x + cosf(a) * 1.75f, base.y + 0.25f, base.z + sinf(a) * 1.25f),
                               0.55f, 0.35f, 0.50f, rgb(0.28f, 0.42f, 0.30f), ":%#@", 4, 0.0f, true);
        }
        float wobble = sinf(t * 3.8f) * (sinf(t * 0.9f) > 0.3f ? 0.28f : 0.05f);
        Vec3 ec = v3(base.x + wobble * 0.4f, base.y + 1.75f, base.z);
        draw_shaded_sphere(cam, env, ctx, ec, 1.48f, 1.98f, 1.48f,
                           rgb(0.84f, 0.94f, 0.88f), NULL, 0, 0.18f, true);
        /* Pulsating golden inner dragon runes wrapping the egg shell */
        float glow = 0.55f + 0.45f * sinf(t * 3.2f);
        RGB rune_col = rgb(1.0f * glow, 0.82f * glow, 0.32f * glow);
        for (int k = -3; k <= 3; ++k) {
            float a = (float)k * 0.42f + t * 0.5f;
            Vec3 rp = v3(ec.x + sinf(a) * 1.38f, ec.y + sinf(a * 2.0f) * 0.55f, ec.z - cosf(a) * 1.40f);
            draw_3d_point_glyph(cam, rp, (k % 2 == 0) ? '@' : '*', rune_col, -0.25f);
        }
        g_marking_dragon = false;
        apply_dragon_silhouette_cutout();
        return;
    }

    /* === STAGE 1 (BABY), STAGE 2 (YOUNG), STAGE 3 (ADULT) ARTICULATED 3D DRAGON === */
    float sc = ctx->sql_scale;
    float yaw = ctx->sql_yaw;

    /* Dragon colorway by variant / health */
    RGB body_col  = rgb(0.78f, 0.92f, 0.85f);  /* luminous silver-jade default */
    RGB belly_col = rgb(0.55f, 0.86f, 0.72f);
    RGB wing_col  = rgb(0.32f, 0.68f, 0.58f);
    RGB horn_col  = rgb(0.96f, 0.84f, 0.52f);
    RGB eye_col   = rgb(1.00f, 0.88f, 0.36f);

    if (d->variant == VARIANT_GOLD) {
        body_col  = rgb(0.98f, 0.84f, 0.52f);
        belly_col = rgb(1.00f, 0.94f, 0.74f);
        wing_col  = rgb(0.84f, 0.56f, 0.24f);
        horn_col  = rgb(1.00f, 0.96f, 0.80f);
    } else if (d->variant == VARIANT_WILD) {
        body_col  = rgb(0.40f, 0.88f, 0.62f);
        belly_col = rgb(0.76f, 0.96f, 0.76f);
        wing_col  = rgb(0.20f, 0.58f, 0.44f);
    } else if (d->variant == VARIANT_MIST) {
        body_col  = rgb(0.76f, 0.88f, 0.98f);
        belly_col = rgb(0.88f, 0.95f, 1.00f);
        wing_col  = rgb(0.45f, 0.64f, 0.86f);
        eye_col   = rgb(0.56f, 0.92f, 1.00f);
    }
    if (d->sick) {
        body_col = rgb_lerp(body_col, rgb(0.68f, 0.60f, 0.80f), 0.55f);
    }

    /* === STAGE-ADAPTED 3D SLEEPING POSTURES IN PLACE (BABY / YOUNG / ADULT) === */
    if (d->sleeping) {
        float dir = (d->facing >= 0) ? 1.0f : -1.0f;
        /* Camera-friendly orthonormal sleeping frame: s_cam ALWAYS faces viewer (-Z)! */
        Vec3 s_fwd   = v3_norm(v3(dir * 0.92f, 0.0f, -0.38f));
        Vec3 s_back  = v3_mul(s_fwd, -1.0f);
        Vec3 s_cam   = v3_norm(v3(-dir * 0.38f, 0.0f, -0.92f));
        Vec3 s_far   = v3_mul(s_cam, -1.0f);
        Vec3 s_right = v3(-s_fwd.z, 0.0f, s_fwd.x);

        float br_wave = sinf(t * 1.35f); /* calm slow sleep breathing */
        float br = br_wave * 0.09f * sc;

        Vec3 s_chest = base;
        Vec3 s_neck  = base;
        Vec3 s_head  = base;
        Vec3 s_snout = base;

        if (d->stage == STAGE_BABY) {
            /* --- POSTURE 1: BÉBÉ DRAGONNET — Petite boule cocon compacte & mignonne --- */
            for (int i = 0; i < 6; ++i) {
                float u = (float)i / 5.0f;
                float a = -0.35f + u * 3.15f;
                Vec3 cp = v3_add(base, v3_add(
                    v3_mul(s_fwd, cosf(a) * 0.86f * sc),
                    v3_add(v3_mul(s_far, sinf(a) * 0.72f * sc), v3(0.0f, (0.64f + br * (0.65f + 0.45f * sinf(u * 3.14f))) * sc, 0.0f))
                ));
                float r = (0.76f - 0.14f * fabsf(u - 0.45f)) * sc;
                draw_shaded_sphere(cam, env, ctx, cp, r * 1.08f, r * 0.86f, r, body_col, NULL, 0, 0.15f, true);
            }
            s_chest = v3_add(base, v3_add(v3_mul(s_fwd, 0.25f * sc), v3_add(v3_mul(s_cam, 0.22f * sc), v3(0.0f, (0.68f + br) * sc, 0.0f))));
            /* Soft cozy belly tuck visible facing camera */
            draw_shaded_sphere(cam, env, ctx, v3_add(base, v3_add(v3_mul(s_cam, 0.45f * sc), v3(0.0f, (0.48f + br * 0.5f) * sc, 0.0f))),
                               0.72f * sc, 0.46f * sc, 0.62f * sc, belly_col, BELLY_RAMP, 8, 0.15f, true);

            /* Tiny tucked front paws right under baby's chin */
            for (int side = -1; side <= 1; side += 2) {
                Vec3 paw = v3_add(base, v3_add(v3_mul(s_fwd, (0.72f + (float)side * 0.14f) * sc),
                                               v3_add(v3_mul(s_cam, (0.62f - (float)side * 0.20f) * sc), v3(0.0f, 0.28f * sc, 0.0f))));
                draw_shaded_sphere(cam, env, ctx, paw, 0.30f * sc, 0.22f * sc, 0.30f * sc, horn_col, NULL, 0, 0.12f, true);
            }

            /* Tight baby tail curling snug around front with glowing ember nightlight near snout */
            for (int s = 1; s <= 6; ++s) {
                float u = (float)s / 6.0f;
                float a = 2.65f + u * 2.45f;
                Vec3 tp = v3_add(base, v3_add(
                    v3_mul(s_fwd, cosf(a) * 1.18f * sc),
                    v3_add(v3_mul(s_far, sinf(a) * 1.02f * sc), v3(0.0f, (0.38f + 0.08f * sinf(u * 3.14f)) * sc, 0.0f))
                ));
                float r = lerpf(0.46f, 0.20f, u) * sc;
                draw_shaded_sphere(cam, env, ctx, tp, r, r * 0.85f, r, body_col, NULL, 0, 0.13f, true);
                if (s == 6) {
                    draw_shaded_sphere(cam, env, ctx, tp, 0.34f * sc, 0.28f * sc, 0.34f * sc,
                                       rgb(1.00f, 0.74f, 0.28f), "*#@", 3, 0.65f, false);
                }
            }

            /* Cute small folded cocoon wing hugging baby's round back */
            Vec3 w_sh = v3_add(base, v3_add(v3_mul(s_fwd, 0.18f * sc), v3_add(v3_mul(s_cam, 0.12f * sc), v3(0.0f, (1.06f + br * 1.2f) * sc, 0.0f))));
            draw_folded_wing_3d(cam, env, ctx, w_sh, s_back, s_cam, 1.38f * sc, 0.56f * sc + br * 0.6f, 0.52f * sc,
                                body_col, wing_col, sc * 0.88f);

            /* Oversized adorable resting baby head tucked snugly on paws */
            s_neck  = v3_add(base, v3_add(v3_mul(s_fwd, 0.45f * sc), v3_add(v3_mul(s_cam, 0.30f * sc), v3(0.0f, (0.76f + br * 0.5f) * sc, 0.0f))));
            s_head  = v3_add(base, v3_add(v3_mul(s_fwd, 0.78f * sc), v3_add(v3_mul(s_cam, 0.48f * sc), v3(0.0f, (0.90f + br * 0.45f) * sc, 0.0f))));
            s_snout = v3_add(s_head, v3_add(v3_mul(s_fwd, 0.62f * sc), v3(0.0f, -0.14f * sc, 0.0f)));
            draw_shaded_sphere(cam, env, ctx, s_head, 0.90f * sc, 0.76f * sc, 0.86f * sc, body_col, NULL, 0, 0.18f, true);
            draw_shaded_sphere(cam, env, ctx, s_snout, 0.46f * sc, 0.30f * sc, 0.46f * sc, body_col, NULL, 0, 0.17f, true);

            /* Tiny 3-step baby horn buds */
            for (int side = -1; side <= 1; side += 2) {
                for (int k = 1; k <= 3; ++k) {
                    float u = (float)k / 3.0f;
                    Vec3 hp = v3_add(s_head, v3_add(
                        v3_mul(s_right, (float)side * (0.38f + u * 0.25f) * sc),
                        v3_add(v3(0.0f, (0.52f + u * 0.44f) * sc, 0.0f), v3_mul(s_back, (0.18f + u * 0.40f) * sc))
                    ));
                    draw_shaded_sphere(cam, env, ctx, hp, (0.20f - u * 0.08f) * sc, (0.20f - u * 0.08f) * sc,
                                       (0.20f - u * 0.08f) * sc, horn_col, "*#@", 3, 0.18f, true);
                }
            }
        } else if (d->stage == STAGE_YOUNG) {
            /* --- POSTURE 2: JEUNE DRAGONNET — Lové de profil, allongé et élégant --- */
            s_chest   = v3_add(base, v3_add(v3_mul(s_fwd,  0.65f * sc), v3(0.0f, (0.82f + br * 1.1f) * sc, 0.0f)));
            Vec3 mid  = v3_add(base, v3_add(v3_mul(s_fwd, -0.32f * sc), v3(0.0f, (0.86f + br * 1.35f) * sc, 0.0f)));
            Vec3 hip  = v3_add(base, v3_add(v3_mul(s_fwd, -1.32f * sc), v3(0.0f, (0.76f + br * 0.55f) * sc, 0.0f)));
            draw_shaded_sphere(cam, env, ctx, s_chest, 0.98f * sc, (0.82f + br * 0.35f) * sc, 0.94f * sc, body_col, NULL, 0, 0.16f, true);
            draw_shaded_sphere(cam, env, ctx, mid,     1.04f * sc, (0.84f + br * 0.45f) * sc, 0.96f * sc, body_col, NULL, 0, 0.15f, true);
            draw_shaded_sphere(cam, env, ctx, hip,     0.90f * sc, 0.72f * sc, 0.88f * sc, body_col, NULL, 0, 0.14f, true);

            /* Ribbed plated belly gleaming along camera-facing flank */
            draw_shaded_sphere(cam, env, ctx, v3_add(mid, v3_add(v3_mul(s_cam, 0.42f * sc), v3(0.0f, -0.26f * sc, 0.0f))),
                               1.18f * sc, 0.48f * sc, 0.72f * sc, belly_col, BELLY_RAMP, 8, 0.16f, true);

            /* Subtle dorsal spines along stretched spine */
            draw_3d_point_glyph(cam, v3_add(s_chest, v3(0.0f, 0.90f * sc, 0.0f)), '^', horn_col, -0.20f);
            draw_3d_point_glyph(cam, v3_add(mid,     v3(0.0f, 0.92f * sc, 0.0f)), '^', horn_col, -0.20f);
            draw_3d_point_glyph(cam, v3_add(hip,     v3(0.0f, 0.80f * sc, 0.0f)), '^', horn_col, -0.20f);

            /* Stretched front paws extending forward under resting jaw + folded hind haunch */
            Vec3 fp1 = v3_add(base, v3_add(v3_mul(s_fwd, 1.72f * sc), v3_add(v3_mul(s_cam, 0.36f * sc), v3(0.0f, 0.28f * sc, 0.0f))));
            Vec3 fp2 = v3_add(base, v3_add(v3_mul(s_fwd, 1.56f * sc), v3_add(v3_mul(s_far, 0.28f * sc), v3(0.0f, 0.28f * sc, 0.0f))));
            Vec3 leg = v3_add(base, v3_add(v3_mul(s_fwd, 1.24f * sc), v3_add(v3_mul(s_cam, 0.42f * sc), v3(0.0f, 0.46f * sc, 0.0f))));
            draw_shaded_sphere(cam, env, ctx, leg, 0.42f * sc, 0.34f * sc, 0.40f * sc, body_col, NULL, 0, 0.13f, true);
            draw_shaded_sphere(cam, env, ctx, fp1, 0.36f * sc, 0.24f * sc, 0.36f * sc, horn_col, NULL, 0, 0.12f, true);
            draw_shaded_sphere(cam, env, ctx, fp2, 0.34f * sc, 0.24f * sc, 0.34f * sc, horn_col, NULL, 0, 0.10f, true);
            Vec3 hpaw = v3_add(hip, v3_add(v3_mul(s_cam, 0.56f * sc), v3(0.0f, -0.44f * sc, 0.0f)));
            draw_shaded_sphere(cam, env, ctx, hpaw, 0.40f * sc, 0.26f * sc, 0.38f * sc, horn_col, NULL, 0, 0.11f, true);

            /* Sinuous 9-segment S-curved tail sweeping back & curling gracefully toward foreground */
            for (int s = 1; s <= 9; ++s) {
                float u = (float)s / 9.0f;
                float back_u = 0.45f + sinf(u * 2.1f) * 2.15f;
                float cam_u  = -0.20f + powf(u, 1.55f) * 2.05f;
                Vec3 tp = v3_add(hip, v3_add(
                    v3_mul(s_back, back_u * sc),
                    v3_add(v3_mul(s_cam, cam_u * sc), v3(0.0f, (-0.34f + 0.12f * sinf(u * 3.14f)) * sc, 0.0f))
                ));
                float r = lerpf(0.56f, 0.20f, u) * sc;
                draw_shaded_sphere(cam, env, ctx, tp, r, r * 0.86f, r, body_col, NULL, 0, 0.12f, true);
                if (s % 2 == 1 && s < 9) {
                    draw_3d_point_glyph(cam, v3_add(tp, v3(0.0f, r + 0.14f * sc, 0.0f)), '^', horn_col, -0.15f);
                }
                if (s == 9) {
                    draw_shaded_sphere(cam, env, ctx, tp, 0.38f * sc, 0.30f * sc, 0.38f * sc,
                                       rgb(1.00f, 0.74f, 0.28f), "*#@", 3, 0.62f, false);
                }
            }

            /* Sleek mid-sized folded wing resting diagonally along stretched flank */
            Vec3 w_sh = v3_add(s_chest, v3_add(v3_mul(s_cam, 0.26f * sc), v3(0.0f, (0.48f + br * 0.9f) * sc, 0.0f)));
            draw_folded_wing_3d(cam, env, ctx, w_sh, s_back, s_cam, 2.40f * sc, 0.96f * sc + br * 0.9f, 0.74f * sc,
                                body_col, wing_col, sc);

            /* Graceful lowered neck + sculpted resting head on stretched paws */
            s_neck  = v3_add(s_chest, v3_add(v3_mul(s_fwd, 0.68f * sc), v3(0.0f, 0.08f * sc, 0.0f)));
            s_head  = v3_add(s_neck,  v3_add(v3_mul(s_fwd, 0.56f * sc), v3_add(v3_mul(s_cam, 0.18f * sc), v3(0.0f, (0.04f + br * 0.35f) * sc, 0.0f))));
            s_snout = v3_add(s_head,  v3_add(v3_mul(s_fwd, 0.82f * sc), v3(0.0f, -0.14f * sc, 0.0f)));
            Vec3 jaw = v3_add(s_head, v3_add(v3_mul(s_fwd, 0.68f * sc), v3(0.0f, -0.40f * sc, 0.0f)));
            draw_shaded_sphere(cam, env, ctx, s_neck,  0.56f * sc, 0.50f * sc, 0.56f * sc, body_col, NULL, 0, 0.15f, true);
            draw_shaded_sphere(cam, env, ctx, s_head,  0.86f * sc, 0.72f * sc, 0.82f * sc, body_col, NULL, 0, 0.18f, true);
            draw_shaded_sphere(cam, env, ctx, s_snout, 0.52f * sc, 0.34f * sc, 0.50f * sc, body_col, NULL, 0, 0.17f, true);
            draw_shaded_sphere(cam, env, ctx, jaw,     0.42f * sc, 0.22f * sc, 0.40f * sc, belly_col, BELLY_RAMP, 8, 0.14f, true);

            /* Medium 6-step swept-back curved horns */
            for (int side = -1; side <= 1; side += 2) {
                for (int k = 1; k <= 6; ++k) {
                    float u = (float)k / 6.0f;
                    Vec3 hp = v3_add(s_head, v3_add(
                        v3_mul(s_right, (float)side * (0.42f + u * 0.46f) * sc),
                        v3_add(v3(0.0f, (0.56f + u * 0.78f) * sc, 0.0f), v3_mul(s_back, (0.24f + u * 0.84f) * sc))
                    ));
                    draw_shaded_sphere(cam, env, ctx, hp, (0.22f - u * 0.10f) * sc, (0.22f - u * 0.10f) * sc,
                                       (0.22f - u * 0.10f) * sc, horn_col, "*#@", 3, 0.18f, true);
                }
            }
        } else {
            /* --- POSTURE 3: DRAGON ADULTE — Grand anneau majestueux sous doubles ailes en cape --- */
            s_chest = v3_add(base, v3_add(v3_mul(s_fwd, 1.05f * sc), v3_add(v3_mul(s_cam, 0.42f * sc), v3(0.0f, (0.98f + br * 1.3f) * sc, 0.0f))));
            /* Grand sweeping 6-segment coiled muscular body arcing behind base */
            Vec3 hip = base;
            for (int i = 0; i < 6; ++i) {
                float u = (float)i / 5.0f;
                float a = 0.22f + u * 2.85f;
                Vec3 bp = v3_add(base, v3_add(
                    v3_mul(s_fwd, cosf(a) * 1.62f * sc),
                    v3_add(v3_mul(s_far, sinf(a) * 1.42f * sc),
                           v3(0.0f, (0.96f - 0.16f * u + br * (1.25f - 0.6f * u)) * sc, 0.0f))
                ));
                float r = (1.16f - 0.18f * u) * sc;
                draw_shaded_sphere(cam, env, ctx, bp, r * 1.08f, r * 0.88f, r, body_col, NULL, 0, 0.15f, true);
                if (i < 5) {
                    draw_3d_point_glyph(cam, v3_add(bp, v3(0.0f, r * 0.94f, 0.0f)), '^', horn_col, -0.22f);
                }
                if (i == 5) hip = bp;
            }
            /* Broad muscular chest & luminous inner belly */
            draw_shaded_sphere(cam, env, ctx, s_chest, 1.24f * sc, (0.98f + br * 0.45f) * sc, 1.18f * sc,
                               body_col, NULL, 0, 0.16f, true);
            draw_shaded_sphere(cam, env, ctx, v3_add(s_chest, v3_add(v3_mul(s_cam, 0.45f * sc), v3(0.0f, -0.30f * sc, 0.0f))),
                               0.96f * sc, 0.56f * sc, 0.82f * sc, belly_col, BELLY_RAMP, 8, 0.16f, true);

            /* Massive crossed resting forelegs & golden claws */
            Vec3 fp1 = v3_add(s_chest, v3_add(v3_mul(s_fwd, 0.95f * sc), v3_add(v3_mul(s_cam, 0.45f * sc), v3(0.0f, -0.66f * sc, 0.0f))));
            Vec3 fp2 = v3_add(s_chest, v3_add(v3_mul(s_fwd, 0.62f * sc), v3_add(v3_mul(s_far, 0.32f * sc), v3(0.0f, -0.66f * sc, 0.0f))));
            draw_shaded_sphere(cam, env, ctx, v3_add(s_chest, v3_add(v3_mul(s_fwd, 0.52f * sc), v3_add(v3_mul(s_cam, 0.50f * sc), v3(0.0f, -0.45f * sc, 0.0f)))),
                               0.52f * sc, 0.40f * sc, 0.48f * sc, body_col, NULL, 0, 0.13f, true);
            draw_shaded_sphere(cam, env, ctx, fp1, 0.44f * sc, 0.28f * sc, 0.44f * sc, horn_col, NULL, 0, 0.12f, true);
            draw_shaded_sphere(cam, env, ctx, fp2, 0.42f * sc, 0.28f * sc, 0.42f * sc, horn_col, NULL, 0, 0.11f, true);

            /* Grand 11-segment enveloping tail wrapping all around the front perimeter! */
            for (int s = 1; s <= 11; ++s) {
                float u = (float)s / 11.0f;
                float a = 3.10f + u * 2.75f;
                float rad_x = lerpf(1.75f, 2.38f, sinf(u * 2.2f)) * sc;
                float rad_z = lerpf(1.45f, 1.92f, sinf(u * 2.2f)) * sc;
                Vec3 tp = v3_add(base, v3_add(
                    v3_mul(s_fwd, cosf(a) * rad_x),
                    v3_add(v3_mul(s_far, sinf(a) * rad_z), v3(0.0f, (0.48f - 0.12f * u) * sc, 0.0f))
                ));
                float r = lerpf(0.68f, 0.22f, u) * sc;
                draw_shaded_sphere(cam, env, ctx, tp, r, r * 0.88f, r, body_col, NULL, 0, 0.13f, true);
                if (s % 2 == 1 && s < 11) {
                    draw_3d_point_glyph(cam, v3_add(tp, v3(0.0f, r + 0.16f * sc, 0.0f)), '^', horn_col, -0.18f);
                }
                if (s == 11) {
                    draw_shaded_sphere(cam, env, ctx, tp, 0.46f * sc, 0.36f * sc, 0.46f * sc,
                                       rgb(1.00f, 0.74f, 0.28f), "*#@", 3, 0.66f, false);
                }
            }
            (void)hip;

            /* TWIN GRAND FOLDED CAPE WINGS: soaring shadowed dorsal crest + draped near-flank cape! */
            Vec3 w_far_sh = v3_add(s_chest, v3_add(v3_mul(s_far, 0.62f * sc), v3(0.0f, (0.64f + br * 0.7f) * sc, 0.0f)));
            Vec3 w_far_bk = v3_norm(v3_add(v3_mul(s_back, 0.90f), v3_mul(s_far, 0.42f)));
            draw_folded_wing_3d(cam, env, ctx, w_far_sh, w_far_bk, s_far, 3.35f * sc, 1.56f * sc + br * 0.8f, 0.92f * sc,
                                body_col, wing_col, sc * 1.05f);

            Vec3 w_near_sh = v3_add(s_chest, v3_add(v3_mul(s_cam, 0.28f * sc), v3(0.0f, (0.52f + br * 1.15f) * sc, 0.0f)));
            Vec3 w_near_bk = v3_norm(v3_add(v3_mul(s_back, 0.95f), v3_mul(s_far, 0.30f)));
            draw_folded_wing_3d(cam, env, ctx, w_near_sh, w_near_bk, s_cam, 3.20f * sc, 1.16f * sc + br * 1.1f, 1.02f * sc,
                                body_col, wing_col, sc * 1.08f);

            /* Graceful proud curved neck resting royal horned head over massive forepaws */
            s_neck  = v3_add(s_chest, v3_add(v3_mul(s_fwd, 0.70f * sc), v3_add(v3_mul(s_cam, 0.18f * sc), v3(0.0f, 0.28f * sc, 0.0f))));
            s_head  = v3_add(s_neck,  v3_add(v3_mul(s_fwd, 0.66f * sc), v3_add(v3_mul(s_cam, 0.26f * sc), v3(0.0f, (-0.12f + br * 0.4f) * sc, 0.0f))));
            s_snout = v3_add(s_head,  v3_add(v3_mul(s_fwd, 0.96f * sc), v3(0.0f, -0.14f * sc, 0.0f)));
            Vec3 jaw = v3_add(s_head, v3_add(v3_mul(s_fwd, 0.80f * sc), v3(0.0f, -0.44f * sc, 0.0f)));
            draw_shaded_sphere(cam, env, ctx, s_neck,  0.66f * sc, 0.62f * sc, 0.66f * sc, body_col, NULL, 0, 0.16f, true);
            draw_3d_point_glyph(cam, v3_add(s_neck, v3(0.0f, 0.68f * sc, 0.0f)), '^', horn_col, -0.22f);
            draw_shaded_sphere(cam, env, ctx, s_head,  0.94f * sc, 0.80f * sc, 0.90f * sc, body_col, NULL, 0, 0.18f, true);
            draw_shaded_sphere(cam, env, ctx, s_snout, 0.60f * sc, 0.38f * sc, 0.56f * sc, body_col, NULL, 0, 0.17f, true);
            draw_shaded_sphere(cam, env, ctx, jaw,     0.48f * sc, 0.24f * sc, 0.46f * sc, belly_col, BELLY_RAMP, 8, 0.14f, true);

            /* Dramatic 8-step swept-back elder dragon horns */
            for (int side = -1; side <= 1; side += 2) {
                for (int k = 1; k <= 8; ++k) {
                    float u = (float)k / 8.0f;
                    Vec3 hp = v3_add(s_head, v3_add(
                        v3_mul(s_right, (float)side * (0.46f + u * 0.62f) * sc),
                        v3_add(v3(0.0f, (0.64f + u * 1.06f) * sc, 0.0f), v3_mul(s_back, (0.26f + u * 1.05f) * sc))
                    ));
                    draw_shaded_sphere(cam, env, ctx, hp, (0.25f - u * 0.12f) * sc, (0.25f - u * 0.12f) * sc,
                                       (0.25f - u * 0.12f) * sc, horn_col, "*#@", 3, 0.18f, true);
                }
            }
        }

        /* Peaceful closed eyes with dark socket framing (always visible on camera side!) */
        Vec3 eye_cam = v3_add(s_head, v3_add(v3_mul(s_fwd, 0.44f * sc),
                                             v3_add(v3_mul(s_cam, 0.62f * sc), v3(0.0f, 0.12f * sc, -0.18f * sc))));
        draw_shaded_sphere(cam, env, ctx, v3_add(eye_cam, v3(0.0f, 0.0f, 0.10f * sc)),
                           0.24f * sc, 0.18f * sc, 0.16f * sc, rgb(0.05f, 0.07f, 0.09f), "#", 1, 0.0f, false);
        draw_3d_point_glyph(cam, eye_cam, '-', eye_col, -0.58f);
        draw_3d_point_glyph(cam, v3_add(eye_cam, v3(dir * 0.14f * sc, -0.02f * sc, -0.04f * sc)), '_', eye_col, -0.58f);

        /* Keep SQL's equipped Gucci accessory visible & cleanly adapted to his sleeping pose! */
        render_dragon_accessories_3d(cam, env, ctx, d, s_head, s_neck, s_chest, s_fwd, s_right, sc, true);

        g_marking_dragon = false;
        apply_dragon_silhouette_cutout();

        /* Calm slow exhale smoke wisps drifting gently from resting nostrils */
        for (int nw = 0; nw < 3; ++nw) {
            float wlife = fmodf(t * 0.36f + (float)nw * 0.33f, 1.0f);
            Vec3 wp = v3_add(s_snout, v3_add(
                v3_mul(s_fwd, (0.38f + wlife * 0.35f) * sc),
                v3(sinf(wlife * 4.2f + (float)nw) * 0.22f * sc, (0.24f + wlife * 1.15f) * sc, -0.15f * sc)
            ));
            float fade = (1.0f - wlife * 0.72f) * (0.72f + 0.28f * (0.5f - 0.5f * br_wave));
            char wch = (wlife < 0.35f) ? '~' : ((wlife < 0.72f) ? 's' : '.');
            draw_3d_point_glyph(cam, wp, wch, rgb_mul(rgb(0.95f, 0.88f, 0.68f), fade), -0.45f);
        }

        /* Luminous animated diagonal "z  Z  Z" sleep chain rising clearly above SQL (day & night!) */
        Vec3 z_origin = v3_add(s_head, v3_add(v3_mul(s_fwd, 0.35f * sc), v3(0.0f, 1.05f * sc, -0.35f * sc)));
        for (int z_i = 0; z_i < 4; ++z_i) {
            float lift = fmodf(t * 0.34f + (float)z_i * 0.25f, 1.0f);
            float alpha = smoothstepf(0.0f, 0.12f, lift) * (1.0f - smoothstepf(0.86f, 1.0f, lift));
            if (alpha < 0.12f) continue;

            float rise = lift * (3.65f + 0.60f * sc);
            float diag = dir * (0.45f + lift * 2.20f) + sinf(lift * 4.8f + (float)z_i * 1.2f) * 0.30f;
            Vec3 zp = v3(z_origin.x + diag, z_origin.y + rise, z_origin.z - lift * 0.35f);

            RGB zcol = rgb_mul(rgb_lerp(rgb(1.00f, 0.92f, 0.50f), rgb(0.98f, 0.99f, 1.00f), lift),
                               0.68f + 0.32f * alpha);

            if (lift < 0.30f) {
                /* Small crisp 'z' right above SQL's snout */
                draw_glowing_sleep_glyph(cam, zp, 'z', zcol, 0.32f);
            } else if (lift < 0.60f) {
                /* Medium crisp 'Z' climbing diagonally */
                draw_glowing_sleep_glyph(cam, zp, 'Z', zcol, 0.28f);
                draw_3d_point_glyph(cam, v3(zp.x + dir * 0.30f, zp.y + 0.14f, zp.z), '.', rgb_mul(zcol, 0.75f), -0.78f);
            } else {
                /* Sculpted bold 3x3 micro-ASCII 'Z' at peak altitude (unmistakable at 216x76 day & night!) */
                float sx, sy, cz;
                if (project_3d(cam, zp, &sx, &sy, &cz)) {
                    int cx = (int)lroundf(sx);
                    int cy = (int)lroundf(sy);
                    if (cx >= 2 && cx < R3D_W - 2 && cy >= 2 && cy < R3D_H - 2) {
                        /* Subtle dark contrast cushion behind the 3x3 Z */
                        for (int dy = -2; dy <= 2; ++dy) {
                            for (int dx = -2; dx <= 2; ++dx) {
                                Cell *bg = &g_fb[cy + dy][cx + dx];
                                bg->r = (uint8_t)((float)bg->r * 0.38f);
                                bg->g = (uint8_t)((float)bg->g * 0.38f);
                                bg->b = (uint8_t)((float)bg->b * 0.38f);
                            }
                        }
                        static const int zdx[7] = {-1,  0,  1,  0, -1,  0,  1};
                        static const int zdy[7] = {-1, -1, -1,  0,  1,  1,  1};
                        static const char zch[7] = {'Z', 'Z', 'Z', '/', 'Z', 'Z', 'Z'};
                        for (int k = 0; k < 7; ++k) {
                            Cell *c = &g_fb[cy + zdy[k]][cx + zdx[k]];
                            c->ch = zch[k];
                            c->r = to_u8(zcol.r);
                            c->g = to_u8(zcol.g);
                            c->b = to_u8(zcol.b);
                            c->depth = cz - 0.88f;
                        }
                    }
                }
            }
        }
        return;
    }

    /* Local 3D basis vectors oriented along SQL's smooth heading yaw */
    Vec3 fwd   = v3(cosf(yaw), 0.0f, sinf(yaw));
    Vec3 right = v3(-sinf(yaw), 0.0f, cosf(yaw));

    /* Stride bounce & joyful activity leap (normalized in dragon units, scaled once by sc!) */
    bool playing  = (d->activity == ACT_PLAY || d->activity == ACT_FIREFLIES);
    float leap    = playing ? fabsf(sinf(t * 5.2f)) * 1.10f : 0.0f;
    float mb      = ctx->move_blend;
    float walk_b  = mb * fabsf(sinf((float)d->walk_phase)) * 0.34f;
    float idle_b  = playing ? 0.0f : (1.0f - mb) * sinf(t * 2.4f) * 0.08f;
    float hop     = playing ? fmaxf(leap, walk_b) : walk_b + idle_b;
    float breath  = ctx->breath * 0.08f;

    /* 1. Four Articulated Walking & Jumping Legs (Hip -> Knee/Shin -> Clawed Paw, always attached!) */
    float stride = mb * sinf((float)d->walk_phase) * 0.48f;
    const float leg_f[4] = { 0.72f,  0.72f, -0.78f, -0.78f};
    const float leg_r[4] = {-0.75f,  0.75f, -0.78f,  0.78f};
    const float leg_s[4] = { 1.0f,  -1.0f,  -1.0f,   1.0f};
    for (int l = 0; l < 4; ++l) {
        bool is_front = (l < 2);
        float swing = playing ? 0.0f : (stride * leg_s[l]);
        float lift  = playing ? 0.0f : (fmaxf(0.0f, swing) * 0.42f);

        /* When jumping during Play, paws rise cleanly WITH the body & tuck playfully in mid-air! */
        float paw_air_y = playing
            ? (leap * (is_front ? 1.08f : 0.90f))
            : walk_b * 0.45f;
        float paw_air_f = playing ? (is_front ? 0.24f * leap : -0.22f * leap) : 0.0f;

        Vec3 hip = v3_add(base, v3_add(
            v3_mul(fwd, leg_f[l] * sc),
            v3_add(v3_mul(right, leg_r[l] * sc), v3(0.0f, (0.95f + hop) * sc, 0.0f))
        ));
        Vec3 paw = v3_add(base, v3_add(
            v3_mul(fwd, (leg_f[l] + swing + paw_air_f) * sc),
            v3_add(v3_mul(right, leg_r[l] * sc), v3(0.0f, (0.34f + paw_air_y + lift) * sc, 0.0f))
        ));
        /* Mid-leg shin/knee joint connecting hip solidly to paw with zero gap! */
        Vec3 knee = v3_add(v3_mul(hip, 0.48f), v3_mul(paw, 0.52f));
        knee = v3_add(knee, v3_mul(fwd, (is_front ? -0.06f : 0.06f) * sc));

        draw_shaded_sphere(cam, env, ctx, hip,  0.42f * sc, 0.44f * sc, 0.42f * sc, body_col, NULL, 0, 0.12f, true);
        draw_shaded_sphere(cam, env, ctx, knee, 0.34f * sc, 0.36f * sc, 0.34f * sc, body_col, NULL, 0, 0.11f, true);
        draw_shaded_sphere(cam, env, ctx, paw,  0.34f * sc, 0.30f * sc, 0.38f * sc, horn_col, NULL, 0, 0.10f, true);
    }

    /* 2. Sculpted Muscular Dragon Torso + Plated Belly */
    Vec3 chest = v3_add(base, v3_add(v3_mul(fwd, 0.45f * sc), v3(0.0f, (1.58f + hop + breath) * sc, 0.0f)));
    Vec3 hip_c = v3_add(base, v3_add(v3_mul(fwd, -0.68f * sc), v3(0.0f, (1.35f + hop) * sc, 0.0f)));
    draw_shaded_sphere(cam, env, ctx, chest, 1.15f * sc, (1.05f + breath * 0.45f) * sc, 1.12f * sc,
                       body_col, NULL, 0, 0.16f, true);
    draw_shaded_sphere(cam, env, ctx, hip_c, 0.98f * sc, 0.88f * sc, 0.96f * sc,
                       body_col, NULL, 0, 0.14f, true);
    /* Lighter ribbed belly plate */
    Vec3 belly = v3_add(chest, v3(0.0f, -0.42f * sc, -0.32f * sc));
    draw_shaded_sphere(cam, env, ctx, belly, 0.85f * sc, 0.65f * sc, 0.82f * sc,
                       belly_col, BELLY_RAMP, 8, 0.16f, true);

    /* 3. Sinuous 8-Segment Undulating Tail with Dorsal Spines & Glowing Spade Tip */
    int tail_segs = (d->stage == STAGE_BABY) ? 6 : 8;
    for (int s = 1; s <= tail_segs; ++s) {
        float u = (float)s / (float)tail_segs;
        float sway = sinf(ctx->tail_wave - (float)s * 0.65f) * (0.45f + u * 1.15f) * sc;
        Vec3 tp = v3_add(hip_c, v3_add(
            v3_mul(fwd, -(0.55f + u * 3.35f) * sc),
            v3_add(v3_mul(right, sway), v3(0.0f, (-0.35f + sinf(u * 3.14f) * 0.48f) * sc, 0.0f))
        ));
        float rad = lerpf(0.68f, 0.22f, u) * sc;
        draw_shaded_sphere(cam, env, ctx, tp, rad, rad * 0.92f, rad, body_col, NULL, 0, 0.12f, true);
        if (s % 2 == 1 && s < tail_segs) {
            draw_3d_point_glyph(cam, v3_add(tp, v3(0.0f, rad + 0.18f * sc, 0.0f)), '^', horn_col, -0.15f);
        }
        if (s == tail_segs) {
            /* Glowing arrow/ember tail tip */
            draw_shaded_sphere(cam, env, ctx, tp, 0.44f * sc, 0.36f * sc, 0.44f * sc,
                               rgb(1.0f, 0.74f, 0.28f), "*#@", 3, 0.62f, false);
        }
    }

    /* 4. Sweeping Articulated 3D Wings (Left & Right, lifted proud for iconic silhouette) */
    Vec3 sh_l = v3_add(chest, v3_add(v3_mul(right, -0.78f * sc), v3(0.0f, 0.56f * sc, 0.0f)));
    Vec3 sh_r = v3_add(chest, v3_add(v3_mul(right,  0.78f * sc), v3(0.0f, 0.56f * sc, 0.0f)));
    float wing_sc = sc * (d->stage == STAGE_BABY ? 0.94f : (d->stage == STAGE_YOUNG ? 1.18f : 1.38f));
    draw_3d_wing(cam, env, ctx, sh_l, fwd, v3_mul(right, -1.0f), wing_sc, ctx->wing_flap + 0.18f, body_col, wing_col);
    draw_3d_wing(cam, env, ctx, sh_r, fwd, right,                wing_sc, ctx->wing_flap + 0.18f, body_col, wing_col);

    /* 5. Graceful Curved Neck & Golden Dorsal Crest Spines */
    Vec3 neck_mid = v3_add(chest, v3_add(v3_mul(fwd, 0.85f * sc), v3(0.0f, 0.98f * sc, 0.0f)));
    Vec3 neck_top = v3_add(chest, v3_add(v3_mul(fwd, 1.15f * sc), v3(0.0f, 1.78f * sc, 0.0f)));
    draw_shaded_sphere(cam, env, ctx, neck_mid, 0.65f * sc, 0.68f * sc, 0.65f * sc, body_col, NULL, 0, 0.15f, true);
    draw_shaded_sphere(cam, env, ctx, neck_top, 0.58f * sc, 0.60f * sc, 0.58f * sc, body_col, NULL, 0, 0.16f, true);
    draw_3d_point_glyph(cam, v3_add(neck_mid, v3_add(v3_mul(fwd, -0.58f * sc), v3(0.0f, 0.35f * sc, 0.0f))), '^', horn_col, -0.2f);
    draw_3d_point_glyph(cam, v3_add(chest,    v3_add(v3_mul(fwd, -0.15f * sc), v3(0.0f, 1.12f * sc, 0.0f))), '^', horn_col, -0.2f);

    /* 6. Detailed Sculpted 3D Dragon Head, Snout, Lower Jaw, Brow, Curved Horns & Luminous Eyes */
    Vec3 head = v3_add(neck_top, v3_add(v3_mul(fwd, 0.35f * sc), v3(0.0f, 0.42f * sc, 0.0f)));
    float h_rad = (d->stage == STAGE_BABY ? 0.98f : 0.88f) * sc;
    draw_shaded_sphere(cam, env, ctx, head, h_rad * 1.06f, h_rad * 0.90f, h_rad,
                       body_col, NULL, 0, 0.18f, true);

    /* Tapered upper dragon snout + sculpted lower jaw */
    Vec3 snout = v3_add(head, v3_add(v3_mul(fwd, 0.96f * sc), v3(0.0f, -0.12f * sc, 0.0f)));
    Vec3 jaw   = v3_add(head, v3_add(v3_mul(fwd, 0.82f * sc), v3(0.0f, -0.44f * sc, 0.0f)));
    draw_shaded_sphere(cam, env, ctx, snout, 0.58f * sc, 0.38f * sc, 0.56f * sc, body_col, NULL, 0, 0.17f, true);
    draw_shaded_sphere(cam, env, ctx, jaw,   0.46f * sc, 0.24f * sc, 0.44f * sc, belly_col, BELLY_RAMP, 8, 0.14f, true);

    /* Subtle tiny golden smoke wisps drifting gently from nostrils */
    for (int nw = 0; nw < 2; ++nw) {
        float wlife = fmodf(t * 0.65f + (float)nw * 0.5f, 1.0f);
        Vec3 wp = v3_add(snout, v3_add(v3_mul(fwd, 0.45f * sc),
                                       v3(sinf(wlife * 5.0f + (float)nw) * 0.18f * sc, (0.28f + wlife * 0.85f) * sc, 0.0f)));
        draw_3d_point_glyph(cam, wp, (wlife < 0.5f) ? '~' : '.', rgb_mul(horn_col, 1.0f - wlife * 0.7f), -0.35f);
    }

    /* Twin Swept-Back Curved Dragon Horns */
    int horn_steps = (d->stage == STAGE_BABY) ? 4 : ((d->stage == STAGE_YOUNG) ? 6 : 8);
    for (int side = -1; side <= 1; side += 2) {
        for (int k = 1; k <= horn_steps; ++k) {
            float u = (float)k / (float)horn_steps;
            Vec3 hp = v3_add(head, v3_add(
                v3_mul(right, (float)side * (0.45f + u * 0.58f) * sc),
                v3_add(v3(0.0f, (0.65f + u * 1.02f) * sc, 0.0f),
                       v3_mul(fwd, -(0.22f + u * 0.90f) * sc))
            ));
            draw_shaded_sphere(cam, env, ctx, hp, (0.24f - u * 0.12f) * sc, (0.24f - u * 0.12f) * sc,
                               (0.24f - u * 0.12f) * sc, horn_col, "*#@", 3, 0.18f, true);
        }
    }

    /* Blinking Luminous Dragon Eyes with Dark Socket Framing! */
    bool blink = (fmodf(t, 4.3f) > 4.14f);
    char eye_ch = blink ? '-' : '@';
    for (int side = -1; side <= 1; side += 2) {
        Vec3 ep = v3_add(head, v3_add(
            v3_mul(fwd, 0.64f * sc),
            v3_add(v3_mul(right, (float)side * 0.46f * sc), v3(0.0f, 0.18f * sc, -0.38f * sc))
        ));
        draw_shaded_sphere(cam, env, ctx, v3_add(ep, v3(0.0f, 0.0f, 0.12f * sc)),
                           0.24f * sc, 0.22f * sc, 0.18f * sc, rgb(0.05f, 0.07f, 0.09f), "#", 1, 0.0f, false);
        draw_3d_point_glyph(cam, ep, eye_ch, eye_col, -0.55f);
    }

    /* 7. Bold, High-Contrast 3D Gucci-Inspired Accessories (unmistakable on SQL & in water reflection!) */
    render_dragon_accessories_3d(cam, env, ctx, d, head, neck_mid, chest, fwd, right, sc, false);

    /* Finish marking SQL's solid silhouette & carve crisp dark cutout halo */
    g_marking_dragon = false;
    apply_dragon_silhouette_cutout();

    /* 8. Animated Dragon Spark / Ember Breath! */
    if (d->fire_timer > 0.0) {
        for (int i = 0; i < 18; ++i) {
            float life = fmodf(t * 3.4f + (float)i * 0.09f, 1.0f);
            float spread = (float)((i % 5) - 2) * 0.18f * life;
            Vec3 bp = v3_add(snout, v3_add(
                v3_mul(fwd, (0.5f + life * 4.2f) * sc),
                v3_add(v3_mul(right, spread * sc), v3(0.0f, (life * 1.1f + sinf(life * 9.0f) * 0.18f) * sc, 0.0f))
            ));
            RGB bc = rgb_lerp(rgb(1.00f, 0.96f, 0.68f), rgb(0.95f, 0.32f, 0.08f), life);
            char bch = life < 0.3f ? '@' : (life < 0.65f ? '*' : '+');
            draw_3d_point_glyph(cam, bp, bch, bc, -0.35f);
        }
    }
}

/* ---------- Pass 3: Flowing 3D River, Crystal Waterfall & LIVE Wave-Distorted Reflections ---------- */

static void render_water_and_reflections(const Renderer3D *cam, const SkyEnv *env,
                                         const FrameCtx *ctx, const DragonState *d) {
    /* Snapshot rendered above-water framebuffer so every live object reflects in real time! */
    memcpy(g_above, g_fb, sizeof(g_fb));

    float t = ctx->time_sec;
    float cel_sx = (float)R3D_W * 0.5f, cel_sy = 10.0f, cel_cz = 50.0f;
    project_3d(cam, env->cel_pos, &cel_sx, &cel_sy, &cel_cz);

    /* 1. Calm Serene Mirror Basin with Real-Time Liquid Distorted Reflections (216x76!) */
    for (int y = 44; y < R3D_H; ++y) {
        for (int x = 0; x < R3D_W; ++x) {
            int bank_y = g_bank_sy[x];
            if (y <= bank_y) continue;

            Vec3 ray = screen_ray_dir(cam, (float)x, (float)y);
            if (ray.y >= -0.01f) continue;

            /* Exact intersection with water plane wy = 0.0 */
            float t_wat = (0.0f - cam->cam_y) / ray.y;
            float wx = cam->cam_x + ray.x * t_wat;
            float wz = cam->cam_z + ray.z * t_wat;

            float dist_bank = (float)(y - bank_y);
            float flow_speed = 0.95f + ctx->wind_speed * 0.22f;

            /* Calm, serene gentle river current with subtle liquid ripples */
            float w1 = sinf(wx * 0.46f - t * flow_speed + wz * 0.42f);
            float w2 = cosf(wx * 0.85f - t * (flow_speed * 1.2f) - wz * 0.90f);
            float w3 = sinf(dist_bank * 0.54f - t * (1.5f + ctx->wind_speed * 0.30f) + (float)x * 0.09f);
            float wave = (w1 * 0.5f + w2 * 0.3f + w3 * 0.2f);

            /* Mirror sample coordinate into the LIVE above-water scene (gentle serene wave distortion) */
            float dist_amp = 0.44f + ctx->wind_amp * 0.38f;
            int src_y = bank_y - (int)(dist_bank * 1.14f + w2 * 0.42f * dist_amp);
            int src_x = x + (int)lroundf(w3 * (0.65f + dist_bank * 0.05f) * dist_amp);
            if (src_x < 0) src_x = 0;
            if (src_x >= R3D_W) src_x = R3D_W - 1;

            RGB refl = env->water_deep;
            char refl_ch = ' ';
            float refl_lum = 0.0f;
            bool is_dragon_refl = false;
            bool is_grass_refl = false;
            if (src_y >= 0 && src_y < bank_y) {
                Cell sc = g_above[src_y][src_x];
                refl = rgb((float)sc.r / 255.0f, (float)sc.g / 255.0f, (float)sc.b / 255.0f);
                refl_ch = sc.ch;
                refl_lum = refl.r * 0.299f + refl.g * 0.587f + refl.b * 0.114f;
                is_dragon_refl = (g_dragon_mask[src_y][src_x] != 0);
                is_grass_refl = (!is_dragon_refl && (refl_ch == '/' || refl_ch == '\\' || refl_ch == '|' || refl_ch == '\''));
            }

            /* Direct shimmering Sun / High-Res Cratered Moon reflection + dark drifting cloud veil! */
            float m_dx = ((float)x - cel_sx + wave * 3.0f) / 18.0f;
            float m_dy = ((float)y - (float)(bank_y + 11)) / 8.4f;
            float m_r2 = m_dx * m_dx + m_dy * m_dy;
            float cel_glint = 0.0f;
            if (env->moon_vis > 0.1f && m_r2 < 1.0f) {
                float maria = fbm2f(m_dx * 2.6f + 1.2f, m_dy * 2.6f + 3.1f + w1 * 0.12f, 0xE1Eu);
                float cloud_veil = fbm2f((float)x * 0.042f - t * 0.08f, (float)y * 0.16f, 0xC44u);
                float veil_mask = 1.0f - smoothstepf(0.56f, 0.78f, cloud_veil) * 0.72f;
                cel_glint = (1.0f - sqrtf(m_r2) * 0.34f) * (0.46f + maria * 0.70f) * veil_mask * env->moon_vis;
            } else if (env->sun_vis > 0.1f) {
                float col_w = fabsf((float)x - cel_sx + wave * 4.2f) / (7.5f + dist_bank * 0.55f);
                if (col_w < 1.0f && wave > 0.12f) {
                    cel_glint = (1.0f - col_w) * (wave - 0.12f) * 1.20f * env->sun_vis;
                }
            }

            /* Fresnel blend: crisp clear mirror for SQL, lantern, trees & moon; soft dark water for grass */
            float fresnel = is_dragon_refl ? 0.88f :
                            (is_grass_refl ? 0.28f :
                             clampf(0.38f + (dist_bank / 26.0f) * 0.36f + refl_lum * 0.26f, 0.30f, 0.84f));
            RGB base_wat = rgb_lerp(env->water_deep, env->water_shallow, clampf(wave * 0.38f + 0.42f, 0.0f, 1.0f));
            RGB col = rgb_lerp(base_wat, refl, fresnel);

            if (cel_glint > 0.10f) {
                RGB gcol = (env->sun_vis > 0.1f) ? rgb(1.0f, 0.96f, 0.78f) : rgb(0.94f, 0.97f, 1.00f);
                col = rgb_lerp(col, gcol, clampf(cel_glint * 0.94f, 0.0f, 0.97f));
            }

            /* Expressive calm water & organic cratered moon / SQL reflection glyphs */
            char ch;
            if (cel_glint > 0.22f) {
                ch = pick_stone_glyph(clampf(cel_glint, 0.12f, 0.99f), hash2i(x, y, 0xE99u));
            } else if (is_dragon_refl) {
                ch = (fabsf(wave) > 0.75f) ? '~' : refl_ch;
            } else if (!is_grass_refl && refl_ch != ' ' && refl_lum > 0.18f && (wave > -0.42f)) {
                ch = (fabsf(wave) > 0.70f) ? '~' : refl_ch;
            } else if (wave > 0.48f) {
                ch = '~';
            } else if (wave > 0.12f) {
                ch = '=';
            } else if (wave > -0.32f) {
                ch = '-';
            } else {
                ch = ((x + y) & 1) ? ':' : '.';
            }

            Cell *c = &g_fb[y][x];
            c->ch = ch;
            c->r = to_u8(col.r);
            c->g = to_u8(col.g);
            c->b = to_u8(col.b);
            c->depth = t_wat;
        }
    }
    (void)d;
}

/* ---------- Pass 4: 3D Atmospheric Particles (Embers, Fireflies, Falling Leaves, Rain) ---------- */

static void render_particles_3d(const Renderer3D *cam, const SkyEnv *env,
                                const FrameCtx *ctx, const DragonState *d) {
    float t = ctx->time_sec;

    /* 1. Rising Warm Brazier Embers */
    for (int i = 0; i < 16; ++i) {
        float life = fmodf(t * (0.38f + (float)(i % 4) * 0.09f) + (float)i * 0.21f, 1.0f);
        float drift = sinf(t * 2.2f + (float)i) * 1.2f + ctx->wind_amp * life * 2.2f;
        Vec3 p = v3(BRAZIER_POS.x + drift + ((float)(i % 5) - 2.0f) * 0.35f,
                    BRAZIER_POS.y + 0.4f + life * 6.8f,
                    BRAZIER_POS.z + cosf(t * 1.8f + (float)i) * 0.8f);
        RGB col = rgb_lerp(rgb(1.00f, 0.90f, 0.48f), rgb(0.95f, 0.36f, 0.10f), life);
        draw_3d_point_glyph(cam, p, (life < 0.4f) ? '*' : ((life < 0.75f) ? '+' : '.'), col, -0.4f);
    }

    /* 2. Dancing Luminous 3D Fireflies (abundant at dusk/night or firefly weather) */
    int ff_count = (d->weather == WEATHER_FIREFLIES || d->activity == ACT_FIREFLIES) ? 34 :
                   (env->moon_vis > 0.2f ? 14 : 0);
    for (int i = 0; i < ff_count; ++i) {
        float ph = (float)i * 1.73f;
        float wx = sinf(t * 0.42f + ph) * 14.0f + cosf(t * 0.85f + ph * 1.3f) * 2.5f;
        float wz = 2.0f + cosf(t * 0.36f + ph * 0.8f) * 8.0f;
        float wy = terrain_height(wx, wz) + 0.9f + (0.5f + 0.5f * sinf(t * 1.6f + ph * 2.1f)) * 3.4f;
        float pulse = 0.45f + 0.55f * sinf(t * 3.8f + ph * 3.0f);
        RGB col = rgb(0.88f * pulse, 1.00f * pulse, 0.46f * pulse);
        draw_3d_point_glyph(cam, v3(wx, wy, wz), (pulse > 0.72f) ? '*' : 'o', col, -0.4f);
    }

    /* 3. Falling Drifting Blossom Leaves (very calm by default, livelier during Breeze) */
    int leaf_count = (d->weather == WEATHER_BREEZE) ? 20 : 4;
    for (int i = 0; i < leaf_count; ++i) {
        float life = fmodf(t * (0.12f + (float)(i % 4) * 0.03f) + (float)i * 0.17f, 1.0f);
        float wx = -14.0f + (float)((i * 37) % 32) + life * (1.2f + ctx->wind_amp * 5.5f) + sinf(t * 1.4f + i) * 0.6f;
        float wy = lerpf(11.5f, 0.6f, life);
        float wz = 1.0f + (float)((i * 17) % 11);
        RGB col = rgb_lerp(rgb(0.96f, 0.46f, 0.32f), rgb(1.00f, 0.78f, 0.40f), (float)(i & 1));
        col = rgb_tint(col, rgb_add(env->ambient, rgb_mul(env->sun_col, 0.6f)));
        char lc = (i % 3 == 0) ? 'o' : ((i & 1) ? '*' : '6');
        draw_3d_point_glyph(cam, v3(wx, wy, wz), lc, col, -0.35f);
    }

    /* 4. Dynamic 3D Slanted Rain Streaks & Basin Splash Rings */
    if (d->weather == WEATHER_RAIN) {
        for (int i = 0; i < 65; ++i) {
            float life = fmodf(t * 1.65f + (float)i * 0.071f, 1.0f);
            float sx = fmodf((float)((i * 53) % R3D_W) - life * 16.0f + (float)R3D_W, (float)R3D_W);
            float sy = life * (float)(R3D_H - 2);
            int ix = (int)sx, iy = (int)sy;
            if (ix >= 0 && ix < R3D_W && iy >= 0 && iy < R3D_H) {
                bool on_water = (iy > g_bank_sy[ix]);
                char rc = on_water ? ((life > 0.85f) ? 'O' : 'o') : '/';
                RGB col = rgb_lerp(env->water_shallow, rgb(0.75f, 0.88f, 0.98f), 0.65f);
                Cell *c = &g_fb[iy][ix];
                c->ch = rc;
                c->r = to_u8(col.r);
                c->g = to_u8(col.g);
                c->b = to_u8(col.b);
            }
        }
    }

    /* 5. Falling Glowing Shrine Berries during Forage Activity */
    if (d->activity == ACT_FORAGE) {
        for (int i = 0; i < 8; ++i) {
            float drop = fmodf(t * 1.3f + (float)i * 0.24f, 1.0f);
            Vec3 bp = v3(-10.5f + (float)(i % 4) * 1.1f, lerpf(8.5f, 1.8f, drop * drop), 4.8f + (float)(i % 3) * 0.6f);
            draw_3d_point_glyph(cam, bp, 'o', rgb(1.0f, 0.78f, 0.28f), -0.45f);
        }
    }
}

/* ---------- Fast Run-Length-Encoded #RGB HTML Serializer ---------- */

static void serialize_framebuffer(R3DBuffer *out, bool sse_prefix) {
    static const char HEX[] = "0123456789abcdef";
    out->len = 0;
    if (out->data) out->data[0] = '\0';

    for (int y = 0; y < R3D_H; ++y) {
        if (sse_prefix) buf_put_n(out, "data: ", 6);

        int open = 0;
        int cur_r = -1, cur_g = -1, cur_b = -1;

        for (int x = 0; x < R3D_W; ++x) {
            Cell c = g_fb[y][x];
            if (c.ch == ' ') {
                buf_put_ch(out, ' ');
                continue;
            }
            int r4 = (c.r + 8) / 17; if (r4 > 15) r4 = 15;
            int g4 = (c.g + 8) / 17; if (g4 > 15) g4 = 15;
            int b4 = (c.b + 8) / 17; if (b4 > 15) b4 = 15;

            int diff = open ? (abs(r4 - cur_r) + abs(g4 - cur_g) + abs(b4 - cur_b)) : 99;
            if (!open || diff > 1) {
                if (open) buf_put_n(out, "</b>", 4);
                char tag[] = "<b style=color:#000>";
                tag[16] = HEX[r4];
                tag[17] = HEX[g4];
                tag[18] = HEX[b4];
                buf_put_n(out, tag, 20);
                open = 1;
                cur_r = r4; cur_g = g4; cur_b = b4;
            }
            buf_put_ch(out, c.ch);
        }

        if (open) buf_put_n(out, "</b>", 4);
        buf_put_n(out, "\n", 1);
    }
}

/* ---------- Public Entry Point: Render Full 3D ASCII Frame ---------- */

void r3d_render_frame(Renderer3D *r, const DragonState *d, double time_sec,
                      R3DBuffer *out, bool sse_prefix) {
    if (!r->initialized) r3d_init(r);

    /* Map DragonState normalized sanctuary coordinates into 3D world space */
    FrameCtx ctx;
    ctx.time_sec = (float)time_sec;
    ctx.sql_wx = ((float)d->pos_x - 50.0f) * 0.34f;              /* -17 .. +17 */
    ctx.sql_wz = lerpf(10.0f, -0.35f, clampf(((float)d->pos_y - 36.0f) / 28.0f, 0.0f, 1.0f));
    ctx.sql_wy = terrain_height(ctx.sql_wx, ctx.sql_wz);
    ctx.sql_yaw = (float)d->yaw;
    ctx.sql_scale = (d->stage == STAGE_BABY)  ? 1.08f :
                    (d->stage == STAGE_YOUNG) ? 1.32f :
                    (d->stage == STAGE_ADULT) ? 1.56f : 1.08f;

    /* Temps écoulé depuis la frame précédente (borné : pas de saut après une pause) */
    float dt = clampf((float)(time_sec - r->last_time), 0.0f, 0.1f);
    r->last_time = time_sec;
    float ease = 1.0f - expf(-6.0f * dt); /* rapproche une valeur de sa cible en ~0,5 s */

    /* Phases accumulées : changer de vitesse ne fait plus sauter l'aile ni la queue */
    float flap_hz = (d->moving || d->activity == ACT_PLAY || d->activity == ACT_FIREFLIES) ? 6.2f : 2.5f;
    r->flap_phase = fmodf(r->flap_phase + flap_hz * dt, 2.0f * (float)M_PI);
    r->flap_amp   = lerpf(r->flap_amp, d->moving ? 0.68f : 0.42f, ease);
    r->tail_phase = fmodf(r->tail_phase + (d->moving ? 5.2f : 2.8f) * dt, 2.0f * (float)M_PI);
    r->move_blend = lerpf(r->move_blend, d->moving ? 1.0f : 0.0f, ease);

    ctx.wing_flap  = 0.16f + sinf(r->flap_phase) * r->flap_amp;
    ctx.breath     = sinf(ctx.time_sec * 2.3f);
    ctx.tail_wave  = r->tail_phase;
    ctx.move_blend = r->move_blend;
    ctx.fire_glow = clampf((float)d->fire_timer * 0.55f, 0.0f, 1.0f);

    /* Serene & calm by default; gentle breeze visible mainly during Breeze or Rain */
    ctx.wind_speed = (d->weather == WEATHER_BREEZE) ? 2.35f :
                     (d->weather == WEATHER_RAIN)   ? 2.65f : 0.85f;
    ctx.wind_amp   = (d->weather == WEATHER_BREEZE) ? 0.92f :
                     (d->weather == WEATHER_RAIN)   ? 0.85f : 0.28f;

    /* Gentle cinematic RPG camera parallax tracking SQL */
    float target_cam_x = clampf(ctx.sql_wx * 0.24f, -3.5f, 3.5f);
    r->cam_x = lerpf(r->cam_x, target_cam_x, 0.08f);
    r->cam_y = 10.6f + sinf(ctx.time_sec * 0.42f) * 0.14f;

    /* L'heure affichée avance vers world_hour : un clic Aube/Jour/Nuit ou +2h
       joue un court accéléré du ciel au lieu d'une coupure. Toujours vers l'avant. */
    float target_h = (float)d->world_hour;
    if (r->vis_hour < 0.0f) r->vis_hour = target_h;
    float ahead = fmodf(target_h - r->vis_hour + 24.0f, 24.0f);
    if (ahead > 23.9f) ahead = 0.0f; /* déjà calé (arrondi flottant) */
    float step = fminf(ahead * ease, 8.0f * dt); /* 8 h de jeu par seconde au maximum */
    r->vis_hour = fmodf(r->vis_hour + step, 24.0f);

    SkyEnv env;
    build_sky_env(d, r->vis_hour, time_sec, &env);

    /* 4-pass real-time 3D ASCII pipeline */
    render_sky_and_terrain(r, &env, &ctx, d);
    render_torii_3d(r, &env, &ctx);
    render_trees_3d(r, &env, &ctx);
    render_brazier_3d(r, &env, &ctx);
    render_grass_field_3d(r, &env, &ctx, d);
    render_dragon_3d(r, &env, &ctx, d);
    render_water_and_reflections(r, &env, &ctx, d);
    render_particles_3d(r, &env, &ctx, d);

    serialize_framebuffer(out, sse_prefix);
}
