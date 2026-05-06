/* ============================================================
 * WatchDog++ Health — client.c
 *
 * Client manager: forks N "patient" processes, reads their BPM
 * via pipes, and forwards each reading to the central server
 * over a TCP socket.
 *
 * Concepts demonstrated:
 *   - fork()                (one child per simulated patient)
 *   - pipe()                (patient -> parent, unidirectional)
 *   - select()              (multiplex N pipes in the parent)
 *   - SIGUSR1 / SIGTERM     (critical alert + clean shutdown)
 *   - sockets               (parent -> server)
 *   - waitpid()             (reap children, no zombies)
 *
 * Build:   gcc client.c -o client -pthread -Wall -Wextra
 * Run:     ./client <server_ip> <port> <client_name> <num_patients>
 *   ex:    ./client 192.168.1.42 5555 clientA 3
 * ============================================================ */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/select.h>
#include <time.h>
#include <errno.h>

#include "common.h"

/* ------------------- Globals (signal-safe) ------------------- */
static volatile sig_atomic_t critical_flag = 0;
static volatile sig_atomic_t shutdown_flag = 0;
static pid_t patient_pids[MAX_PATIENTS];
static int   num_patients = 0;

/* ------------------- Signal handlers ------------------- */
static void on_sigusr1(int sig) { (void)sig; critical_flag = 1; }
static void on_shutdown(int sig){ (void)sig; shutdown_flag = 1; }

/* ------------------- Patient (child) ------------------- */
/* Generates a random BPM every few seconds, writes a bpm_msg_t
 * struct down the pipe, and signals the parent on critical values. */
static void patient_loop(int pipe_w, int patient_id, pid_t parent_pid) {
    /* Different seed per child */
    srand((unsigned)time(NULL) ^ ((unsigned)getpid() << 8));

    while (1) {
        bpm_msg_t msg;
        memset(&msg, 0, sizeof(msg));
        msg.patient_id = patient_id;
        msg.bpm        = 50 + rand() % 110;        /* 50..159 */
        msg.timestamp  = (long)time(NULL);
        msg.critical   = (msg.bpm > BPM_CRITICAL_HIGH ||
                          msg.bpm < BPM_CRITICAL_LOW) ? 1 : 0;

        if (write(pipe_w, &msg, sizeof(msg)) != (ssize_t)sizeof(msg)) {
            /* Parent has gone away, exit quietly */
            break;
        }

        /* Notify the parent immediately on critical readings */
        if (msg.critical) kill(parent_pid, SIGUSR1);

        sleep(2 + rand() % 3);                     /* 2..4 sec */
    }
    close(pipe_w);
    _exit(0);
}

/* ------------------- Main (parent) ------------------- */
int main(int argc, char *argv[]) {
    if (argc != 5) {
        fprintf(stderr,
            "Usage: %s <server_ip> <server_port> <client_name> <num_patients>\n"
            "  ex:  %s 192.168.1.42 5555 clientA 3\n",
            argv[0], argv[0]);
        return 1;
    }

    const char *server_ip   = argv[1];
    int         server_port = atoi(argv[2]);
    const char *client_name = argv[3];
    num_patients            = atoi(argv[4]);

    if (num_patients < 1 || num_patients > MAX_PATIENTS) {
        fprintf(stderr, "[%s] num_patients must be 1..%d\n",
                client_name, MAX_PATIENTS);
        return 1;
    }

    /* Signal handlers (parent) */
    struct sigaction sa = {0};
    sa.sa_handler = on_sigusr1;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    sigaction(SIGUSR1, &sa, NULL);

    sa.sa_handler = on_shutdown;
    sa.sa_flags   = 0;     /* allow EINTR to wake select() */
    sigaction(SIGINT,  &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    /* Connect to the server */
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) { perror("socket"); return 1; }

    struct sockaddr_in srv = {0};
    srv.sin_family = AF_INET;
    srv.sin_port   = htons(server_port);
    if (inet_pton(AF_INET, server_ip, &srv.sin_addr) <= 0) {
        fprintf(stderr, "Invalid server IP: %s\n", server_ip);
        return 1;
    }
    if (connect(sock, (struct sockaddr *)&srv, sizeof(srv)) < 0) {
        perror("connect"); return 1;
    }
    printf("[%s] Connected to server %s:%d  (PID=%d)\n",
           client_name, server_ip, server_port, getpid());

    /* Handshake */
    char hello[BUFFER_SIZE];
    int  hlen = snprintf(hello, sizeof(hello), "HELLO %s\n", client_name);
    send(sock, hello, hlen, 0);

    /* Create one pipe per patient and fork children */
    int pipes[MAX_PATIENTS][2];
    pid_t parent_pid = getpid();

    printf("[%s] Forking %d patient processes...\n", client_name, num_patients);
    for (int i = 0; i < num_patients; i++) {
        if (pipe(pipes[i]) < 0) { perror("pipe"); return 1; }

        pid_t pid = fork();
        if (pid < 0) { perror("fork"); return 1; }

        if (pid == 0) {
            /* --- Child --- */
            close(pipes[i][0]);             /* close read end  */
            for (int j = 0; j < i; j++) {   /* close older pipes entirely */
                close(pipes[j][0]);
                close(pipes[j][1]);
            }
            close(sock);                    /* child doesn't need socket */
            patient_loop(pipes[i][1], i + 1, parent_pid);
            /* not reached */
        }

        /* --- Parent --- */
        patient_pids[i] = pid;
        close(pipes[i][1]);                 /* parent only reads */
        printf("[%s]   Patient %d  PID=%d\n", client_name, i + 1, pid);
    }

    printf("[%s] Streaming BPM data -> server. Press Ctrl+C to stop.\n",
           client_name);

    /* Multiplex all pipes with select() */
    while (!shutdown_flag) {
        fd_set rfds;
        FD_ZERO(&rfds);
        int maxfd = -1;
        for (int i = 0; i < num_patients; i++) {
            FD_SET(pipes[i][0], &rfds);
            if (pipes[i][0] > maxfd) maxfd = pipes[i][0];
        }

        struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
        int ret = select(maxfd + 1, &rfds, NULL, NULL, &tv);

        if (critical_flag) {
            critical_flag = 0;
            fprintf(stderr,
                "[%s] !!! SIGUSR1 received - critical reading in pipeline\n",
                client_name);
        }
        if (ret < 0) {
            if (errno == EINTR) continue;
            perror("select"); break;
        }

        for (int i = 0; i < num_patients; i++) {
            if (!FD_ISSET(pipes[i][0], &rfds)) continue;

            bpm_msg_t msg;
            ssize_t n = read(pipes[i][0], &msg, sizeof(msg));
            if (n != (ssize_t)sizeof(msg)) continue;

            /* Stamp our client name and forward to the server */
            strncpy(msg.client_name, client_name, CLIENT_NAME_LEN - 1);
            msg.client_name[CLIENT_NAME_LEN - 1] = '\0';

            if (send(sock, &msg, sizeof(msg), 0) < 0) {
                perror("send"); shutdown_flag = 1; break;
            }
            printf("[%s] P%d BPM=%-3d  %s\n",
                   client_name, msg.patient_id, msg.bpm,
                   msg.critical ? "*** CRITICAL ***" : "ok");
        }
    }

    /* Cleanup */
    printf("\n[%s] Shutting down...\n", client_name);
    for (int i = 0; i < num_patients; i++) {
        if (patient_pids[i] > 0) kill(patient_pids[i], SIGTERM);
    }
    for (int i = 0; i < num_patients; i++) {
        if (patient_pids[i] > 0) waitpid(patient_pids[i], NULL, 0);
        close(pipes[i][0]);
    }
    close(sock);
    printf("[%s] Stopped cleanly.\n", client_name);
    return 0;
}
