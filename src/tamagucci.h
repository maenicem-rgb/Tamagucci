#ifndef TAMAGUCCI_H
#define TAMAGUCCI_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#define TAMAGUCCI_MAX_NAME      32
#define TAMAGUCCI_MAX_HISTORY   48
#define TAMAGUCCI_MAX_MSG       128
#define TAMAGUCCI_SAVE_PATH     "save/tamagucci.sav"

/* Care action cooldowns in game-scaled seconds (at x1; 5x faster at x5, reset by +2h) */
#define TAMAGUCCI_CD_FEED       12.0
#define TAMAGUCCI_CD_PLAY       15.0
#define TAMAGUCCI_CD_HEAL       25.0
#define TAMAGUCCI_CD_PET        10.0

typedef enum {
    STAGE_EGG = 0,
    STAGE_BABY = 1,
    STAGE_YOUNG = 2,
    STAGE_ADULT = 3
} LifeStage;

typedef enum {
    VARIANT_STANDARD = 0,
    VARIANT_GOLD = 1,
    VARIANT_WILD = 2,
    VARIANT_MIST = 3
} AdultVariant;

typedef enum {
    MOOD_RADIANT = 0,
    MOOD_PEACEFUL,
    MOOD_CURIOUS,
    MOOD_HUNGRY,
    MOOD_TIRED,
    MOOD_SAD,
    MOOD_SICK,
    MOOD_SLEEPING,
    MOOD_ACTIVE,
    MOOD_HATCHING,
    MOOD_DEPARTED
} MoodKind;

typedef enum {
    WEATHER_CLEAR = 0,
    WEATHER_BREEZE = 1,
    WEATHER_RAIN = 2,
    WEATHER_FIREFLIES = 3
} WeatherKind;

typedef enum {
    PHASE_DAWN = 0,
    PHASE_DAY = 1,
    PHASE_DUSK = 2,
    PHASE_NIGHT = 3
} DayPhase;

typedef enum {
    ACT_IDLE = 0,
    ACT_WANDER,
    ACT_FISH,
    ACT_FORAGE,
    ACT_FIREFLIES,
    ACT_REST,
    ACT_PLAY
} ActivityKind;

typedef enum {
    ACC_NONE = 0,
    ACC_SCARF = 1,
    ACC_SHADES = 2,
    ACC_BUCKET = 3,
    ACC_CHAIN = 4,
    ACC_CROWN = 5,
    ACC_COUNT = 6
} AccessoryKind;

typedef struct {
    char timestamp[24];
    char action[24];
    char detail[TAMAGUCCI_MAX_MSG];
} HistoryEntry;

typedef struct {
    char name[TAMAGUCCI_MAX_NAME];
    bool named;          /* false tant que le joueur n'a pas choisi de nom : le jeu reste en pause */

    /* Life cycle */
    LifeStage stage;
    AdultVariant variant;
    bool alive;
    bool sick;
    bool sleeping;

    double age_hours;
    double care_accumulator;
    int care_samples;
    int style_points;

    /* Core gauges (0.0 .. 100.0) */
    double hunger;
    double energy;
    double happiness;
    double health;

    /* 3D Autonomous Sanctuary AI
       pos_x: 0..100 normalized (maps to 3D world X: -18..+18)
       pos_y: 0..100 normalized (maps to 3D world Z: depth from river bank to back grove) */
    double pos_x;
    double pos_y;
    double target_x;
    double target_y;
    int facing;          /* 1 = right, -1 = left */
    double yaw;          /* smooth 3D heading angle in radians */
    double walk_phase;   /* continuous stride animation phase */
    double fire_timer;   /* seconds remaining of dragon spark/ember breath */
    double sleep_lock;   /* runtime nap guard: >0 min seconds, <0 manual full-energy nap */
    double cd_feed;      /* care action cooldowns remaining (seconds) */
    double cd_play;
    double cd_heal;
    double cd_pet;
    bool moving;
    double ai_timer;
    ActivityKind activity;
    double activity_timer;
    char thought[TAMAGUCCI_MAX_MSG];
    char emote[16];

    /* World atmosphere */
    double world_hour;   /* 0.0 .. 24.0 */
    int world_day;
    WeatherKind weather;
    double weather_timer;
    int time_scale;      /* 1 or 5 */

    /* Gucci-inspired wardrobe */
    uint32_t accessories_unlocked;
    AccessoryKind accessory_equipped;

    /* Structured history log (newest first) */
    HistoryEntry history[TAMAGUCCI_MAX_HISTORY];
    int history_count;

    /* Runtime bookkeeping */
    time_t last_saved;
    bool dirty;
    uint32_t rng_state;
} DragonState;

void tamagucci_init_default(DragonState *d, const char *name);
void tamagucci_tick(DragonState *d, double dt_seconds);
bool tamagucci_set_name(DragonState *d, const char *name);

DayPhase tamagucci_get_phase(const DragonState *d);
MoodKind tamagucci_get_mood(const DragonState *d);

const char *tamagucci_stage_name(LifeStage stage);
const char *tamagucci_stage_code(LifeStage stage);
const char *tamagucci_variant_name(AdultVariant v);
const char *tamagucci_variant_code(AdultVariant v);
const char *tamagucci_mood_name(MoodKind m);
const char *tamagucci_mood_code(MoodKind m);
const char *tamagucci_weather_name(WeatherKind w);
const char *tamagucci_weather_code(WeatherKind w);
const char *tamagucci_phase_name(DayPhase p);
const char *tamagucci_phase_code(DayPhase p);
const char *tamagucci_activity_code(ActivityKind a);
const char *tamagucci_accessory_name(AccessoryKind a);
const char *tamagucci_accessory_code(AccessoryKind a);
int tamagucci_accessory_cost(AccessoryKind a);

void tamagucci_add_history(DragonState *d, const char *action, const char *detail);
void tamagucci_update_unlocks(DragonState *d);

/* Care actions */
bool tamagucci_action_feed(DragonState *d);
bool tamagucci_action_play(DragonState *d);
bool tamagucci_action_toggle_sleep(DragonState *d);
bool tamagucci_action_heal(DragonState *d);
bool tamagucci_action_pet(DragonState *d);

/* Sanctuary mini-activities */
bool tamagucci_activity_fish(DragonState *d);
bool tamagucci_activity_forage(DragonState *d);
bool tamagucci_activity_fireflies(DragonState *d);

/* Wardrobe & Time / Weather controls */
bool tamagucci_equip_accessory(DragonState *d, int acc_id);
bool tamagucci_set_time_scale(DragonState *d, int scale);
bool tamagucci_advance_time(DragonState *d, double hours);
bool tamagucci_set_phase(DragonState *d, DayPhase phase);
bool tamagucci_cycle_weather(DragonState *d);

#endif
