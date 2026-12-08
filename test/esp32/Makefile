CC ?= cc
CFLAGS ?= -std=gnu11 -Wall -Wextra
CFLAGS += -Wno-unused-parameter -Wno-unused-function -Wno-unused-variable
CFLAGS += -ffunction-sections -fdata-sections -DHDZGOGGLE=1
CPPFLAGS += -I../../src -I../../src/core -I../../lib/lvgl -I../../lib/log/include -I../../lib/esp-loader/include
LDLIBS += -pthread
LDFLAGS += -Wl,--gc-sections

.PHONY: all run clean

all: test_esp32_reader

test_esp32_reader: test_esp32_reader.c ../../src/driver/esp32.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ $(LDFLAGS) $(LDLIBS) -o $@

run: test_esp32_reader
	./test_esp32_reader

clean:
	rm -f test_esp32_reader
