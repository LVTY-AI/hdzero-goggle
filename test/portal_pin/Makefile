CC ?= cc
CFLAGS ?= -std=gnu11 -Wall -Wextra -Wno-unused-parameter
CPPFLAGS += -I../../src -I../../lib/minIni/src

.PHONY: all run clean

all: test_portal_pin

test_portal_pin: test_portal_pin.c ../../src/core/portal_pin.c ../../src/core/portal_pin.h ../../lib/minIni/src/minIni.c
	$(CC) $(CFLAGS) $(CPPFLAGS) test_portal_pin.c ../../src/core/portal_pin.c ../../lib/minIni/src/minIni.c -o $@

run: all
	./test_portal_pin

clean:
	rm -f test_portal_pin
