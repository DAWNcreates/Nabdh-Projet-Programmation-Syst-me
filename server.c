/* ============================================================
 * Nabdh server.c
 *
 * Central server: accepts TCP connections from client laptops,
 * spawns one POSIX thread per client, aggregates BPM messages,
 * and writes a structured log file protected by a mutex.
 *
 * Concepts demonstrated:
 *   - sockets (AF_INET, SOCK_STREAM)
 *   - pthread_create / pthread_detach
 *   - pthread_mutex_t (log_mutex, stats_mutex)
 *   - graceful shutdown via SIGINT / SIGTERM
 *   - file management (append-only logs.txt)
 *
 * Build:   gcc server.c -o server -pthread -Wall -Wextra
 * Run:     ./server [port]            (default 5555)
 * ============================================================ */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <time.h>
#include <errno.h>

#include "common.h"

#define MAX_PENDING 16

/* ------------------- Globals (carefully shared) ------------------- */
static FILE            *log_file       = NULL;
static pthread_mutex_t  log_mutex      = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t  stats_mutex    = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t shutdown_flag = 0;
static int              server_sock    = -1;

/* Statistics (always accessed under stats_mutex) */
static int total_messages = 0;
static int total_alerts   = 0;
static int active_clients = 0;

/* ------------------- Helpers ------------------- */
static void timestamp_now(char *buf, size_t n) {
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(buf, n, "%Y-%m-%d %H:%M:%S", &tmv);
}

/* Atomic write to logs.txt + stdout — the mutex makes interleaved
 * writes from N threads safe and readable. */
static void log_line(const char *line) {
    pthread_mutex_lock(&log_mutex);
    fputs(line, log_file);
    fflush(log_file);
    fputs(line, stdout);
    fflush(stdout);
    pthread_mutex_unlock(&log_mutex);
}

/* ------------------- Signal handler ------------------- */
static void on_shutdown(int sig) {
    (void)sig;
    shutdown_flag = 1;
    /* Closing the listening socket unblocks accept() in main */
    if (server_sock >= 0) {
        int s = server_sock;
        server_sock = -1;
        close(s);
    }
}

/* ------------------- Per-client thread ------------------- */
static void *client_handler(void *arg) {
    int csock = *(int *)arg;
    free(arg);

    char client_name[CLIENT_NAME_LEN] = "unknown";
    char hello[BUFFER_SIZE];
    char ts[64], line[BUFFER_SIZE * 2];

    /* 1) Read handshake "HELLO <name>\n" */
    ssize_t n = recv(csock, hello, sizeof(hello) - 1, 0);
    if (n > 0) {
        hello[n] = '\0';
        sscanf(hello, "HELLO %31s", client_name);
    }

    pthread_mutex_lock(&stats_mutex);
    active_clients++;
    pthread_mutex_unlock(&stats_mutex);

    timestamp_now(ts, sizeof(ts));
    snprintf(line, sizeof(line),
             "[%s] [SERVER] Client '%s' connected  (thread=%lu)\n",
             ts, client_name, (unsigned long)pthread_self());
    log_line(line);

    /* 2) Receive BPM messages until the client disconnects */
    bpm_msg_t msg;
    while (!shutdown_flag) {
        n = recv(csock, &msg, sizeof(msg), 0);
        if (n == 0) break;                 /* peer closed cleanly  */
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n != (ssize_t)sizeof(msg)) continue;  /* skip partial */

        timestamp_now(ts, sizeof(ts));
        snprintf(line, sizeof(line),
                 "[%s] [%s] Patient %d  BPM=%-3d  %s\n",
                 ts, msg.client_name, msg.patient_id, msg.bpm,
                 msg.critical ? "*** CRITICAL ***" : "OK");
        log_line(line);

        pthread_mutex_lock(&stats_mutex);
        total_messages++;
        if (msg.critical) total_alerts++;
        pthread_mutex_unlock(&stats_mutex);
    }

    pthread_mutex_lock(&stats_mutex);
    active_clients--;
    pthread_mutex_unlock(&stats_mutex);

    timestamp_now(ts, sizeof(ts));
    snprintf(line, sizeof(line),
             "[%s] [SERVER] Client '%s' disconnected\n", ts, client_name);
    log_line(line);

    close(csock);
    return NULL;
}

/* ------------------- Stats thread (every 10 s) ------------------- */
static void *stats_loop(void *arg) {
    (void)arg;
    while (!shutdown_flag) {
        for (int i = 0; i < 10 && !shutdown_flag; i++) sleep(1);
        if (shutdown_flag) break;

        pthread_mutex_lock(&stats_mutex);
        int c = active_clients, m = total_messages, a = total_alerts;
        pthread_mutex_unlock(&stats_mutex);

        char ts[64], line[BUFFER_SIZE];
        timestamp_now(ts, sizeof(ts));
        snprintf(line, sizeof(line),
                 "[%s] [STATS] active_clients=%d  messages=%d  alerts=%d\n",
                 ts, c, m, a);
        log_line(line);
    }
    return NULL;
}

/* ------------------- Main ------------------- */
int main(int argc, char *argv[]) {
    int port = (argc >= 2) ? atoi(argv[1]) : DEFAULT_SERVER_PORT;

    /* Open append-only log file */
    log_file = fopen("logs.txt", "a");
    if (!log_file) { perror("fopen logs.txt"); return 1; }

    /* Signal handlers */
    struct sigaction sa = {0};
    sa.sa_handler = on_shutdown;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT,  &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);   /* don't die on broken client socket */

    /* TCP socket */
    server_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (server_sock < 0) { perror("socket"); return 1; }

    int opt = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr = {0};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port        = htons(port);

    if (bind(server_sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind"); return 1;
    }
    if (listen(server_sock, MAX_PENDING) < 0) {
        perror("listen"); return 1;
    }

    char ts[64], banner[BUFFER_SIZE];
    timestamp_now(ts, sizeof(ts));
    snprintf(banner, sizeof(banner),
             "\n[%s] [SERVER] === WatchDog++ started on port %d  PID=%d ===\n",
             ts, port, getpid());
    log_line(banner);
    printf("[SERVER] Waiting for client connections...\n");
    printf("[SERVER] Inspect threads via: ps -eLf | grep server\n");
    printf("[SERVER] Inspect FDs    via: ls -l /proc/%d/fd/\n\n", getpid());

    /* Background stats thread */
    pthread_t stats_tid;
    pthread_create(&stats_tid, NULL, stats_loop, NULL);
    pthread_detach(stats_tid);

    /* Accept loop — one thread per client */
    while (!shutdown_flag) {
        struct sockaddr_in cli;
        socklen_t clen = sizeof(cli);
        int csock = accept(server_sock, (struct sockaddr *)&cli, &clen);
        if (csock < 0) {
            if (shutdown_flag) break;
            if (errno == EINTR) continue;
            perror("accept"); continue;
        }

        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &cli.sin_addr, ip, sizeof(ip));
        printf("[SERVER] Incoming connection from %s:%d\n",
               ip, ntohs(cli.sin_port));

        int *psock = malloc(sizeof(int));
        *psock = csock;
        pthread_t tid;
        if (pthread_create(&tid, NULL, client_handler, psock) != 0) {
            perror("pthread_create"); close(csock); free(psock); continue;
        }
        pthread_detach(tid);
    }

    timestamp_now(ts, sizeof(ts));
    snprintf(banner, sizeof(banner),
             "[%s] [SERVER] === WatchDog++ stopped ===\n\n", ts);
    log_line(banner);

    fclose(log_file);
    pthread_mutex_destroy(&log_mutex);
    pthread_mutex_destroy(&stats_mutex);
    printf("[SERVER] Stopped cleanly.\n");
    return 0;
}
