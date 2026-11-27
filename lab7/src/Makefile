CC = gcc
CFLAGS = -Wall -Wextra

TARGETS = tcpclient tcpserver udpclient udpserver

all: $(TARGETS)

$(TARGETS): %: %.o
	$(CC) $(CFLAGS) $< -o $@

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f *.o $(TARGETS)

.PHONY: all clean