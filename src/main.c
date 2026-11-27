#define _POSIX_C_SOURCE 200809L

#include "platform.h"
#include "save.h"
#include "server.h"
#include "tamagucci.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    platform_console_utf8();
    int port = 8080;
    bool reset = false;
    const char *custom_name = "SQL";

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = atoi(argv[++i]);
            if (port < 1024 || port > 65535) port = 8080;
        } else if (strcmp(argv[i], "--reset") == 0) {
            reset = true;
        } else if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) {
            custom_name = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: %s [--port PORT] [--name NOM] [--reset]\n", argv[0]);
            return 0;
        }
    }

    DragonState state;
    if (reset || !tamagucci_save_load(&state, TAMAGUCCI_SAVE_PATH)) {
        tamagucci_init_default(&state, custom_name);
        tamagucci_save_write(&state, TAMAGUCCI_SAVE_PATH);
        printf("Nouveau sanctuaire créé pour %s.\n", state.name);
    } else {
        printf("Sauvegarde chargée : %s (%s, Jour %d).\n",
               state.name, tamagucci_stage_name(state.stage), state.world_day);
    }

    return tamagucci_server_run(&state, port, TAMAGUCCI_SAVE_PATH);
}
