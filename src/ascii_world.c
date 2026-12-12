#define _POSIX_C_SOURCE 200809L

#include "ascii_world.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

static void sb_init(StrBuf *sb, size_t cap) {
    sb->cap = cap ? cap : 16384;
    sb->len = 0;
    sb->data = malloc(sb->cap);
    if (sb->data) sb->data[0] = '\0';
}

static void sb_grow(StrBuf *sb, size_t extra) {
    if (!sb->data || sb->len + extra + 1 <= sb->cap) return;
    size_t nc = sb->cap * 2;
    while (nc < sb->len + extra + 1) nc *= 2;
    char *p = realloc(sb->data, nc);
    if (!p) {
        free(sb->data);
        sb->data = NULL;
        sb->len = sb->cap = 0;
        return;
    }
    sb->data = p;
    sb->cap = nc;
}

static void sb_append_n(StrBuf *sb, const char *s, size_t n) {
    sb_grow(sb, n);
    if (!sb->data) return;
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void sb_append(StrBuf *sb, const char *s) {
    sb_append_n(sb, s, strlen(s));
}

static void sb_append_escaped(StrBuf *sb, const char *s) {
    for (; *s; ++s) {
        switch (*s) {
            case '<': sb_append_n(sb, "&lt;", 4); break;
            case '>': sb_append_n(sb, "&gt;", 4); break;
            case '&': sb_append_n(sb, "&amp;", 5); break;
            case '"': sb_append_n(sb, "&quot;", 6); break;
            default:  sb_append_n(sb, s, 1); break;
        }
    }
}

static void sb_printf(StrBuf *sb, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n > 0) {
        sb_grow(sb, (size_t)n);
        if (sb->data) {
            vsnprintf(sb->data + sb->len, (size_t)n + 1, fmt, ap2);
            sb->len += (size_t)n;
        }
    }
    va_end(ap2);
}

char *ascii_world_build_page(Renderer3D *r, const DragonState *d, double time_sec) {
    StrBuf sb;
    sb_init(&sb, 96 * 1024);
    if (!sb.data) return NULL;

    DayPhase phase = tamagucci_get_phase(d);
    MoodKind mood = tamagucci_get_mood(d);

    int hour_i = (int)floor(d->world_hour) % 24;
    int min_i = (int)floor((d->world_hour - floor(d->world_hour)) * 60.0);
    if (min_i < 0) min_i = 0;
    if (min_i > 59) min_i = 59;

    /* Render initial live 216x76 3D ASCII frame directly in C */
    R3DBuffer frame;
    r3d_buf_init(&frame, 144 * 1024);
    r3d_render_frame(r, d, time_sec, &frame, false);

    sb_append(&sb,
        "<!DOCTYPE html>\n"
        "<html lang=\"fr\">\n"
        "<head>\n"
        "  <meta charset=\"utf-8\">\n"
        "  <meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
        "  <title>Tamagucci — Sanctuaire 3D de "
    );
    sb_append_escaped(&sb, d->name);
    sb_append(&sb,
        "</title>\n"
        "  <link rel=\"stylesheet\" href=\"/style.css\">\n"
        "</head>\n"
        "<body>\n"
        "<div class=\"app\">\n"
    );

    /* HERO: LIVE 3D ASCII SANCTUARY STREAMED FROM PURE C ENGINE */
    sb_printf(&sb,
        "  <main class=\"stage-shell\">\n"
        "    <section id=\"scene\" class=\"scene\" data-phase=\"%s\" data-weather=\"%s\">\n"
        "      <div class=\"ascii-viewport\">\n"
        "        <div class=\"ascii-frame\">\n"
        "          <pre id=\"ascii-screen\" class=\"ascii-screen\" aria-label=\"Sanctuaire 3D ASCII\">",
        tamagucci_phase_code(phase),
        tamagucci_weather_code(d->weather)
    );
    if (frame.data && frame.len > 0) {
        sb_append_n(&sb, frame.data, frame.len);
    }
    r3d_buf_free(&frame);

    sb_printf(&sb,
        "</pre>\n"
        "          <div class=\"grade-overlay\" aria-hidden=\"true\"></div>\n"
        "        </div>\n"
        "      </div>\n"
        "      <footer class=\"scene-bar\">\n"
        "        <div class=\"world-meta\">\n"
        "          <span id=\"meta-day\">Jour %d</span>\n"
        "          <span class=\"sep\" aria-hidden=\"true\">/</span>\n"
        "          <span id=\"meta-time\">%02d:%02d — %s</span>\n"
        "          <span class=\"sep\" aria-hidden=\"true\">/</span>\n"
        "          <button type=\"button\" class=\"link-btn\" data-action=\"weather\" id=\"meta-weather\">%s</button>\n"
        "        </div>\n"
        "        <div class=\"bar-controls\">\n"
        "          <div class=\"phase-controls\" role=\"group\" aria-label=\"Cycle jour et nuit\">\n"
        "            <button type=\"button\" class=\"chip%s\" id=\"ph-dawn\" data-action=\"phase_dawn\">Aube</button>\n"
        "            <button type=\"button\" class=\"chip%s\" id=\"ph-day\" data-action=\"phase_day\">Jour</button>\n"
        "            <button type=\"button\" class=\"chip%s\" id=\"ph-dusk\" data-action=\"phase_dusk\">Crépuscule</button>\n"
        "            <button type=\"button\" class=\"chip%s\" id=\"ph-night\" data-action=\"phase_night\">Nuit</button>\n"
        "          </div>\n"
        "          <span class=\"sep\" aria-hidden=\"true\">|</span>\n"
        "          <div class=\"speed-controls\" role=\"group\" aria-label=\"Vitesse du temps\">\n"
        "            <button type=\"button\" class=\"chip%s\" id=\"btn-x1\" data-action=\"speed_1\">×1</button>\n"
        "            <button type=\"button\" class=\"chip%s\" id=\"btn-x5\" data-action=\"speed_5\">×5</button>\n"
        "            <button type=\"button\" class=\"chip\" data-action=\"advance\">+2h</button>\n"
        "          </div>\n"
        "        </div>\n"
        "      </footer>\n"
        "    </section>\n"
        "  </main>\n",
        d->world_day,
        hour_i, min_i,
        tamagucci_phase_name(phase),
        tamagucci_weather_name(d->weather),
        phase == PHASE_DAWN  ? " is-active" : "",
        phase == PHASE_DAY   ? " is-active" : "",
        phase == PHASE_DUSK  ? " is-active" : "",
        phase == PHASE_NIGHT ? " is-active" : "",
        d->time_scale == 1 ? " is-active" : "",
        d->time_scale == 5 ? " is-active" : ""
    );

    /* RIGHT RAIL: QUIET ATELIER HUD */
    sb_append(&sb, "  <aside class=\"rail\">\n");
    sb_append(&sb, "    <header class=\"brand\">\n");
    sb_append(&sb, "      <div class=\"brand-top\">\n");
    sb_append(&sb, "        <h1 class=\"title\">Tamagucci</h1>\n");
    sb_printf(&sb, "        <span id=\"hud-style\" class=\"style-pts\">%d ★</span>\n", d->style_points);
    sb_append(&sb, "      </div>\n");
    sb_append(&sb, "      <div class=\"identity\">\n");
    sb_append(&sb, "        <span class=\"dragon-name\" id=\"hud-name\">");
    sb_append_escaped(&sb, d->name);
    sb_append(&sb, "</span>\n");
    sb_printf(&sb, "        <span class=\"dragon-stage\" id=\"hud-stage\">%s</span>\n",
              d->stage == STAGE_ADULT ? tamagucci_variant_name(d->variant) : tamagucci_stage_name(d->stage));
    sb_printf(&sb, "        <span class=\"mood-pill\" id=\"hud-mood\">%s</span>\n",
              tamagucci_mood_name(mood));
    sb_append(&sb, "      </div>\n");
    sb_append(&sb, "      <p class=\"thought\" id=\"hud-thought\">");
    sb_append_escaped(&sb, d->thought);
    sb_append(&sb, "</p>\n");
    sb_append(&sb, "    </header>\n");

    /* 4 Life-Cycle Gauges */
    sb_printf(&sb,
        "    <section class=\"block\" aria-label=\"Jauges vitales\">\n"
        "      <div class=\"gauge\" id=\"g-hunger\" style=\"--val:%.1f%%\">\n"
        "        <div class=\"gauge-head\"><span>Faim</span><output id=\"v-hunger\">%.0f%%</output></div>\n"
        "        <div class=\"track\"><div class=\"fill fill-hunger\"></div></div>\n"
        "      </div>\n"
        "      <div class=\"gauge\" id=\"g-energy\" style=\"--val:%.1f%%\">\n"
        "        <div class=\"gauge-head\"><span>Énergie</span><output id=\"v-energy\">%.0f%%</output></div>\n"
        "        <div class=\"track\"><div class=\"fill fill-energy\"></div></div>\n"
        "      </div>\n"
        "      <div class=\"gauge\" id=\"g-happiness\" style=\"--val:%.1f%%\">\n"
        "        <div class=\"gauge-head\"><span>Bonheur</span><output id=\"v-happiness\">%.0f%%</output></div>\n"
        "        <div class=\"track\"><div class=\"fill fill-happiness\"></div></div>\n"
        "      </div>\n"
        "      <div class=\"gauge\" id=\"g-health\" style=\"--val:%.1f%%\">\n"
        "        <div class=\"gauge-head\"><span>Santé</span><output id=\"v-health\">%.0f%%</output></div>\n"
        "        <div class=\"track\"><div class=\"fill fill-health\"></div></div>\n"
        "      </div>\n"
        "    </section>\n",
        d->hunger, d->hunger,
        d->energy, d->energy,
        d->happiness, d->happiness,
        d->health, d->health
    );

    /* Care Actions (with server-driven cooldown & fullness state) */
    bool feed_full = (d->stage != STAGE_EGG && d->hunger >= 99.5);
    bool heal_full = (!d->sick && d->health >= 85.0);
    bool play_low  = (d->stage != STAGE_EGG && d->energy < 12.0);
    bool sleep_off = (!d->alive || d->stage == STAGE_EGG);
    sb_printf(&sb,
        "    <section class=\"block\">\n"
        "      <h2 class=\"block-title\">Soins</h2>\n"
        "      <div class=\"btn-grid\">\n"
        "        <button type=\"button\" class=\"act-btn%s\" id=\"btn-feed\" data-action=\"feed\"%s><span class=\"act-lbl\">Nourrir</span><span class=\"act-meta\">%s</span></button>\n"
        "        <button type=\"button\" class=\"act-btn%s\" id=\"btn-play\" data-action=\"play\"%s><span class=\"act-lbl\">Jouer</span><span class=\"act-meta\">%s</span></button>\n"
        "        <button type=\"button\" class=\"act-btn%s\" id=\"btn-sleep\" data-action=\"sleep\"%s><span class=\"act-lbl\">%s</span><span class=\"act-meta\"></span></button>\n"
        "        <button type=\"button\" class=\"act-btn%s\" id=\"btn-heal\" data-action=\"heal\"%s><span class=\"act-lbl\">Soigner</span><span class=\"act-meta\">%s</span></button>\n"
        "        <button type=\"button\" class=\"act-btn act-wide%s\" id=\"btn-pet\" data-action=\"pet\"%s><span class=\"act-lbl\">Caresser</span><span class=\"act-meta\"></span></button>\n"
        "      </div>\n"
        "    </section>\n",
        (!d->alive || feed_full) ? " is-full" : "", (!d->alive || feed_full) ? " disabled" : "", feed_full ? "Repu" : "",
        (!d->alive || play_low)  ? " is-full" : "", (!d->alive || play_low)  ? " disabled" : "", play_low  ? "Épuisé" : "",
        sleep_off ? " is-full" : "", sleep_off ? " disabled" : "", d->sleeping ? "Réveiller" : "Dormir",
        (!d->alive || heal_full) ? " is-full" : "", (!d->alive || heal_full) ? " disabled" : "", heal_full ? "Sain" : "",
        !d->alive ? " is-full" : "", !d->alive ? " disabled" : ""
    );

    /* Gucci Dressing Room (balanced 2x3 grid) */
    sb_append(&sb,
        "    <section class=\"block\">\n"
        "      <h2 class=\"block-title\">Dressing Gucci</h2>\n"
        "      <div class=\"wardrobe\" id=\"hud-wardrobe\">\n"
    );
    for (int i = 0; i < ACC_COUNT; ++i) {
        bool unlocked = (d->accessories_unlocked & (1u << i)) != 0;
        bool equipped = (d->accessory_equipped == (AccessoryKind)i);
        int cost = tamagucci_accessory_cost((AccessoryKind)i);
        sb_printf(&sb,
            "        <button type=\"button\" class=\"acc-btn%s%s\" data-action=\"equip_%d\"%s title=\"Débloqué à %d ★\">"
            "<span class=\"acc-name\">%s</span>"
            "<span class=\"acc-cost\">%d ★</span>"
            "</button>\n",
            unlocked ? "" : " is-locked",
            equipped ? " is-equipped" : "",
            i,
            unlocked ? "" : " disabled",
            cost,
            tamagucci_accessory_name((AccessoryKind)i),
            cost
        );
    }
    sb_append(&sb, "      </div>\n    </section>\n");

    /* History Journal & Save Controls */
    sb_append(&sb,
        "    <section class=\"block block-log\">\n"
        "      <div class=\"block-head\">\n"
        "        <h2 class=\"block-title\">Journal</h2>\n"
        "        <div class=\"save-links\">\n"
        "          <button type=\"button\" class=\"link-btn\" data-action=\"save\">Sauvegarder</button>\n"
        "          <button type=\"button\" class=\"link-btn link-danger\" data-action=\"reset\">Nouvel œuf</button>\n"
        "        </div>\n"
        "      </div>\n"
        "      <ul class=\"history\" id=\"hud-history\">\n"
    );
    int limit = d->history_count < 14 ? d->history_count : 14;
    for (int i = 0; i < limit; ++i) {
        sb_append(&sb, "        <li><time>");
        sb_append_escaped(&sb, d->history[i].timestamp);
        sb_append(&sb, "</time> <b>");
        sb_append_escaped(&sb, d->history[i].action);
        sb_append(&sb, "</b> ");
        sb_append_escaped(&sb, d->history[i].detail);
        sb_append(&sb, "</li>\n");
    }
    sb_append(&sb,
        "      </ul>\n"
        "    </section>\n"
        "  </aside>\n"
        "</div>\n"
        "<dialog id=\"name-dialog\" class=\"name-dialog\" aria-labelledby=\"name-title\">\n"
        "  <form id=\"name-form\" method=\"dialog\">\n"
        "    <h2 id=\"name-title\">Un œuf vient d'arriver</h2>\n"
        "    <p>Il n'éclora pas avant d'avoir un nom.</p>\n"
        "    <label for=\"name-input\">Nom de ton Tamagucci</label>\n"
        "    <input id=\"name-input\" name=\"name\" maxlength=\"16\" autocomplete=\"off\" required placeholder=\"SQL\">\n"
        "    <button type=\"submit\" class=\"name-ok\">Valider le nom</button>\n"
        "  </form>\n"
        "</dialog>\n"
        "<script src=\"/app.js\" defer></script>\n"
        "</body>\n"
        "</html>\n"
    );

    return sb.data;
}
