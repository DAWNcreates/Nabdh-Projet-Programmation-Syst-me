/* ============================================================
 * WatchDog++ Health — common.h
 * Shared types & constants between server and client.
 * ============================================================ */
#ifndef COMMON_H
#define COMMON_H

#define DEFAULT_SERVER_PORT 5555
#define MAX_PATIENTS        5      /* per client laptop */
#define BPM_CRITICAL_HIGH   120
#define BPM_CRITICAL_LOW    50
#define BUFFER_SIZE         256
#define CLIENT_NAME_LEN     32

/* Single message exchanged: patient -> client parent (via pipe)
 *                           client parent -> server (via socket) */
typedef struct {
    int  patient_id;                 /* 1..MAX_PATIENTS */
    int  bpm;                        /* heart rate */
    char client_name[CLIENT_NAME_LEN]; /* filled by parent before sending */
    long timestamp;                  /* unix epoch */
    int  critical;                   /* 1 if BPM out of safe range */
} bpm_msg_t;

#endif /* COMMON_H */
