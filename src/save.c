#define _POSIX_C_SOURCE 200809L

#include "save.h"

#include "platform.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void ensure_parent_dir(const char *path) {
    char dir[256];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) {
        *slash = '\0';
        platform_mkdir(dir);
    }
}

static void trim_newline(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r')) {
        s[--n] = '\0';
    }
}

bool tamagucci_save_write(DragonState *d, const char *path) {
    ensure_parent_dir(path);

    char tmp_path[300];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);

    FILE *f = fopen(tmp_path, "w");
    if (!f) {
        return false;
    }

    d->last_saved = time(NULL);

    fprintf(f, "[TAMAGUCCI_STATE_V1]\n");
    fprintf(f, "name=%s\n", d->name);
    fprintf(f, "named=%d\n", d->named ? 1 : 0);
    fprintf(f, "stage=%d\n", (int)d->stage);
    fprintf(f, "variant=%d\n", (int)d->variant);
    fprintf(f, "alive=%d\n", d->alive ? 1 : 0);
    fprintf(f, "sick=%d\n", d->sick ? 1 : 0);
    fprintf(f, "sleeping=%d\n", d->sleeping ? 1 : 0);
    fprintf(f, "age_hours=%.3f\n", d->age_hours);
    fprintf(f, "care_accumulator=%.3f\n", d->care_accumulator);
    fprintf(f, "care_samples=%d\n", d->care_samples);
    fprintf(f, "style_points=%d\n", d->style_points);
    fprintf(f, "hunger=%.2f\n", d->hunger);
    fprintf(f, "energy=%.2f\n", d->energy);
    fprintf(f, "happiness=%.2f\n", d->happiness);
    fprintf(f, "health=%.2f\n", d->health);
    fprintf(f, "pos_x=%.2f\n", d->pos_x);
    fprintf(f, "pos_y=%.2f\n", d->pos_y);
    fprintf(f, "facing=%d\n", d->facing);
    fprintf(f, "world_hour=%.3f\n", d->world_hour);
    fprintf(f, "world_day=%d\n", d->world_day);
    fprintf(f, "weather=%d\n", (int)d->weather);
    fprintf(f, "time_scale=%d\n", d->time_scale);
    fprintf(f, "accessories_unlocked=%u\n", d->accessories_unlocked);
    fprintf(f, "accessory_equipped=%d\n", (int)d->accessory_equipped);
    fprintf(f, "thought=%s\n", d->thought);
    fprintf(f, "emote=%s\n", d->emote);
    fprintf(f, "last_saved=%lld\n", (long long)d->last_saved);

    fprintf(f, "\n[HISTORY]\n");
    for (int i = 0; i < d->history_count; ++i) {
        fprintf(f, "%s|%s|%s\n",
                d->history[i].timestamp,
                d->history[i].action,
                d->history[i].detail);
    }

    if (fclose(f) != 0) {
        return false;
    }

    if (platform_rename(tmp_path, path) != 0) {
        return false;
    }

    d->dirty = false;
    return true;
}

bool tamagucci_save_load(DragonState *d, const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }

    tamagucci_init_default(d, "SQL");
    d->history_count = 0;
    d->named = true;   /* anciennes sauvegardes sans la clé "named" : déjà en jeu */

    char line[512];
    bool in_history = false;
    bool saw_header = false;

    while (fgets(line, sizeof(line), f)) {
        trim_newline(line);
        if (line[0] == '\0' || line[0] == '#') continue;

        if (strcmp(line, "[TAMAGUCCI_STATE_V1]") == 0) {
            saw_header = true;
            in_history = false;
            continue;
        }
        if (strcmp(line, "[HISTORY]") == 0) {
            in_history = true;
            continue;
        }

        if (!in_history) {
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            const char *key = line;
            const char *val = eq + 1;

            if (strcmp(key, "name") == 0 && val[0]) {
                snprintf(d->name, sizeof(d->name), "%s", val);
            } else if (strcmp(key, "named") == 0) {
                d->named = atoi(val) != 0;
            } else if (strcmp(key, "stage") == 0) {
                int s = atoi(val);
                if (s >= STAGE_EGG && s <= STAGE_ADULT) d->stage = (LifeStage)s;
            } else if (strcmp(key, "variant") == 0) {
                int v = atoi(val);
                if (v >= VARIANT_STANDARD && v <= VARIANT_MIST) d->variant = (AdultVariant)v;
            } else if (strcmp(key, "alive") == 0) {
                d->alive = atoi(val) != 0;
            } else if (strcmp(key, "sick") == 0) {
                d->sick = atoi(val) != 0;
            } else if (strcmp(key, "sleeping") == 0) {
                d->sleeping = atoi(val) != 0;
            } else if (strcmp(key, "age_hours") == 0) {
                d->age_hours = atof(val);
            } else if (strcmp(key, "care_accumulator") == 0) {
                d->care_accumulator = atof(val);
            } else if (strcmp(key, "care_samples") == 0) {
                d->care_samples = atoi(val);
            } else if (strcmp(key, "style_points") == 0) {
                d->style_points = atoi(val);
            } else if (strcmp(key, "hunger") == 0) {
                d->hunger = atof(val);
            } else if (strcmp(key, "energy") == 0) {
                d->energy = atof(val);
            } else if (strcmp(key, "happiness") == 0) {
                d->happiness = atof(val);
            } else if (strcmp(key, "health") == 0) {
                d->health = atof(val);
            } else if (strcmp(key, "pos_x") == 0) {
                d->pos_x = atof(val);
                d->target_x = d->pos_x;
            } else if (strcmp(key, "pos_y") == 0) {
                d->pos_y = atof(val);
                d->target_y = d->pos_y;
            } else if (strcmp(key, "facing") == 0) {
                d->facing = atoi(val) >= 0 ? 1 : -1;
            } else if (strcmp(key, "world_hour") == 0) {
                d->world_hour = atof(val);
            } else if (strcmp(key, "world_day") == 0) {
                d->world_day = atoi(val);
            } else if (strcmp(key, "weather") == 0) {
                int w = atoi(val);
                if (w >= WEATHER_CLEAR && w <= WEATHER_FIREFLIES) d->weather = (WeatherKind)w;
            } else if (strcmp(key, "time_scale") == 0) {
                d->time_scale = (atoi(val) == 5) ? 5 : 1;
            } else if (strcmp(key, "accessories_unlocked") == 0) {
                d->accessories_unlocked = (uint32_t)strtoul(val, NULL, 10) | 1u;
            } else if (strcmp(key, "accessory_equipped") == 0) {
                int a = atoi(val);
                if (a >= ACC_NONE && a < ACC_COUNT) d->accessory_equipped = (AccessoryKind)a;
            } else if (strcmp(key, "thought") == 0) {
                snprintf(d->thought, sizeof(d->thought), "%s", val);
            } else if (strcmp(key, "emote") == 0) {
                snprintf(d->emote, sizeof(d->emote), "%s", val);
            } else if (strcmp(key, "last_saved") == 0) {
                d->last_saved = (time_t)strtoll(val, NULL, 10);
            }
        } else if (d->history_count < TAMAGUCCI_MAX_HISTORY) {
            char *p1 = strchr(line, '|');
            if (!p1) continue;
            *p1 = '\0';
            char *p2 = strchr(p1 + 1, '|');
            if (!p2) continue;
            *p2 = '\0';

            HistoryEntry *e = &d->history[d->history_count++];
            snprintf(e->timestamp, sizeof(e->timestamp), "%s", line);
            snprintf(e->action, sizeof(e->action), "%s", p1 + 1);
            snprintf(e->detail, sizeof(e->detail), "%s", p2 + 1);
        }
    }

    fclose(f);
    if (!saw_header) {
        tamagucci_init_default(d, "SQL");
        return false;
    }

    tamagucci_update_unlocks(d);
    d->dirty = false;
    return true;
}
