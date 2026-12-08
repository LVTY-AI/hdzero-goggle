CC ?= cc
CFLAGS ?= -std=gnu11 -Wall -Wextra
CFLAGS += -Wno-unused-parameter -DHDZGOGGLE=1
CPPFLAGS += -I../../src -I../../lib/lvgl

.PHONY: all run clean

all: test_ui_lv

test_ui_lv: test_ui_lv.c ../../src/ui/ui_lv.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@

run: test_ui_lv
	./test_ui_lv

clean:
	rm -f test_ui_lv
