# WatchDog++ Health
### Distributed real-time patient monitoring — Programmation Système project

A distributed simulation where each patient is an independent **process** sending heart-rate metrics through **pipes** to a local manager, which forwards them over **TCP sockets** to a central **multi-threaded server**. The server aggregates everything into **mutex-protected logs**, with **SIGUSR1** signals raised on critical readings.

**Team setup:** 1 server laptop + 3 client laptops, all on the same Wi-Fi.

---

## Table of Contents

1. [Architecture](#1-architecture)
2. [Concepts demonstrated](#2-concepts-demonstrated)
3. [Project files](#3-project-files)
4. [Step 1 — Prerequisites (every laptop)](#step-1--prerequisites-every-laptop)
5. [Step 2 — Get the code on every laptop](#step-2--get-the-code-on-every-laptop)
6. [Step 3 — Compile (every laptop)](#step-3--compile-every-laptop)
7. [Step 4 — Network setup](#step-4--network-setup)
8. [Step 5 — Launch the server](#step-5--launch-the-server)
9. [Step 6 — Launch the three clients](#step-6--launch-the-three-clients)
10. [Step 7 — Live monitoring & demo commands](#step-7--live-monitoring--demo-commands)
11. [Step 8 — Manually trigger a critical alert](#step-8--manually-trigger-a-critical-alert)
12. [Step 9 — Clean shutdown](#step-9--clean-shutdown)
13. [Troubleshooting](#troubleshooting)
14. [Quick reference card](#quick-reference-card)

---

## 1. Architecture

```
┌──────────────────────────────────────────────────────────────────────────┐
│                           SERVER LAPTOP                                  │
│                                                                          │
│   ┌────────────────────────────────────────────────────────────────┐     │
│   │                  ./server  (main process)                      │     │
│   │                                                                │     │
│   │  socket listen :5555                                           │     │
│   │  ├── pthread → client handler #1 ──┐                           │     │
│   │  ├── pthread → client handler #2 ──┼─► pthread_mutex_t         │     │
│   │  ├── pthread → client handler #3 ──┘   log_mutex               │     │
│   │  └── pthread → stats thread (every 10s)        │               │     │
│   │                                                ▼               │     │
│   │                                         logs.txt (file)        │     │
│   └────────────────────────────────────────────────────────────────┘     │
└────────────────────────────▲─────────────────────────────────────────────┘
                             │ TCP sockets over LAN
        ┌────────────────────┼────────────────────┐
        │                    │                    │
┌───────┴────────┐  ┌────────┴───────┐  ┌─────────┴──────┐
│ CLIENT LAPTOP 1│  │ CLIENT LAPTOP 2│  │ CLIENT LAPTOP 3│
│   "clientA"    │  │   "clientB"    │  │   "clientC"    │
│                │  │                │  │                │
│  ./client (parent process)                              │
│   │                                                     │
│   ├─ fork() ──► patient 1 ──pipe──► parent              │
│   ├─ fork() ──► patient 2 ──pipe──► parent              │
│   └─ fork() ──► patient 3 ──pipe──► parent              │
│                                                         │
│   patient → SIGUSR1 → parent  if BPM > 120 or < 50      │
│   parent → socket → server                              │
└─────────────────────────────────────────────────────────┘
```

---

## 2. Concepts demonstrated

| Concept                    | Where it lives                                                       |
| -------------------------- | -------------------------------------------------------------------- |
| `fork()`                   | `client.c` — parent forks N patient children                         |
| `pipe()` (unidirectional)  | `client.c` — one pipe per patient, child writes → parent reads       |
| `select()`                 | `client.c` — parent multiplexes N pipes simultaneously               |
| `pthread_create()`         | `server.c` — one thread per connected client + a stats thread        |
| `pthread_mutex_t`          | `server.c` — `log_mutex` guards `logs.txt`, `stats_mutex` guards counters |
| TCP sockets                | both — `socket()`, `bind()`, `listen()`, `accept()`, `connect()`, `send()`, `recv()` |
| `SIGUSR1`                  | patient → parent when BPM is critical                                |
| `SIGTERM` / `SIGINT`       | clean shutdown of both server and clients                            |
| `/proc`                    | inspection of threads (`/proc/PID/status`) and FDs (`/proc/PID/fd/`) |
| File management            | append-only structured `logs.txt` written by the server              |
| `waitpid()`                | parent reaps patient children — no zombies                           |

---

## 3. Project files

```
watchdog/
├── common.h        # shared message struct + constants
├── server.c        # central server: sockets + threads + mutex + logs
├── client.c        # local manager: fork + pipe + signals + socket
├── Makefile        # one-command build
└── logs.txt        # auto-created at runtime by the server
```

> **Compiled binaries are produced in the same folder:** `server` and `client`.

---

## Step 1 — Prerequisites (every laptop)

On **every** laptop (server and the three clients):

```bash
sudo apt update
sudo apt install -y build-essential gcc make net-tools iproute2
gcc --version          # should print a version
```

Linux is assumed (Ubuntu/Debian, or WSL2 on Windows).

---

## Step 2 — Get the code on every laptop

Pick one method:

**Option A — USB stick:** copy the `watchdog/` folder.

**Option B — git (recommended):**

```bash
# On the server laptop, after creating the four files locally:
cd ~/watchdog
git init && git add . && git commit -m "init"
# Then push to GitHub and clone on the other three laptops:
cd ~ && git clone https://github.com/<your-user>/watchdog.git
```

**Option C — `scp`:**

```bash
# from server laptop to a roommate's laptop
scp -r ~/watchdog roommate@192.168.1.50:~/
```

When you're done, every laptop should have:

```bash
ls ~/watchdog
# common.h  client.c  server.c  Makefile
```

---

## Step 3 — Compile (every laptop)

```bash
cd ~/watchdog
make
```

Expected output:

```
gcc -Wall -Wextra -O2 -pthread server.c -o server
gcc -Wall -Wextra -O2 -pthread client.c -o client
```

You should now have two executables in the folder:

```bash
ls -l server client
```

> The **server laptop** technically only needs `./server` and the **client laptops** only need `./client`, but compiling both everywhere is harmless and gives you a backup.

---

## Step 4 — Network setup

### 4.1 On the **server laptop** — find its LAN IP

```bash
hostname -I
# Example:  192.168.1.42
```

Note this IP. Call it **`SERVER_IP`** and share it with your three roommates.

### 4.2 On the **server laptop** — open the port

```bash
sudo ufw allow 5555/tcp
sudo ufw status
```

If `ufw` is inactive (default on many Ubuntu installs), no extra step is needed.

### 4.3 On **each client laptop** — verify connectivity

```bash
ping -c 3 192.168.1.42         # use the actual SERVER_IP
```

Three replies → you're good.

---

## Step 5 — Launch the server

> Always start the server **before** any client. Open three terminals on the server laptop.

### Terminal 1 — the server itself

```bash
cd ~/watchdog
./server 5555
```

You'll see:

```
[2026-05-04 14:32:01] [SERVER] === WatchDog++ started on port 5555  PID=12345 ===
[SERVER] Waiting for client connections...
[SERVER] Inspect threads via: ps -eLf | grep server
[SERVER] Inspect FDs    via: ls -l /proc/12345/fd/
```

### Terminal 2 — live log file (for the demo)

```bash
cd ~/watchdog
tail -f logs.txt
```

### Terminal 3 — live thread/process inspector (very visual for the demo)

```bash
watch -n 1 'echo "--- THREADS ---"; ps -eLf | grep "[s]erver"; \
            echo; echo "--- /proc ---"; \
            cat /proc/$(pgrep -x server)/status | grep -E "Name|Pid|Threads"'
```

You'll watch the **Threads** count climb from 2 → 3 → 4 → 5 as your three roommates connect.

---

## Step 6 — Launch the three clients

> Replace `192.168.1.42` everywhere with your actual `SERVER_IP`.

Each roommate runs **one** of these on their own laptop:

**Roommate 1 (laptop A):**

```bash
cd ~/watchdog
./client 192.168.1.42 5555 clientA 3
```

**Roommate 2 (laptop B):**

```bash
cd ~/watchdog
./client 192.168.1.42 5555 clientB 3
```

**Roommate 3 (laptop C):**

```bash
cd ~/watchdog
./client 192.168.1.42 5555 clientC 3
```

Argument breakdown:

```
./client  <SERVER_IP>  <PORT>  <CLIENT_NAME>  <NUM_PATIENTS>
              │           │         │              │
              │           │         │              └─ how many patients to fork (1..5)
              │           │         └─ unique name shown in logs (clientA / B / C)
              │           └─ must match server port (5555)
              └─ server laptop's LAN IP
```

Expected output on a client laptop:

```
[clientA] Connected to server 192.168.1.42:5555  (PID=8201)
[clientA] Forking 3 patient processes...
[clientA]   Patient 1  PID=8202
[clientA]   Patient 2  PID=8203
[clientA]   Patient 3  PID=8204
[clientA] Streaming BPM data -> server. Press Ctrl+C to stop.
[clientA] P1 BPM=87   ok
[clientA] P2 BPM=124  *** CRITICAL ***
[clientA] P3 BPM=68   ok
...
```

And the server's `logs.txt` (Terminal 2) will start filling with lines like:

```
[2026-05-04 14:33:10] [SERVER] Client 'clientA' connected  (thread=139851657635520)
[2026-05-04 14:33:10] [SERVER] Client 'clientB' connected  (thread=139851649242816)
[2026-05-04 14:33:11] [SERVER] Client 'clientC' connected  (thread=139851640850112)
[2026-05-04 14:33:12] [clientA] Patient 1  BPM=87   OK
[2026-05-04 14:33:12] [clientB] Patient 2  BPM=124  *** CRITICAL ***
[2026-05-04 14:33:13] [clientC] Patient 3  BPM=68   OK
[2026-05-04 14:33:20] [STATS] active_clients=3  messages=14  alerts=3
```

---

## Step 7 — Live monitoring & demo commands

### 7.1 On a client laptop — show the parent + forked patients

```bash
pstree -p $(pgrep -x client)
# OR
ps -o pid,ppid,cmd --ppid $(pgrep -x client)
```

You should see one parent process with 3 children — visual proof of `fork()`.

### 7.2 On a client laptop — inspect a patient via `/proc`

```bash
PATIENT_PID=$(pgrep -f client | tail -n1)
cat /proc/$PATIENT_PID/status | head -n 8
ls -l /proc/$PATIENT_PID/fd/        # one of those FDs is the pipe
```

### 7.3 On the server — show the threads via `/proc`

```bash
SERVER_PID=$(pgrep -x server)
cat /proc/$SERVER_PID/status | grep Threads
ls /proc/$SERVER_PID/task/          # one folder per thread (TID)
ls -l /proc/$SERVER_PID/fd/         # one fd per accepted socket + log file
```

### 7.4 On the server — see currently connected clients

```bash
ss -tnp | grep :5555
# or
netstat -anp | grep :5555
```

---

## Step 8 — Manually trigger a critical alert

Want to force a `*** CRITICAL ***` line during the demo? Two options:

**Option 1 — wait.** Patients randomly hit BPM > 120 within ~30 seconds.

**Option 2 — restart a client with more patients** to increase frequency:

```bash
# On a client laptop
kill -15 $(pgrep -x client)
./client 192.168.1.42 5555 clientA 5    # 5 patients = more frequent alerts
```

Watch the `tail -f logs.txt` window on the server — you'll see `*** CRITICAL ***` lines mixed in, and the `[STATS]` line every 10 s shows `alerts=` climbing.

---

## Step 9 — Clean shutdown

> **Stop clients first, then the server.**

### 9.1 On each client laptop

```bash
# Friendly: send SIGTERM. Parent will kill its patients and waitpid() them.
kill -15 $(pgrep -x client)

# Verify nothing is left
ps -ef | grep "[c]lient"
```

Or simply press **Ctrl+C** in the terminal where `./client` is running.

### 9.2 On the server laptop

```bash
# Stop the live tail in Terminal 2: Ctrl+C
# Stop the watch in Terminal 3:    Ctrl+C
# Stop the server:
kill -15 $(pgrep -x server)
```

Or **Ctrl+C** in Terminal 1.

The server writes a final `=== WatchDog++ stopped ===` line to `logs.txt` and exits cleanly.

### 9.3 Nuclear option (if anything hangs)

```bash
pkill -9 client    # on client laptops
pkill -9 server    # on server laptop
```

---

## Troubleshooting

| Symptom                              | Fix                                                                                                          |
| ------------------------------------ | ------------------------------------------------------------------------------------------------------------ |
| `bind: Address already in use`       | Previous server still running. `pkill -9 server`, wait ~30 s, or change port: `./server 5556`.               |
| Client hangs on `connect()`          | Firewall: `sudo ufw allow 5555/tcp`. Confirm server is up. Ping the server IP. Check both are on same Wi-Fi. |
| `logs.txt` is empty                  | Make sure server's working directory is writable. Confirm clients are connected: `ss -tnp \| grep 5555`.     |
| Zombie patient processes             | Already handled — parent calls `waitpid()` on shutdown. If stuck, `pkill -9 client`.                         |
| Garbled / interleaved log lines      | The mutex around `fputs` should prevent this. If it happens, recheck `log_mutex` is held during the entire write+fflush. |
| `connect: Connection refused`        | Server not listening yet. Wait 1 second after `./server` before launching clients.                            |
| Different LAN — can't reach server   | All four laptops must be on the same Wi-Fi/LAN. Check with `ip route` on each laptop.                         |

---

## Quick reference card

```bash
# ───── SERVER LAPTOP ─────
sudo apt install -y build-essential
cd ~/watchdog && make
sudo ufw allow 5555/tcp
hostname -I                            # share this IP with roommates
./server 5555                          # Terminal 1
tail -f logs.txt                       # Terminal 2
watch -n 1 'ps -eLf | grep "[s]erver"' # Terminal 3 (optional, very visual)

# ───── EACH CLIENT LAPTOP ─────
sudo apt install -y build-essential
cd ~/watchdog && make
ping -c 3 <SERVER_IP>
./client <SERVER_IP> 5555 <clientName> 3
#   clientName must be unique: clientA / clientB / clientC

# ───── SHUTDOWN ─────
kill -15 $(pgrep -x client)            # on each client first
kill -15 $(pgrep -x server)            # then server
```

---

## Demo script (5 minutes for the prof)

1. **Architecture explanation** (30 s) — show the diagram above on screen.
2. **Server up** (15 s) — Terminal 1: `./server 5555`. Terminal 2: `tail -f logs.txt`. Terminal 3: `watch ... ps -eLf`.
3. **One client connects** (30 s) — roommate A runs `./client ... clientA 3`. Show:
   - Server log gets `Client 'clientA' connected (thread=...)`.
   - Thread count in Terminal 3 jumps.
   - On client laptop: `pstree -p $(pgrep -x client)` to show fork tree.
4. **Two more clients connect** (30 s) — roommates B and C launch theirs. Thread count climbs again.
5. **Live data** (1 min) — point at the `logs.txt` tail showing interleaved messages from all three clients with timestamps and `*** CRITICAL ***` alerts.
6. **`/proc` inspection** (1 min) — `cat /proc/$(pgrep server)/status | grep Threads`, `ls /proc/$(pgrep server)/fd/` to show open sockets + log file.
7. **Stats** (30 s) — wait for the next `[STATS]` line in `logs.txt` to show the mutex-protected counters.
8. **Critical alert demo** (30 s) — increase patients on one client to surface alerts faster.
9. **Clean shutdown** (30 s) — Ctrl+C clients, Ctrl+C server, show final `=== stopped ===` line.

Good luck! 🩺
