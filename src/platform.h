#ifndef TAMAGUCCI_PLATFORM_H
#define TAMAGUCCI_PLATFORM_H

/*
 * Couche de portabilité POSIX / Windows (MinGW-w64).
 * Seul le réseau, l'horloge et les fichiers passent par ici :
 * la logique du jeu et le rendu ne changent pas.
 */

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600 /* Vista+ : WSAPoll, inet_pton */
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <direct.h>
#include <stdio.h>

typedef ULONG nfds_t;
#define poll WSAPoll

#define SOCK_ERRNO WSAGetLastError()
#define SOCK_EINTR WSAEINTR
#define SOCK_EAGAIN WSAEWOULDBLOCK

/* shortcut: SOCKET rangé dans un int, valable car Windows n'utilise que 32 bits par handle. */
static inline void sock_close(int fd) { closesocket((SOCKET)fd); }

static inline void sock_set_nonblock(int fd) {
    u_long on = 1;
    ioctlsocket((SOCKET)fd, FIONBIO, &on);
}

static inline void sock_set_recv_timeout(int fd, int seconds) {
    DWORD ms = (DWORD)seconds * 1000;
    setsockopt((SOCKET)fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms));
}

/* Cadres ╔═╗ et accents lisibles dans la console Windows. */
static inline void platform_console_utf8(void) { SetConsoleOutputCP(CP_UTF8); }

static inline int platform_init(void) {
    WSADATA wsa;
    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0 ? 0 : -1;
}

static inline void platform_shutdown(void) { WSACleanup(); }

static inline double platform_now(void) {
    static LARGE_INTEGER freq;
    LARGE_INTEGER t;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)freq.QuadPart;
}

static inline int platform_mkdir(const char *dir) { return _mkdir(dir); }

/* rename() de Windows échoue si la cible existe : on remplace explicitement. */
static inline int platform_rename(const char *from, const char *to) {
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? 0 : -1;
}

#else /* POSIX : macOS, Linux, WSL */

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define SOCK_ERRNO errno
#define SOCK_EINTR EINTR
#define SOCK_EAGAIN EAGAIN

static inline void sock_close(int fd) { close(fd); }

static inline void sock_set_nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static inline void sock_set_recv_timeout(int fd, int seconds) {
    struct timeval tv;
    tv.tv_sec = seconds;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}

static inline void platform_console_utf8(void) {}
static inline int platform_init(void) { return 0; }
static inline void platform_shutdown(void) {}

static inline double platform_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static inline int platform_mkdir(const char *dir) { return mkdir(dir, 0755); }
static inline int platform_rename(const char *from, const char *to) { return rename(from, to); }

#endif

#endif
