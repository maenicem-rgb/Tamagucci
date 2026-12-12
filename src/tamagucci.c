#define _POSIX_C_SOURCE 200809L

#include "tamagucci.h"

#include <math.h>
#include <stdio.h>
#include <ctype.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* At x1, 1 real second = 0.20 in-game hours => full 24h day/night cycle every 2 minutes! */
static const double HOURS_PER_REAL_SECOND = 0.20;

static double clampd(double v, double lo, double hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static double wrap_angle(double a) {
    while (a > M_PI) a -= 2.0 * M_PI;
    while (a < -M_PI) a += 2.0 * M_PI;
    return a;
}

static uint32_t next_rng(DragonState *d) {
    uint32_t x = d->rng_state ? d->rng_state : 0x51A9F321u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    d->rng_state = x;
    return x;
}

static double rand_unit(DragonState *d) {
    return (double)(next_rng(d) & 0xFFFFFFu) / (double)0x1000000u;
}

/* Copie src dans dst en remplaçant le mot entier `from` par `to` (les textes du jeu disent "SQL"). */
static void replace_word(char *dst, size_t cap, const char *src, const char *from, const char *to) {
    size_t flen = strlen(from), tlen = strlen(to), o = 0;
    for (const char *p = src; *p && o + 1 < cap;) {
        bool before_ok = (p == src) || !isalnum((unsigned char)p[-1]);
        if (flen && before_ok && strncmp(p, from, flen) == 0 && !isalnum((unsigned char)p[flen])) {
            for (size_t i = 0; i < tlen && o + 1 < cap; ++i) dst[o++] = to[i];
            p += flen;
        } else {
            dst[o++] = *p++;
        }
    }
    dst[o] = '\0';
}

static void set_thought(DragonState *d, const char *text, const char *emote) {
    replace_word(d->thought, sizeof(d->thought), text, "SQL", d->name);
    snprintf(d->emote, sizeof(d->emote), "%s", emote ? emote : "");
}

void tamagucci_add_history(DragonState *d, const char *action, const char *detail) {
    time_t now = time(NULL);
    struct tm tm_buf;
    localtime_r(&now, &tm_buf);

    int shift = d->history_count < TAMAGUCCI_MAX_HISTORY ? d->history_count : TAMAGUCCI_MAX_HISTORY - 1;
    for (int i = shift; i > 0; --i) {
        d->history[i] = d->history[i - 1];
    }

    strftime(d->history[0].timestamp, sizeof(d->history[0].timestamp), "%d/%m %H:%M:%S", &tm_buf);
    snprintf(d->history[0].action, sizeof(d->history[0].action), "%s", action);
    replace_word(d->history[0].detail, sizeof(d->history[0].detail), detail, "SQL", d->name);

    if (d->history_count < TAMAGUCCI_MAX_HISTORY) {
        d->history_count++;
    }
    d->dirty = true;
}

int tamagucci_accessory_cost(AccessoryKind a) {
    switch (a) {
        case ACC_NONE:   return 0;
        case ACC_SCARF:  return 15;
        case ACC_SHADES: return 30;
        case ACC_BUCKET: return 55;
        case ACC_CHAIN:  return 85;
        case ACC_CROWN:  return 120;
        default:         return 999;
    }
}

void tamagucci_update_unlocks(DragonState *d) {
    uint32_t prev = d->accessories_unlocked;
    d->accessories_unlocked |= (1u << ACC_NONE);

    if (d->style_points >= tamagucci_accessory_cost(ACC_SCARF) || d->stage >= STAGE_BABY) {
        d->accessories_unlocked |= (1u << ACC_SCARF);
    }
    if (d->style_points >= tamagucci_accessory_cost(ACC_SHADES)) {
        d->accessories_unlocked |= (1u << ACC_SHADES);
    }
    if (d->style_points >= tamagucci_accessory_cost(ACC_BUCKET) || d->stage >= STAGE_YOUNG) {
        d->accessories_unlocked |= (1u << ACC_BUCKET);
    }
    if (d->style_points >= tamagucci_accessory_cost(ACC_CHAIN)) {
        d->accessories_unlocked |= (1u << ACC_CHAIN);
    }
    if (d->style_points >= tamagucci_accessory_cost(ACC_CROWN) || d->stage >= STAGE_ADULT) {
        d->accessories_unlocked |= (1u << ACC_CROWN);
    }

    uint32_t newly = d->accessories_unlocked & ~prev;
    if (newly) {
        for (int i = 1; i < ACC_COUNT; ++i) {
            if (newly & (1u << i)) {
                char msg[TAMAGUCCI_MAX_MSG];
                snprintf(msg, sizeof(msg), "Accessoire débloqué : %s.", tamagucci_accessory_name((AccessoryKind)i));
                tamagucci_add_history(d, "DRESSING", msg);
            }
        }
    }
}

void tamagucci_init_default(DragonState *d, const char *name) {
    memset(d, 0, sizeof(*d));
    snprintf(d->name, sizeof(d->name), "%s", (name && name[0]) ? name : "SQL");

    d->stage = STAGE_EGG;
    d->variant = VARIANT_STANDARD;
    d->alive = true;
    d->sick = false;
    d->sleeping = false;

    d->age_hours = 0.0;
    d->care_accumulator = 85.0;
    d->care_samples = 1;
    d->style_points = 10;

    d->hunger = 86.0;
    d->energy = 92.0;
    d->happiness = 84.0;
    d->health = 100.0;

    /* Nestled in the glowing sanctuary clearing near the warm brazier */
    d->pos_x = 62.0;
    d->pos_y = 52.0;
    d->target_x = 62.0;
    d->target_y = 52.0;
    d->facing = -1;
    d->yaw = 2.65;
    d->walk_phase = 0.0;
    d->fire_timer = 0.0;
    d->moving = false;
    d->ai_timer = 2.8;
    d->activity = ACT_IDLE;
    d->activity_timer = 0.0;

    /* Start at golden dusk transitioning into moonlit night so the cycle is immediately vivid */
    d->world_hour = 19.6;
    d->world_day = 1;
    d->weather = WEATHER_FIREFLIES;
    d->weather_timer = 70.0;
    d->time_scale = 1;

    d->accessories_unlocked = (1u << ACC_NONE);
    d->accessory_equipped = ACC_NONE;

    d->rng_state = (uint32_t)time(NULL) ^ 0xA53C91E7u;
    d->last_saved = time(NULL);
    d->dirty = true;

    set_thought(d, "L'œuf de SQL frémit doucement… éclosion dans quelques secondes !", "✦");
    tamagucci_add_history(d, "SANCTUAIRE", "L'œuf de SQL est prêt à éclore dans la clairière.");
}

DayPhase tamagucci_get_phase(const DragonState *d) {
    double h = d->world_hour;
    if (h >= 5.5 && h < 8.5)   return PHASE_DAWN;
    if (h >= 8.5 && h < 17.5)  return PHASE_DAY;
    if (h >= 17.5 && h < 20.5) return PHASE_DUSK;
    return PHASE_NIGHT;
}

MoodKind tamagucci_get_mood(const DragonState *d) {
    if (!d->alive) return MOOD_DEPARTED;
    if (d->stage == STAGE_EGG) return MOOD_HATCHING;
    if (d->sleeping) return MOOD_SLEEPING;
    if (d->sick) return MOOD_SICK;
    if (d->activity == ACT_FISH || d->activity == ACT_FORAGE ||
        d->activity == ACT_FIREFLIES || d->activity == ACT_PLAY) {
        return MOOD_ACTIVE;
    }
    if (d->hunger < 28.0) return MOOD_HUNGRY;
    if (d->energy < 25.0) return MOOD_TIRED;
    if (d->happiness < 32.0) return MOOD_SAD;
    if (d->hunger >= 75.0 && d->energy >= 68.0 && d->happiness >= 78.0 && d->health >= 82.0) {
        return MOOD_RADIANT;
    }
    if (d->pos_y >= 56.0) return MOOD_CURIOUS;
    return MOOD_PEACEFUL;
}

static void check_evolution(DragonState *d) {
    if (!d->alive) return;

    double avg_care = d->care_samples > 0 ? (d->care_accumulator / (double)d->care_samples) : 75.0;
    char msg[TAMAGUCCI_MAX_MSG];

    if (d->stage == STAGE_EGG && (d->age_hours >= 1.2 || d->style_points >= 20)) {
        d->stage = STAGE_BABY;
        d->pos_x = 50.0;
        d->pos_y = 54.0;
        d->target_x = 46.0;
        d->target_y = 57.0;
        d->fire_timer = 2.6;
        d->style_points += 18;
        snprintf(msg, sizeof(msg), "%s vient d'éclore ! Un petit dragonnet déploie ses ailes.", d->name);
        set_thought(d, msg, "★");
        tamagucci_add_history(d, "ÉCLOSION", msg);
        tamagucci_update_unlocks(d);
        d->dirty = true;
    } else if (d->stage == STAGE_BABY && d->age_hours >= 10.0 && d->style_points >= 45) {
        d->stage = STAGE_YOUNG;
        if (!d->sleeping) d->fire_timer = 3.0;
        d->style_points += 25;
        snprintf(msg, sizeof(msg), "%s grandit et devient un Jeune Dragonnet vif et agile.", d->name);
        set_thought(d, msg, "✦");
        tamagucci_add_history(d, "ÉVOLUTION", msg);
        tamagucci_update_unlocks(d);
        d->dirty = true;
    } else if (d->stage == STAGE_YOUNG && d->age_hours >= 24.0 && d->style_points >= 100) {
        d->stage = STAGE_ADULT;
        if (!d->sleeping) d->fire_timer = 3.6;
        if (avg_care >= 76.0) {
            d->variant = VARIANT_GOLD;
        } else if (avg_care >= 50.0) {
            d->variant = VARIANT_WILD;
        } else {
            d->variant = VARIANT_MIST;
        }
        d->style_points += 40;
        snprintf(msg, sizeof(msg), "%s atteint sa forme adulte : %s !", d->name, tamagucci_variant_name(d->variant));
        set_thought(d, msg, "♛");
        tamagucci_add_history(d, "ÉVOLUTION", msg);
        tamagucci_update_unlocks(d);
        d->dirty = true;
    }
}

static void pick_autonomous_destination(DragonState *d) {
    if (d->stage == STAGE_EGG) {
        d->target_x = 62.0;
        d->target_y = 52.0;
        d->moving = false;
        return;
    }
    if (d->sleeping) {
        d->target_x = d->pos_x;
        d->target_y = d->pos_y;
        d->moving = false;
        d->ai_timer = 4.0;
        return;
    }

    double roll = rand_unit(d);
    if (d->energy < 35.0 && roll < 0.55) {
        d->target_x = 66.0 + rand_unit(d) * 7.0;
        d->target_y = 44.0 + rand_unit(d) * 7.0;
        set_thought(d, "SQL se rapproche des braises chaudes pour reprendre des forces.", "·");
    } else if (roll < 0.36) {
        d->target_x = 34.0 + rand_unit(d) * 30.0;
        d->target_y = 58.0 + rand_unit(d) * 5.0;
        if (tamagucci_get_phase(d) == PHASE_NIGHT) {
            set_thought(d, "SQL contemple le reflet de la lune dans la rivière.", "☾");
        } else if (tamagucci_get_phase(d) == PHASE_DAY) {
            set_thought(d, "SQL observe les éclats de soleil sur l'eau claire.", "☀");
        } else {
            set_thought(d, "SQL longe la berge en regardant son reflet onduler.", "~");
        }
    } else if (roll < 0.62) {
        d->target_x = 24.0 + rand_unit(d) * 14.0;
        d->target_y = 42.0 + rand_unit(d) * 10.0;
        set_thought(d, "SQL renifle les fleurs sous l'arbre aux lanternes.", "✿");
    } else if (roll < 0.84) {
        d->target_x = 34.0 + rand_unit(d) * 32.0;
        d->target_y = 38.0 + rand_unit(d) * 16.0;
        set_thought(d, "SQL flâne dans les fougères agitées par le vent.", "✦");
    } else {
        d->target_x = 62.0 + rand_unit(d) * 11.0;
        d->target_y = 42.0 + rand_unit(d) * 11.0;
        set_thought(d, "SQL joue avec les étincelles du braséro.", "*");
    }

    d->activity = ACT_WANDER;
    d->ai_timer = 5.0 + rand_unit(d) * 5.0;
}

static void finish_activity_if_done(DragonState *d, double dt) {
    if (d->activity_timer <= 0.0) return;

    d->activity_timer -= dt;
    if (d->activity_timer > 0.0) return;

    d->activity_timer = 0.0;
    ActivityKind done = d->activity;
    d->activity = ACT_IDLE;

    if (done == ACT_FISH) {
        d->hunger = clampd(d->hunger + 18.0, 0.0, 100.0);
        d->happiness = clampd(d->happiness + 14.0, 0.0, 100.0);
        d->energy = clampd(d->energy - 6.0, 0.0, 100.0);
        d->style_points += 14;
        d->fire_timer = 1.6;
        set_thought(d, "SQL attrape une carpe lumineuse dans le bassin !", "≈");
        tamagucci_add_history(d, "PÊCHE", "Pêche réussie au bassin (+18 faim, +14 bonheur, +14 style).");
    } else if (done == ACT_FORAGE) {
        d->hunger = clampd(d->hunger + 22.0, 0.0, 100.0);
        d->health = clampd(d->health + 8.0, 0.0, 100.0);
        d->style_points += 12;
        set_thought(d, "SQL croque des baies dorées tombées de l'arbre sacré.", "✿");
        tamagucci_add_history(d, "CUEILLETTE", "Baies lumineuses récoltées (+22 faim, +8 santé, +12 style).");
    } else if (done == ACT_FIREFLIES) {
        d->happiness = clampd(d->happiness + 24.0, 0.0, 100.0);
        d->energy = clampd(d->energy - 10.0, 0.0, 100.0);
        d->style_points += 20;
        d->fire_timer = 2.0;
        set_thought(d, "SQL bondit dans les herbes entouré d'un nuage de lucioles !", "✦");
        tamagucci_add_history(d, "LUCIOLES", "Chasse aux lucioles (+24 bonheur, +20 style).");
    } else if (done == ACT_PLAY) {
        set_thought(d, "SQL secoue joyeusement ses ailes après avoir soufflé des braises.", "♥");
    }

    tamagucci_update_unlocks(d);
    d->dirty = true;
}

static void step_world_simulation(DragonState *d, double dh) {
    d->world_hour += dh;
    while (d->world_hour >= 24.0) {
        d->world_hour -= 24.0;
        d->world_day++;
    }

    if (!d->alive) return;

    d->age_hours += dh;

    if (d->stage == STAGE_EGG) {
        d->hunger = clampd(d->hunger - 0.3 * dh, 50.0, 100.0);
        d->energy = clampd(d->energy - 0.2 * dh, 55.0, 100.0);
        d->happiness = clampd(d->happiness + 0.2 * dh, 55.0, 100.0);
        check_evolution(d);
        return;
    }

    /* Gentle balanced decay rates matched to 2-minute 24h cycle */
    if (d->sleeping) {
        d->energy = clampd(d->energy + 6.5 * dh, 0.0, 100.0);
        d->hunger = clampd(d->hunger - 0.65 * dh, 0.0, 100.0);
        if (d->hunger > 20.0 && !d->sick) {
            d->health = clampd(d->health + 3.2 * dh, 0.0, 100.0);
        }
        /* Auto-wake once fully rested (unless user started a cozy nap at full energy or min nap timer active) */
        if (d->energy >= 99.9 && d->sleep_lock >= 0.0 && d->sleep_lock < 0.001) {
            d->energy = 100.0;
            d->sleeping = false;
            d->sleep_lock = 0.0;
            d->activity = ACT_IDLE;
            d->fire_timer = 1.6;
            set_thought(d, "SQL s'étire en soufflant une flammèche : bien reposé !", "☀");
            tamagucci_add_history(d, "RÉVEIL", "SQL se réveille en pleine forme.");
            d->dirty = true;
        }
    } else {
        double weather_mood_mod = (d->weather == WEATHER_RAIN) ? -0.6 :
                                  (d->weather == WEATHER_FIREFLIES) ? 0.45 : 0.0;
        d->hunger = clampd(d->hunger - 1.55 * dh, 0.0, 100.0);
        d->energy = clampd(d->energy - 1.25 * dh, 0.0, 100.0);
        d->happiness = clampd(d->happiness + (-1.05 + weather_mood_mod) * dh, 0.0, 100.0);

        if (d->hunger < 20.0) {
            d->happiness = clampd(d->happiness - 1.4 * dh, 0.0, 100.0);
        }
        /* Exhaustion auto-sleep right on the spot when energy drops below 15% */
        if (d->energy < 15.0) {
            d->sleeping = true;
            d->sleep_lock = 0.0;
            d->activity = ACT_REST;
            d->activity_timer = 0.0;
            d->target_x = d->pos_x;
            d->target_y = d->pos_y;
            d->moving = false;
            d->fire_timer = 0.0;
            set_thought(d, "SQL est épuisé : il s'endort paisiblement sur place…", "z");
            tamagucci_add_history(d, "SOMMEIL", "SQL tombe de fatigue et s'endort sur place.");
            d->dirty = true;
        }
    }

    if (d->sick) {
        d->health = clampd(d->health - 1.9 * dh, 0.0, 100.0);
        d->happiness = clampd(d->happiness - 0.9 * dh, 0.0, 100.0);
    } else if (d->hunger < 14.0 || d->energy < 10.0) {
        d->health = clampd(d->health - 1.6 * dh, 0.0, 100.0);
        if (d->health < 45.0 && rand_unit(d) < 0.03 * dh) {
            d->sick = true;
            set_thought(d, "SQL frissonne, ses écailles pâlissent… il a besoin de soins !", "!");
            tamagucci_add_history(d, "MALADIE", "SQL tombe malade par manque de soins.");
        }
    } else if (d->hunger > 50.0 && d->energy > 40.0 && d->happiness > 40.0) {
        d->health = clampd(d->health + 1.1 * dh, 0.0, 100.0);
    }

    double instant_care = (d->hunger + d->energy + d->happiness + d->health) * 0.25;
    d->care_accumulator += instant_care * dh;
    d->care_samples += (dh > 0.0001) ? 1 : 0;
    if (d->care_samples > 200) {
        d->care_accumulator = (d->care_accumulator / (double)d->care_samples) * 50.0;
        d->care_samples = 50;
    }

    if (d->health <= 0.0) {
        d->health = 0.0;
        d->alive = false;
        d->sleeping = false;
        d->moving = false;
        d->activity = ACT_IDLE;
        set_thought(d, "SQL s'est dissous en une nuée de braises dans la nuit du sanctuaire.", "✧");
        tamagucci_add_history(d, "DÉPART", "SQL a quitté le sanctuaire. Vous pouvez accueillir un nouvel œuf.");
        d->dirty = true;
        return;
    }

    check_evolution(d);
}

bool tamagucci_set_name(DragonState *d, const char *name) {
    char clean[TAMAGUCCI_MAX_NAME];
    size_t o = 0;
    while (*name == ' ') name++;
    for (const unsigned char *p = (const unsigned char *)name; *p && o + 1 < sizeof(clean); ++p) {
        if (*p >= 0x20 && *p != 0x7f) clean[o++] = (char)*p;
    }
    size_t i = o;   /* ne pas couper un caractère UTF-8 en deux */
    while (i > 0 && ((unsigned char)clean[i - 1] & 0xC0) == 0x80) i--;
    if (i > 0) {
        unsigned char lead = (unsigned char)clean[i - 1];
        size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (o - (i - 1) < need) o = i - 1;
    }
    while (o > 0 && clean[o - 1] == ' ') o--;
    clean[o] = '\0';
    if (o == 0) return false;

    char old[TAMAGUCCI_MAX_NAME], tmp[TAMAGUCCI_MAX_MSG];
    snprintf(old, sizeof(old), "%s", d->name);
    snprintf(d->name, sizeof(d->name), "%s", clean);
    for (int i = 0; i < d->history_count; ++i) {   /* les lignes déjà écrites prennent le nouveau nom */
        replace_word(tmp, sizeof(tmp), d->history[i].detail, old, d->name);
        snprintf(d->history[i].detail, sizeof(d->history[i].detail), "%s", tmp);
    }
    replace_word(tmp, sizeof(tmp), d->thought, old, d->name);
    snprintf(d->thought, sizeof(d->thought), "%s", tmp);

    if (!d->named) {
        d->named = true;
        snprintf(tmp, sizeof(tmp), "Ton œuf s'appelle %s.", d->name);
        tamagucci_add_history(d, "NOM", tmp);
    }
    d->dirty = true;
    return true;
}

void tamagucci_tick(DragonState *d, double dt_seconds) {
    if (dt_seconds <= 0.0) return;
    if (!d->named) return;   /* l'œuf attend son nom : rien ne bouge, il ne peut pas éclore */
    if (dt_seconds > 0.25) dt_seconds = 0.25;

    int scale = (d->time_scale == 5) ? 5 : 1;
    double dh = dt_seconds * HOURS_PER_REAL_SECOND * (double)scale;

    step_world_simulation(d, dh);

    if (d->fire_timer > 0.0) {
        d->fire_timer -= dt_seconds;
        if (d->fire_timer < 0.0) d->fire_timer = 0.0;
    }
    if (d->sleep_lock > 0.0) {
        d->sleep_lock -= dt_seconds;
        if (d->sleep_lock < 0.0) d->sleep_lock = 0.0;
    }

    /* Care action cooldowns scale with game time speed (x1 or x5) */
    double cd_dt = dt_seconds * (double)scale;
    if (d->cd_feed > 0.0) { d->cd_feed -= cd_dt; if (d->cd_feed < 0.0) d->cd_feed = 0.0; }
    if (d->cd_play > 0.0) { d->cd_play -= cd_dt; if (d->cd_play < 0.0) d->cd_play = 0.0; }
    if (d->cd_heal > 0.0) { d->cd_heal -= cd_dt; if (d->cd_heal < 0.0) d->cd_heal = 0.0; }
    if (d->cd_pet  > 0.0) { d->cd_pet  -= cd_dt; if (d->cd_pet  < 0.0) d->cd_pet  = 0.0; }

    /* Weather progression */
    d->weather_timer -= dt_seconds * (double)scale;
    if (d->weather_timer <= 0.0) {
        DayPhase phase = tamagucci_get_phase(d);
        double r = rand_unit(d);
        if (phase == PHASE_NIGHT || phase == PHASE_DUSK) {
            if (r < 0.42)      d->weather = WEATHER_FIREFLIES;
            else if (r < 0.70) d->weather = WEATHER_CLEAR;
            else if (r < 0.86) d->weather = WEATHER_BREEZE;
            else               d->weather = WEATHER_RAIN;
        } else {
            if (r < 0.48)      d->weather = WEATHER_CLEAR;
            else if (r < 0.80) d->weather = WEATHER_BREEZE;
            else               d->weather = WEATHER_RAIN;
        }
        d->weather_timer = 65.0 + rand_unit(d) * 55.0;
    }

    if (!d->alive) return;

    finish_activity_if_done(d, dt_seconds);

    /* While sleeping, SQL remains strictly in place without walking or turning */
    if (d->sleeping) {
        d->target_x = d->pos_x;
        d->target_y = d->pos_y;
        d->moving = false;
        return;
    }

    /* Smooth 3D autonomous movement & heading rotation */
    double dx = d->target_x - d->pos_x;
    double dy = d->target_y - d->pos_y;
    double dist = sqrt(dx * dx + dy * dy);

    if (dist > 0.5 && d->stage != STAGE_EGG) {
        double speed = (d->activity == ACT_FIREFLIES || d->activity == ACT_PLAY) ? 16.0 : 9.2;
        double step = speed * dt_seconds;
        if (step >= dist) {
            d->pos_x = d->target_x;
            d->pos_y = d->target_y;
            d->moving = false;
        } else {
            d->pos_x += (dx / dist) * step;
            d->pos_y += (dy / dist) * step;
            d->moving = true;
            d->walk_phase += dt_seconds * (speed * 0.85);
        }
        if (fabs(dx) > 0.25) {
            d->facing = (dx >= 0.0) ? 1 : -1;
        }
        double desired_yaw = atan2(-dy, dx);
        double diff = wrap_angle(desired_yaw - d->yaw);
        d->yaw = wrap_angle(d->yaw + diff * clampd(dt_seconds * 4.5, 0.0, 1.0));
    } else {
        d->moving = false;
        /* Gently face camera slightly at 3/4 angle when idle */
        double idle_yaw = (d->facing >= 0) ? -0.35 : (M_PI + 0.35);
        double diff = wrap_angle(idle_yaw - d->yaw);
        d->yaw = wrap_angle(d->yaw + diff * clampd(dt_seconds * 2.2, 0.0, 1.0));
    }

    if (d->activity_timer <= 0.0) {
        d->ai_timer -= dt_seconds;
        if (d->ai_timer <= 0.0) {
            pick_autonomous_destination(d);
        }
    }
}

bool tamagucci_action_feed(DragonState *d) {
    if (!d->alive) return false;
    if (d->cd_feed > 0.05) return false;
    if (d->stage == STAGE_EGG) {
        d->style_points += 10;
        d->age_hours += 0.9;
        d->fire_timer = 1.5;
        d->cd_feed = TAMAGUCCI_CD_FEED;
        set_thought(d, "Tu réchauffes l'œuf de SQL avec des braises sucrées : il remue !", "♥");
        tamagucci_add_history(d, "CHALEUR", "L'œuf de SQL absorbe la chaleur et frémit.");
        check_evolution(d);
        tamagucci_update_unlocks(d);
        d->dirty = true;
        return true;
    }
    if (d->hunger >= 99.5) {
        set_thought(d, "SQL est déjà repu : attends qu'il ait à nouveau faim.", "·");
        return false;
    }
    d->sleeping = false;
    d->sleep_lock = 0.0;
    d->hunger = clampd(d->hunger + 26.0, 0.0, 100.0);
    d->happiness = clampd(d->happiness + 8.0, 0.0, 100.0);
    d->health = clampd(d->health + 4.0, 0.0, 100.0);
    d->style_points += 8;
    d->fire_timer = 2.2;
    d->cd_feed = TAMAGUCCI_CD_FEED;
    d->activity = ACT_IDLE;
    d->activity_timer = 0.0;
    set_thought(d, "SQL dévore des baies chaudes en soufflant de jolies étincelles.", "♥");
    tamagucci_add_history(d, "NOURRIR", "Baies chaudes offertes (+26 faim, +8 bonheur).");
    tamagucci_update_unlocks(d);
    d->dirty = true;
    return true;
}

bool tamagucci_action_play(DragonState *d) {
    if (!d->alive) return false;
    if (d->cd_play > 0.05) return false;
    if (d->stage == STAGE_EGG) {
        d->style_points += 10;
        d->age_hours += 0.9;
        d->cd_play = TAMAGUCCI_CD_PLAY;
        set_thought(d, "Tu tapotes doucement la coquille : SQL répond de l'intérieur !", "♪");
        tamagucci_add_history(d, "ÉVEIL", "L'œuf de SQL oscille joyeusement.");
        check_evolution(d);
        tamagucci_update_unlocks(d);
        d->dirty = true;
        return true;
    }
    if (d->energy < 12.0) {
        set_thought(d, "SQL est trop fatigué pour jouer : laisse-le dormir un peu.", "z");
        return false;
    }
    d->sleeping = false;
    d->sleep_lock = 0.0;
    d->happiness = clampd(d->happiness + 22.0, 0.0, 100.0);
    d->energy = clampd(d->energy - 11.0, 0.0, 100.0);
    d->hunger = clampd(d->hunger - 6.0, 0.0, 100.0);
    d->style_points += 14;
    d->fire_timer = 3.2;
    d->cd_play = TAMAGUCCI_CD_PLAY;
    d->activity = ACT_PLAY;
    d->activity_timer = 4.0;
    d->target_x = 44.0 + rand_unit(d) * 18.0;
    d->target_y = 46.0 + rand_unit(d) * 10.0;
    set_thought(d, "SQL fait des pirouettes et crache une gerbe de braises dorées !", "♪");
    tamagucci_add_history(d, "JOUER", "Partie de voltige dans la clairière (+22 bonheur, +14 style).");
    tamagucci_update_unlocks(d);
    d->dirty = true;
    return true;
}

bool tamagucci_action_toggle_sleep(DragonState *d) {
    if (!d->alive || d->stage == STAGE_EGG) return false;
    d->sleeping = !d->sleeping;
    d->activity_timer = 0.0;
    if (d->sleeping) {
        d->activity = ACT_REST;
        /* Stay strictly in place wherever SQL currently is */
        d->target_x = d->pos_x;
        d->target_y = d->pos_y;
        d->moving = false;
        d->fire_timer = 0.0;
        d->sleep_lock = (d->energy >= 98.0) ? -1.0 : 10.0;
        if (d->stage == STAGE_BABY) {
            set_thought(d, "SQL se met en petite boule sur place et s'endort paisiblement.", "z");
        } else if (d->stage == STAGE_YOUNG) {
            set_thought(d, "SQL se love sur place dans l'herbe et ferme les yeux.", "z");
        } else {
            set_thought(d, "SQL replie ses grandes ailes sur place et s'assoupit majestueusement.", "z");
        }
        tamagucci_add_history(d, "DORMIR", "SQL s'endort paisiblement sur place.");
    } else {
        d->sleep_lock = 0.0;
        d->activity = ACT_IDLE;
        d->fire_timer = 1.4;
        set_thought(d, "SQL ouvre doucement ses yeux dorés et déplie ses ailes.", "✦");
        tamagucci_add_history(d, "RÉVEIL", "SQL se réveille doucement.");
    }
    d->dirty = true;
    return true;
}

bool tamagucci_action_heal(DragonState *d) {
    if (!d->alive) return false;
    if (d->cd_heal > 0.05) return false;
    if (!d->sick && d->health >= 85.0) {
        set_thought(d, "SQL est en pleine santé : aucun soin nécessaire pour l'instant.", "·");
        return false;
    }
    bool was_sick = d->sick;
    d->sick = false;
    d->health = clampd(d->health + 30.0, 0.0, 100.0);
    d->energy = clampd(d->energy + 6.0, 0.0, 100.0);
    d->style_points += 6;
    d->cd_heal = TAMAGUCCI_CD_HEAL;
    if (was_sick) {
        set_thought(d, "L'élixir de source thermale guérit SQL : ses écailles brillent à nouveau !", "✚");
        tamagucci_add_history(d, "SOIGNER", "SQL est guéri grâce à l'élixir (+30 santé).");
    } else {
        set_thought(d, "Un bain d'eau minérale revigore les écailles de SQL.", "✚");
        tamagucci_add_history(d, "SOIGNER", "Soin aux herbes du sanctuaire (+30 santé).");
    }
    tamagucci_update_unlocks(d);
    d->dirty = true;
    return true;
}

bool tamagucci_action_pet(DragonState *d) {
    if (!d->alive) return false;
    if (d->cd_pet > 0.05) return false;
    if (d->stage == STAGE_EGG) {
        d->style_points += 12;
        d->age_hours += 1.1;
        d->fire_timer = 1.4;
        d->cd_pet = TAMAGUCCI_CD_PET;
        set_thought(d, "Tu caresses l'œuf : une lueur chaude traverse ses écailles !", "♥");
        tamagucci_add_history(d, "CARESSER", "Douce caresse sur l'œuf de SQL.");
        check_evolution(d);
        tamagucci_update_unlocks(d);
        d->dirty = true;
        return true;
    }
    d->happiness = clampd(d->happiness + 14.0, 0.0, 100.0);
    d->health = clampd(d->health + 3.0, 0.0, 100.0);
    d->style_points += 10;
    d->cd_pet = TAMAGUCCI_CD_PET;
    if (d->sleeping) {
        set_thought(d, "SQL ronronne doucement dans son sommeil sans même ouvrir un œil.", "♥");
        tamagucci_add_history(d, "CARESSER", "Douce caresse pendant la sieste (+14 bonheur, +10 style).");
    } else {
        d->fire_timer = 1.5;
        set_thought(d, "SQL ronronne comme une petite forge quand on lui gratte le museau.", "♥");
        tamagucci_add_history(d, "CARESSER", "Gratouilles sous les écailles (+14 bonheur, +10 style).");
    }
    tamagucci_update_unlocks(d);
    d->dirty = true;
    return true;
}

bool tamagucci_activity_fish(DragonState *d) {
    if (!d->alive || d->stage == STAGE_EGG) {
        if (d->stage == STAGE_EGG) {
            set_thought(d, "Attends que SQL sorte de son œuf avant d'aller au bassin !", "·");
        }
        return false;
    }
    if (d->energy < 10.0) {
        set_thought(d, "SQL manque d'énergie pour pêcher : une petite sieste d'abord.", "z");
        return false;
    }
    d->sleeping = false;
    d->activity = ACT_FISH;
    d->activity_timer = 5.0;
    d->target_x = 43.0;
    d->target_y = 63.0;
    d->facing = -1;
    set_thought(d, "SQL s'approche du bassin sacré pour pêcher une carpe lumineuse…", "≈");
    d->dirty = true;
    return true;
}

bool tamagucci_activity_forage(DragonState *d) {
    if (!d->alive || d->stage == STAGE_EGG) {
        if (d->stage == STAGE_EGG) {
            set_thought(d, "L'œuf de SQL doit d'abord éclore pour cueillir des baies !", "·");
        }
        return false;
    }
    d->sleeping = false;
    d->activity = ACT_FORAGE;
    d->activity_timer = 5.0;
    d->target_x = 26.0;
    d->target_y = 48.0;
    d->facing = -1;
    set_thought(d, "SQL file vers l'arbre aux lanternes secouer les baies lumineuses…", "✿");
    d->dirty = true;
    return true;
}

bool tamagucci_activity_fireflies(DragonState *d) {
    if (!d->alive || d->stage == STAGE_EGG) {
        if (d->stage == STAGE_EGG) {
            set_thought(d, "Patience ! Bientôt SQL courra après les lucioles !", "✦");
        }
        return false;
    }
    if (d->energy < 14.0) {
        set_thought(d, "SQL est un peu las pour courir après les lucioles.", "z");
        return false;
    }
    d->sleeping = false;
    d->activity = ACT_FIREFLIES;
    d->activity_timer = 5.0;
    d->target_x = 52.0;
    d->target_y = 45.0;
    d->weather = WEATHER_FIREFLIES;
    set_thought(d, "SQL s'élance dans les herbes hautes à la poursuite des lucioles…", "✦");
    d->dirty = true;
    return true;
}

bool tamagucci_equip_accessory(DragonState *d, int acc_id) {
    if (acc_id < 0 || acc_id >= ACC_COUNT) return false;
    if (!(d->accessories_unlocked & (1u << acc_id))) return false;
    d->accessory_equipped = (AccessoryKind)acc_id;
    char msg[TAMAGUCCI_MAX_MSG];
    if (acc_id == ACC_NONE) {
        snprintf(msg, sizeof(msg), "%s retrouve son allure naturelle.", d->name);
    } else {
        snprintf(msg, sizeof(msg), "%s porte fièrement : %s.", d->name, tamagucci_accessory_name((AccessoryKind)acc_id));
    }
    set_thought(d, msg, "✦");
    tamagucci_add_history(d, "STYLE", msg);
    d->dirty = true;
    return true;
}

bool tamagucci_set_time_scale(DragonState *d, int scale) {
    d->time_scale = (scale == 5) ? 5 : 1;
    d->dirty = true;
    return true;
}

bool tamagucci_advance_time(DragonState *d, double hours) {
    if (hours <= 0.0 || hours > 24.0) return false;
    int steps = 8;
    double slice = hours / (double)steps;
    for (int i = 0; i < steps; ++i) {
        step_world_simulation(d, slice);
    }
    /* +2h skips 10+ minutes of game time, resetting care cooldowns cleanly */
    d->cd_feed = 0.0;
    d->cd_play = 0.0;
    d->cd_heal = 0.0;
    d->cd_pet  = 0.0;
    tamagucci_update_unlocks(d);
    char msg[TAMAGUCCI_MAX_MSG];
    snprintf(msg, sizeof(msg), "Le temps du sanctuaire avance de %.0f heures.", hours);
    tamagucci_add_history(d, "TEMPS", msg);
    d->dirty = true;
    return true;
}

bool tamagucci_set_phase(DragonState *d, DayPhase phase) {
    switch (phase) {
        case PHASE_DAWN:
            d->world_hour = 6.8;
            if (d->weather == WEATHER_FIREFLIES) d->weather = WEATHER_CLEAR;
            break;
        case PHASE_DAY:
            d->world_hour = 13.0;
            if (d->weather == WEATHER_FIREFLIES) d->weather = WEATHER_CLEAR;
            break;
        case PHASE_DUSK:
            d->world_hour = 18.8;
            if (d->weather == WEATHER_CLEAR) d->weather = WEATHER_BREEZE;
            break;
        case PHASE_NIGHT:
            d->world_hour = 22.8;
            if (d->weather == WEATHER_CLEAR) d->weather = WEATHER_FIREFLIES;
            break;
    }
    char msg[TAMAGUCCI_MAX_MSG];
    snprintf(msg, sizeof(msg), "Lumière du sanctuaire réglée sur : %s.", tamagucci_phase_name(phase));
    set_thought(d, msg, "☀");
    tamagucci_add_history(d, "CYCLE", msg);
    d->dirty = true;
    return true;
}

bool tamagucci_cycle_weather(DragonState *d) {
    d->weather = (WeatherKind)((d->weather + 1) % 4);
    d->weather_timer = 90.0;
    char msg[TAMAGUCCI_MAX_MSG];
    snprintf(msg, sizeof(msg), "Météo du sanctuaire : %s.", tamagucci_weather_name(d->weather));
    set_thought(d, msg, "·");
    tamagucci_add_history(d, "MÉTÉO", msg);
    d->dirty = true;
    return true;
}

const char *tamagucci_stage_name(LifeStage stage) {
    switch (stage) {
        case STAGE_EGG:   return "Œuf écaillé";
        case STAGE_BABY:  return "Bébé Dragonnet";
        case STAGE_YOUNG: return "Jeune Dragonnet";
        case STAGE_ADULT: return "Dragon Adulte";
        default:          return "Dragonnet";
    }
}

const char *tamagucci_stage_code(LifeStage stage) {
    switch (stage) {
        case STAGE_EGG:   return "egg";
        case STAGE_BABY:  return "baby";
        case STAGE_YOUNG: return "young";
        case STAGE_ADULT: return "adult";
        default:          return "baby";
    }
}

const char *tamagucci_variant_name(AdultVariant v) {
    switch (v) {
        case VARIANT_GOLD: return "Dragon Impérial Doré";
        case VARIANT_WILD: return "Dragon Émeraude Sauvage";
        case VARIANT_MIST: return "Dragon des Brumes";
        default:           return "Lignée du Sanctuaire";
    }
}

const char *tamagucci_variant_code(AdultVariant v) {
    switch (v) {
        case VARIANT_GOLD: return "gold";
        case VARIANT_WILD: return "wild";
        case VARIANT_MIST: return "mist";
        default:           return "standard";
    }
}

const char *tamagucci_mood_name(MoodKind m) {
    switch (m) {
        case MOOD_RADIANT:  return "Rayonnant";
        case MOOD_PEACEFUL: return "Paisible";
        case MOOD_CURIOUS:  return "Curieux";
        case MOOD_HUNGRY:   return "Affamé";
        case MOOD_TIRED:    return "Fatigué";
        case MOOD_SAD:      return "Mélancolique";
        case MOOD_SICK:     return "Malade";
        case MOOD_SLEEPING: return "Endormi";
        case MOOD_ACTIVE:   return "En activité";
        case MOOD_HATCHING: return "En incubation";
        case MOOD_DEPARTED: return "Envolé";
        default:            return "Paisible";
    }
}

const char *tamagucci_mood_code(MoodKind m) {
    switch (m) {
        case MOOD_RADIANT:  return "radiant";
        case MOOD_PEACEFUL: return "peaceful";
        case MOOD_CURIOUS:  return "curious";
        case MOOD_HUNGRY:   return "hungry";
        case MOOD_TIRED:    return "tired";
        case MOOD_SAD:      return "sad";
        case MOOD_SICK:     return "sick";
        case MOOD_SLEEPING: return "sleeping";
        case MOOD_ACTIVE:   return "active";
        case MOOD_HATCHING: return "hatching";
        case MOOD_DEPARTED: return "departed";
        default:            return "peaceful";
    }
}

const char *tamagucci_weather_name(WeatherKind w) {
    switch (w) {
        case WEATHER_CLEAR:     return "Ciel clair";
        case WEATHER_BREEZE:    return "Brise d'automne";
        case WEATHER_RAIN:      return "Pluie fine";
        case WEATHER_FIREFLIES: return "Nuit aux lucioles";
        default:                return "Ciel clair";
    }
}

const char *tamagucci_weather_code(WeatherKind w) {
    switch (w) {
        case WEATHER_CLEAR:     return "clear";
        case WEATHER_BREEZE:    return "breeze";
        case WEATHER_RAIN:      return "rain";
        case WEATHER_FIREFLIES: return "fireflies";
        default:                return "clear";
    }
}

const char *tamagucci_phase_name(DayPhase p) {
    switch (p) {
        case PHASE_DAWN:  return "Aube";
        case PHASE_DAY:   return "Jour";
        case PHASE_DUSK:  return "Crépuscule";
        case PHASE_NIGHT: return "Nuit";
        default:          return "Nuit";
    }
}

const char *tamagucci_phase_code(DayPhase p) {
    switch (p) {
        case PHASE_DAWN:  return "dawn";
        case PHASE_DAY:   return "day";
        case PHASE_DUSK:  return "dusk";
        case PHASE_NIGHT: return "night";
        default:          return "night";
    }
}

const char *tamagucci_activity_code(ActivityKind a) {
    switch (a) {
        case ACT_WANDER:    return "wander";
        case ACT_FISH:      return "fish";
        case ACT_FORAGE:    return "forage";
        case ACT_FIREFLIES: return "fireflies";
        case ACT_REST:      return "rest";
        case ACT_PLAY:      return "play";
        default:            return "idle";
    }
}

const char *tamagucci_accessory_name(AccessoryKind a) {
    switch (a) {
        case ACC_NONE:   return "Naturel";
        case ACC_SCARF:  return "Écharpe GG";
        case ACC_SHADES: return "Lunettes Or";
        case ACC_BUCKET: return "Bob Monogramme";
        case ACC_CHAIN:  return "Chaîne Dorée";
        case ACC_CROWN:  return "Couronne Royale";
        default:         return "Naturel";
    }
}

const char *tamagucci_accessory_code(AccessoryKind a) {
    switch (a) {
        case ACC_SCARF:  return "scarf";
        case ACC_SHADES: return "shades";
        case ACC_BUCKET: return "bucket";
        case ACC_CHAIN:  return "chain";
        case ACC_CROWN:  return "crown";
        default:         return "none";
    }
}
