CC ?= cc
CFLAGS ?= -std=gnu11 -Wall -Wextra -Wno-unused-parameter

.PHONY: all run clean

all: test_wifi_ap

test_wifi_ap: test_wifi_ap.c ../../src/core/wifi_ap.c ../../src/util/strings.c
	$(CC) $(CFLAGS) -I../../src $^ -o $@

run: all
	./test_wifi_ap

clean:
	rm -f test_wifi_ap
