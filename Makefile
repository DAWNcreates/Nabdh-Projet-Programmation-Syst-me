# WatchDog++ Health  -  Makefile
# Build:   make
# Clean:   make clean

CC      = gcc
CFLAGS  = -Wall -Wextra -O2 -pthread
TARGETS = server client

all: $(TARGETS)

server: server.c common.h
	$(CC) $(CFLAGS) server.c -o server

client: client.c common.h
	$(CC) $(CFLAGS) client.c -o client

clean:
	rm -f $(TARGETS) logs.txt

.PHONY: all clean
