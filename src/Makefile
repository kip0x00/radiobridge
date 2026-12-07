CC ?= $(CROSS_COMPILE)gcc
CFLAGS += -std=c11 -Os -Wall
LDFLAGS += -lpthread

all: radiobridge

radiobridge: main.c
	$(CC) $(CFLAGS) -o radiobridge main.c $(LDFLAGS)

clean:
	rm -f radiobridge