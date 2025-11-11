CC = gcc
CFLAGS = -Wall -Wextra -std=c99 -D_GNU_SOURCE -pthread
LDFLAGS = -pthread
TARGETS = server client discovery_test

.PHONY: all clean

all: $(TARGETS)

server: server.c transfer.c discovery.c common.h
	$(CC) $(CFLAGS) -o $@ server.c transfer.c discovery.c $(LDFLAGS)

client: client.c transfer.c discovery.c common.h
	$(CC) $(CFLAGS) -o $@ client.c transfer.c discovery.c $(LDFLAGS)

discovery_test: discovery.c common.h
	$(CC) $(CFLAGS) -DDISCOVERY_TEST -o $@ discovery.c

clean:
	rm -f $(TARGETS) *.o

install: all
	cp server client /usr/local/bin/

test: all
	@echo "编译测试通过"