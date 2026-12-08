// The ESP32 UART reader thread waits in select() with a 100 ms timeout and
// calls esp32_handler_timeout() on each timeout. Linux select() rewrites the
// timeout with the time left, so a timeout set up once before the loop is
// {0,0} after the first expiry and the thread spins at 100% CPU.
//
// Runs the real reader thread from src/driver/esp32.c against a pipe that never
// carries data and counts the timeout callbacks over QUIET_MS.

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "driver/esp32.h"

#define QUIET_MS 550
// 100 ms timeout -> about 5 callbacks in QUIET_MS; allow generous slack.
#define MAX_TIMEOUTS 10

static int pipe_fds[2] = {-1, -1};
static volatile int timeouts;

// ---- stubs for esp32.c's dependencies

int uart_open(int port) {
    if (pipe(pipe_fds) != 0)
        return -1;
    return pipe_fds[0];
}
void uart_close(int fd) {
    close(pipe_fds[0]);
    close(pipe_fds[1]);
}
int uart_read(int fd, uint8_t *data, int len) { return (int)read(fd, data, len); }
void uart_write_byte(int fd, uint8_t data) {}
void gpio_set(int gpio, bool val) {}
void log_printf(const char *file, const char *func, int line, int level, const char *fmt, ...) {}

void esp32_handler_set_uart(uint32_t fd_uart) {}
bool esp32_handler_process_byte(uint8_t byte) { return true; }
void esp32_handler_timeout() { timeouts++; }

int main(void) {
    enable_esp32(); // starts the reader thread; sleeps 50 ms itself
    timeouts = 0;
    struct timespec ts = {QUIET_MS / 1000, (QUIET_MS % 1000) * 1000000L};
    nanosleep(&ts, NULL);
    int n = timeouts;
    disable_esp32(); // joins the thread (exits within one timeout)

    if (n > MAX_TIMEOUTS) {
        printf("FAIL test_esp32_reader: %d timeout callbacks in %d ms (expected <= %d) - reader busy-polls\n",
               n, QUIET_MS, MAX_TIMEOUTS);
        return 1;
    }
    if (n == 0) {
        printf("FAIL test_esp32_reader: no timeout callbacks in %d ms\n", QUIET_MS);
        return 1;
    }
    printf("PASS test_esp32_reader: %d timeout callbacks in %d ms\n", n, QUIET_MS);
    return 0;
}
