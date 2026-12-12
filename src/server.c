#define _POSIX_C_SOURCE 200809L

#include "server.h"

#include "ascii_world.h"
#include "renderer3d.h"
#include "save.h"

#include "platform.h"

#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SSE_CLIENTS 8

typedef struct {
    int fd;
    char *buf;
    size_t len;
    size_t sent;
    size_t cap;
} SseClient;

static volatile sig_atomic_t g_running = 1;

static void handle_signal(int sig) {
    (void)sig;
    g_running = 0;
}

static double now_monotonic(void) {
    return platform_now();
}

static void send_all(int fd, const char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, 0);
        if (n <= 0) {
            if (n < 0 && SOCK_ERRNO == SOCK_EINTR) continue;
            break;
        }
        sent += (size_t)n;
    }
}

static void send_response(int fd, const char *status, const char *content_type,
                          const char *body, size_t body_len) {
    char header[512];
    int hlen = snprintf(header, sizeof(header),
        "HTTP/1.1 %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Cache-Control: no-cache\r\n"
        "Connection: close\r\n"
        "\r\n",
        status, content_type, body_len);
    if (hlen > 0) send_all(fd, header, (size_t)hlen);
    if (body && body_len > 0) send_all(fd, body, body_len);
}

static void serve_file(int fd, const char *path, const char *content_type) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        const char *msg = "Not Found";
        send_response(fd, "404 Not Found", "text/plain; charset=utf-8", msg, strlen(msg));
        return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || sz > 4 * 1024 * 1024) {
        fclose(f);
        const char *msg = "File Error";
        send_response(fd, "500 Internal Server Error", "text/plain; charset=utf-8", msg, strlen(msg));
        return;
    }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return;
    }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    send_response(fd, "200 OK", content_type, buf, rd);
    free(buf);
}

static void append_json_escaped(char *dst, size_t cap, size_t *pos, const char *s) {
    for (; *s && *pos + 6 < cap; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            dst[(*pos)++] = '\\';
            dst[(*pos)++] = (char)c;
        } else if (c == '\n') {
            dst[(*pos)++] = '\\';
            dst[(*pos)++] = 'n';
        } else if (c == '\r') {
            dst[(*pos)++] = '\\';
            dst[(*pos)++] = 'r';
        } else if (c == '\t') {
            dst[(*pos)++] = '\\';
            dst[(*pos)++] = 't';
        } else if (c >= 0x20) {
            dst[(*pos)++] = (char)c;
        }
    }
    dst[*pos] = '\0';
}

static void append_fmt(char *dst, size_t cap, size_t *pos, const char *fmt, ...) {
    if (*pos >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(dst + *pos, cap - *pos, fmt, ap);
    va_end(ap);
    if (n > 0) {
        size_t adv = (size_t)n;
        if (*pos + adv >= cap) *pos = cap - 1;
        else *pos += adv;
    }
}

static size_t build_state_json(const DragonState *d, char *buf, size_t cap) {
    size_t pos = 0;
    buf[0] = '\0';

    DayPhase phase = tamagucci_get_phase(d);
    MoodKind mood = tamagucci_get_mood(d);
    int hour_i = (int)floor(d->world_hour) % 24;
    int min_i = (int)floor((d->world_hour - floor(d->world_hour)) * 60.0);
    if (min_i < 0) min_i = 0;
    if (min_i > 59) min_i = 59;

    append_fmt(buf, cap, &pos, "{\"name\":\"");
    append_json_escaped(buf, cap, &pos, d->name);
    append_fmt(buf, cap, &pos, "\",\"named\":%d", d->named ? 1 : 0);
    append_fmt(buf, cap, &pos,
        ",\"stage\":\"%s\",\"stage_name\":\"%s\","
        "\"variant\":\"%s\",\"variant_name\":\"%s\","
        "\"mood\":\"%s\",\"mood_name\":\"%s\","
        "\"phase\":\"%s\",\"phase_name\":\"%s\","
        "\"weather\":\"%s\",\"weather_name\":\"%s\","
        "\"activity\":\"%s\","
        "\"acc\":\"%s\",\"acc_equipped\":%d,\"acc_unlocked\":%u,"
        "\"alive\":%d,\"sick\":%d,\"sleeping\":%d,\"moving\":%d,"
        "\"hunger\":%.1f,\"energy\":%.1f,\"happiness\":%.1f,\"health\":%.1f,"
        "\"cd\":{\"feed\":%.2f,\"play\":%.2f,\"heal\":%.2f,\"pet\":%.2f},"
        "\"cd_max\":{\"feed\":%.0f,\"play\":%.0f,\"heal\":%.0f,\"pet\":%.0f},"
        "\"style_points\":%d,\"world_day\":%d,\"clock\":\"%02d:%02d\","
        "\"time_scale\":%d,\"thought\":\"",
        tamagucci_stage_code(d->stage), tamagucci_stage_name(d->stage),
        tamagucci_variant_code(d->variant), tamagucci_variant_name(d->variant),
        tamagucci_mood_code(mood), tamagucci_mood_name(mood),
        tamagucci_phase_code(phase), tamagucci_phase_name(phase),
        tamagucci_weather_code(d->weather), tamagucci_weather_name(d->weather),
        tamagucci_activity_code(d->activity),
        tamagucci_accessory_code(d->accessory_equipped),
        (int)d->accessory_equipped, d->accessories_unlocked,
        d->alive ? 1 : 0, d->sick ? 1 : 0, d->sleeping ? 1 : 0, d->moving ? 1 : 0,
        d->hunger, d->energy, d->happiness, d->health,
        d->cd_feed, d->cd_play, d->cd_heal, d->cd_pet,
        TAMAGUCCI_CD_FEED, TAMAGUCCI_CD_PLAY, TAMAGUCCI_CD_HEAL, TAMAGUCCI_CD_PET,
        d->style_points, d->world_day, hour_i, min_i,
        d->time_scale
    );
    append_json_escaped(buf, cap, &pos, d->thought);
    append_fmt(buf, cap, &pos, "\",\"history\":[");

    int limit = d->history_count < 14 ? d->history_count : 14;
    for (int i = 0; i < limit; ++i) {
        if (i > 0) append_fmt(buf, cap, &pos, ",");
        append_fmt(buf, cap, &pos, "{\"t\":\"");
        append_json_escaped(buf, cap, &pos, d->history[i].timestamp);
        append_fmt(buf, cap, &pos, "\",\"a\":\"");
        append_json_escaped(buf, cap, &pos, d->history[i].action);
        append_fmt(buf, cap, &pos, "\",\"d\":\"");
        append_json_escaped(buf, cap, &pos, d->history[i].detail);
        append_fmt(buf, cap, &pos, "\"}");
    }
    append_fmt(buf, cap, &pos, "]}");
    return pos;
}

static void sse_close(SseClient *c) {
    if (c->fd >= 0) sock_close(c->fd);
    free(c->buf);
    c->fd = -1;
    c->buf = NULL;
    c->len = c->sent = c->cap = 0;
}

static void sse_flush(SseClient *c) {
    if (c->fd < 0 || c->sent >= c->len) return;
    while (c->sent < c->len) {
        ssize_t n = send(c->fd, c->buf + c->sent, c->len - c->sent, 0);
        if (n > 0) {
            c->sent += (size_t)n;
        } else if (n < 0 && SOCK_ERRNO == SOCK_EAGAIN) {
            break;
        } else if (n < 0 && SOCK_ERRNO == SOCK_EINTR) {
            continue;
        } else {
            sse_close(c);
            return;
        }
    }
    if (c->sent >= c->len) {
        c->len = c->sent = 0;
    }
}

static void sse_queue(SseClient *c, const char *data, size_t len) {
    if (c->fd < 0) return;
    if (c->sent < c->len) {
        /* Try flushing first; if still congested, skip non-critical frame */
        sse_flush(c);
        if (c->fd < 0 || c->len - c->sent > 192 * 1024) return;
    }
    if (c->sent > 0 && c->sent < c->len) {
        memmove(c->buf, c->buf + c->sent, c->len - c->sent);
        c->len -= c->sent;
        c->sent = 0;
    } else if (c->sent >= c->len) {
        c->len = c->sent = 0;
    }

    if (c->len + len > c->cap) {
        size_t nc = c->cap ? c->cap * 2 : 192 * 1024;
        while (nc < c->len + len) nc *= 2;
        char *p = realloc(c->buf, nc);
        if (!p) return;
        c->buf = p;
        c->cap = nc;
    }
    memcpy(c->buf + c->len, data, len);
    c->len += len;
    sse_flush(c);
}

static void broadcast_state_sse(SseClient *clients, const DragonState *state) {
    static char json_buf[24576];
    static char ev_buf[24700];
    size_t jlen = build_state_json(state, json_buf, sizeof(json_buf));
    int elen = snprintf(ev_buf, sizeof(ev_buf), "event: s\ndata: %.*s\n\n", (int)jlen, json_buf);
    if (elen <= 0) return;
    for (int i = 0; i < MAX_SSE_CLIENTS; ++i) {
        if (clients[i].fd >= 0) {
            sse_queue(&clients[i], ev_buf, (size_t)elen);
        }
    }
}

/* Décode une valeur de formulaire (%XX et '+'), sur place. */
static void url_decode(char *s) {
    char *o = s;
    for (; *s; ++s) {
        if (*s == '+') {
            *o++ = ' ';
        } else if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            char hex[3] = { s[1], s[2], 0 };
            *o++ = (char)strtol(hex, NULL, 16);
            s += 2;
        } else {
            *o++ = *s;
        }
    }
    *o = '\0';
}

static void dispatch_action(DragonState *d, char *action, const char *save_path) {
    if (!action || !action[0]) return;

    if (strncmp(action, "name:", 5) == 0) {
        url_decode(action + 5);
        if (tamagucci_set_name(d, action + 5)) tamagucci_save_write(d, save_path);
        return;
    }
    if (!d->named) return;   /* tant que l'œuf n'a pas de nom, les autres actions sont ignorées */

    if (strcmp(action, "feed") == 0) {
        tamagucci_action_feed(d);
    } else if (strcmp(action, "play") == 0) {
        tamagucci_action_play(d);
    } else if (strcmp(action, "sleep") == 0) {
        tamagucci_action_toggle_sleep(d);
    } else if (strcmp(action, "heal") == 0) {
        tamagucci_action_heal(d);
    } else if (strcmp(action, "pet") == 0) {
        tamagucci_action_pet(d);
    } else if (strcmp(action, "fish") == 0) {
        tamagucci_activity_fish(d);
    } else if (strcmp(action, "forage") == 0) {
        tamagucci_activity_forage(d);
    } else if (strcmp(action, "fireflies") == 0) {
        tamagucci_activity_fireflies(d);
    } else if (strcmp(action, "speed_1") == 0) {
        tamagucci_set_time_scale(d, 1);
    } else if (strcmp(action, "speed_5") == 0) {
        tamagucci_set_time_scale(d, 5);
    } else if (strcmp(action, "advance") == 0) {
        tamagucci_advance_time(d, 2.0);
    } else if (strcmp(action, "phase_dawn") == 0) {
        tamagucci_set_phase(d, PHASE_DAWN);
    } else if (strcmp(action, "phase_day") == 0) {
        tamagucci_set_phase(d, PHASE_DAY);
    } else if (strcmp(action, "phase_dusk") == 0) {
        tamagucci_set_phase(d, PHASE_DUSK);
    } else if (strcmp(action, "phase_night") == 0) {
        tamagucci_set_phase(d, PHASE_NIGHT);
    } else if (strcmp(action, "weather") == 0) {
        tamagucci_cycle_weather(d);
    } else if (strcmp(action, "save") == 0) {
        tamagucci_add_history(d, "SAUVEGARDE", "État enregistré dans save/tamagucci.sav.");
        tamagucci_save_write(d, save_path);
        return;
    } else if (strcmp(action, "reset") == 0) {
        char saved_name[TAMAGUCCI_MAX_NAME];
        snprintf(saved_name, sizeof(saved_name), "%s", d->name);
        tamagucci_init_default(d, saved_name);
        tamagucci_save_write(d, save_path);
        return;
    } else if (strncmp(action, "equip_", 6) == 0) {
        int id = atoi(action + 6);
        tamagucci_equip_accessory(d, id);
    }

    if (d->dirty) {
        tamagucci_save_write(d, save_path);
    }
}

/* Returns true if socket was promoted to a long-lived SSE stream (caller must NOT close it). */
static bool handle_client(int client_fd, Renderer3D *renderer, DragonState *state,
                          double sim_time, const char *save_path, SseClient *sse_clients) {
    sock_set_recv_timeout(client_fd, 1);

    char req[4096];
    ssize_t total = 0;
    char *header_end = NULL;

    while (total < (ssize_t)sizeof(req) - 1) {
        ssize_t n = recv(client_fd, req + total, sizeof(req) - 1 - (size_t)total, 0);
        if (n <= 0) break;
        total += n;
        req[total] = '\0';
        header_end = strstr(req, "\r\n\r\n");
        if (header_end) break;
    }
    if (total <= 0) return false;

    char method[16] = {0};
    char path[256] = {0};
    if (sscanf(req, "%15s %255s", method, path) != 2) return false;

    char body[256] = {0};
    if (strcmp(method, "POST") == 0 && header_end) {
        int content_len = 0;
        const char *cl = strstr(req, "Content-Length:");
        if (!cl) cl = strstr(req, "content-length:");
        if (cl) content_len = atoi(cl + 15);
        if (content_len > (int)sizeof(body) - 1) content_len = (int)sizeof(body) - 1;

        char *body_start = header_end + 4;
        size_t already = (size_t)((req + total) - body_start);
        if (already > sizeof(body) - 1) already = sizeof(body) - 1;
        memcpy(body, body_start, already);

        while ((int)already < content_len) {
            ssize_t n = recv(client_fd, body + already, (size_t)(content_len - (int)already), 0);
            if (n <= 0) break;
            already += (size_t)n;
        }
        body[already] = '\0';
    }

    char *q = strchr(path, '?');
    if (q) *q = '\0';

    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/stream") == 0) {
        int slot = -1;
        for (int i = 0; i < MAX_SSE_CLIENTS; ++i) {
            if (sse_clients[i].fd < 0) { slot = i; break; }
        }
        if (slot < 0) {
            /* Evict oldest stream slot to welcome fresh browser tab */
            sse_close(&sse_clients[0]);
            slot = 0;
        }

        const char *hdr =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/event-stream; charset=utf-8\r\n"
            "Cache-Control: no-cache\r\n"
            "Connection: keep-alive\r\n"
            "X-Accel-Buffering: no\r\n"
            "\r\n";
        send_all(client_fd, hdr, strlen(hdr));

        sock_set_nonblock(client_fd);
        int nodelay = 1;
        setsockopt(client_fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&nodelay, sizeof(nodelay));

        sse_clients[slot].fd = client_fd;
        sse_clients[slot].len = sse_clients[slot].sent = 0;

        /* Send immediate state snapshot */
        static char json_buf[24576];
        static char ev_buf[24700];
        size_t jlen = build_state_json(state, json_buf, sizeof(json_buf));
        int elen = snprintf(ev_buf, sizeof(ev_buf), "event: s\ndata: %.*s\n\n", (int)jlen, json_buf);
        if (elen > 0) sse_queue(&sse_clients[slot], ev_buf, (size_t)elen);
        return true;
    }

    if (strcmp(method, "GET") == 0 && strcmp(path, "/") == 0) {
        char *html = ascii_world_build_page(renderer, state, sim_time);
        if (html) {
            send_response(client_fd, "200 OK", "text/html; charset=utf-8", html, strlen(html));
            free(html);
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/style.css") == 0) {
        serve_file(client_fd, "web/style.css", "text/css; charset=utf-8");
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/app.js") == 0) {
        serve_file(client_fd, "web/app.js", "application/javascript; charset=utf-8");
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/state") == 0) {
        static char json_buf[24576];
        size_t jlen = build_state_json(state, json_buf, sizeof(json_buf));
        send_response(client_fd, "200 OK", "application/json; charset=utf-8", json_buf, jlen);
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/action") == 0) {
        const char *act = body;
        if (strncmp(act, "action=", 7) == 0) act += 7;
        char clean[160];   /* un nom de 31 octets encodé en %XX tient dedans */
        size_t i = 0;
        while (act[i] && act[i] != '&' && act[i] != '\r' && act[i] != '\n' && i < sizeof(clean) - 1) {
            clean[i] = act[i];
            i++;
        }
        clean[i] = '\0';
        dispatch_action(state, clean, save_path);

        static char json_buf[24576];
        size_t jlen = build_state_json(state, json_buf, sizeof(json_buf));
        send_response(client_fd, "200 OK", "application/json; charset=utf-8", json_buf, jlen);
        broadcast_state_sse(sse_clients, state);
    } else {
        const char *msg = "Not Found";
        send_response(client_fd, "404 Not Found", "text/plain; charset=utf-8", msg, strlen(msg));
    }

    return false;
}

int tamagucci_server_run(DragonState *state, int port, const char *save_path) {
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif
    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    if (platform_init() != 0) {
        fprintf(stderr, "Erreur : initialisation réseau impossible.\n");
        return 1;
    }

    int server_fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        perror("socket");
        platform_shutdown();
        return 1;
    }

#ifndef _WIN32
    /* Sous Windows, SO_REUSEADDR laisserait deux instances écouter le même port. */
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    addr.sin_port = htons((uint16_t)port);

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        sock_close(server_fd);
        platform_shutdown();
        return 1;
    }

    if (listen(server_fd, 16) < 0) {
        perror("listen");
        sock_close(server_fd);
        platform_shutdown();
        return 1;
    }

    Renderer3D renderer;
    r3d_init(&renderer);

    R3DBuffer frame_buf;
    r3d_buf_init(&frame_buf, 160 * 1024);

    SseClient sse[MAX_SSE_CLIENTS];
    for (int i = 0; i < MAX_SSE_CLIENTS; ++i) {
        sse[i].fd = -1;
        sse[i].buf = NULL;
        sse[i].len = sse[i].sent = sse[i].cap = 0;
    }

    printf("\n");
    printf("  ╔══════════════════════════════════════════════════════╗\n");
    printf("  ║       TAMAGUCCI 3D — Sanctuaire de %-14s    ║\n", state->name);
    printf("  ╠══════════════════════════════════════════════════════╣\n");
    printf("  ║  Interface Web : http://localhost:%-5d              ║\n", port);
    printf("  ║  Moteur 3D C   : 216×76 micro-ASCII (~18 FPS)        ║\n");
    printf("  ║  Sauvegarde    : %-34s  ║\n", save_path);
    printf("  ║  Quitter       : Ctrl + C (sauvegarde automatique)   ║\n");
    printf("  ╚══════════════════════════════════════════════════════╝\n\n");
    fflush(stdout);

    double start_time = now_monotonic();
    double last_tick = start_time;
    double last_frame = start_time;
    double last_state_push = start_time;
    double last_autosave = start_time;

    while (g_running) {
        struct pollfd pfds[1 + MAX_SSE_CLIENTS];
        int pmap[MAX_SSE_CLIENTS];
        nfds_t nfds = 0;

        pfds[nfds].fd = server_fd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;

        int active_sse = 0;
        for (int i = 0; i < MAX_SSE_CLIENTS; ++i) {
            if (sse[i].fd >= 0) {
                active_sse++;
                pmap[nfds - 1] = i;
                pfds[nfds].fd = sse[i].fd;
                pfds[nfds].events = POLLIN | ((sse[i].sent < sse[i].len) ? POLLOUT : 0);
                pfds[nfds].revents = 0;
                nfds++;
            }
        }

        /* Réveil calé sur la prochaine frame : cadence régulière au lieu de 55 à 71 ms */
        int wait_ms = 80;
        if (active_sse > 0) {
            wait_ms = (int)((last_frame + 0.055 - now_monotonic()) * 1000.0);
            if (wait_ms < 0) wait_ms = 0;
            if (wait_ms > 16) wait_ms = 16;
        }
        int ready = poll(pfds, nfds, wait_ms);
        double now = now_monotonic();
        double dt = now - last_tick;
        last_tick = now;
        double sim_time = now - start_time;

        tamagucci_tick(state, dt);

        if (ready > 0) {
            /* Flush or reap existing SSE clients */
            for (nfds_t k = 1; k < nfds; ++k) {
                int idx = pmap[k - 1];
                if (pfds[k].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                    sse_close(&sse[idx]);
                } else {
                    if (pfds[k].revents & POLLIN) {
                        char tmp[16];
                        ssize_t r = recv(sse[idx].fd, tmp, sizeof(tmp), 0);
                        if (r == 0) {
                            sse_close(&sse[idx]);
                            continue;
                        }
                    }
                    if (pfds[k].revents & POLLOUT) {
                        sse_flush(&sse[idx]);
                    }
                }
            }

            /* Accept new HTTP request or SSE stream */
            if (pfds[0].revents & POLLIN) {
                int client_fd = (int)accept(server_fd, NULL, NULL);
                if (client_fd >= 0) {
                    bool kept = handle_client(client_fd, &renderer, state, sim_time, save_path, sse);
                    if (!kept) sock_close(client_fd);
                }
            }
        }

        /* Stream ultra-fine 216x76 3D micro-ASCII frames from pure C at ~18 FPS */
        if (active_sse > 0 && (now - last_frame >= 0.055)) {
            last_frame += 0.055;
            if (now - last_frame > 0.2) last_frame = now; /* retard trop grand : on recale */
            r3d_render_frame(&renderer, state, sim_time, &frame_buf, true);

            const char *ev_hdr = "event: f\n";
            const char *ev_end = "\n";
            for (int i = 0; i < MAX_SSE_CLIENTS; ++i) {
                if (sse[i].fd >= 0 && sse[i].sent >= sse[i].len) {
                    sse_queue(&sse[i], ev_hdr, 9);
                    sse_queue(&sse[i], frame_buf.data, frame_buf.len);
                    sse_queue(&sse[i], ev_end, 1);
                }
            }
        }

        /* Push synchronized HUD state & cooldown bars every 250ms */
        if (active_sse > 0 && (now - last_state_push >= 0.25)) {
            last_state_push = now;
            broadcast_state_sse(sse, state);
        }

        if (state->dirty && (now - last_autosave >= 12.0)) {
            tamagucci_save_write(state, save_path);
            last_autosave = now;
        }
    }

    for (int i = 0; i < MAX_SSE_CLIENTS; ++i) sse_close(&sse[i]);
    r3d_buf_free(&frame_buf);

    printf("\nSauvegarde de %s dans %s...\n", state->name, save_path);
    tamagucci_save_write(state, save_path);
    sock_close(server_fd);
    platform_shutdown();
    printf("À bientôt dans le sanctuaire !\n");
    return 0;
}
