/* Exercise the public functions from the actual driver with a deterministic UART. */
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "modbus_master.h"

static unsigned passed, failed;
static int locked;
static struct {
    TickType_t now, first_at, rest_at;
    const uint8_t *reply;
    size_t size, split, pos;
    uint8_t tx[8];
    size_t sent;
    bool bad_read, bad_write;
    esp_err_t tx_result, flush_result;
} bus;

SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &locked; }
int xSemaphoreTake(SemaphoreHandle_t m, TickType_t wait)
{
    (void)wait;
    if (*m) return pdFALSE;
    *m = 1;
    return pdTRUE;
}
int xSemaphoreGive(SemaphoreHandle_t m) { *m = 0; return pdTRUE; }
TickType_t xTaskGetTickCount(void) { return bus.now; }

esp_err_t uart_flush_input(uart_port_t port) { (void)port; return bus.flush_result; }
int uart_write_bytes(uart_port_t port, const void *buf, size_t length)
{
    (void)port;
    bus.sent = length;
    if (bus.bad_write || length != sizeof(bus.tx)) return -1;
    memcpy(bus.tx, buf, length);
    return (int)length;
}
esp_err_t uart_wait_tx_done(uart_port_t port, uint32_t ticks)
{
    (void)port;
    (void)ticks;
    return bus.tx_result;
}

/* ESP-IDF v6.1 waits afresh per ring-buffer chunk. A short read returns the
 * bytes collected so far. Arrival times are absolute 10 ms ticks in this test. */
int uart_read_bytes(uart_port_t port, void *buf, uint32_t length, uint32_t ticks)
{
    (void)port;
    if (bus.bad_read) return -1;
    size_t n = 0;
    while (n < length) {
        bool first = bus.pos < bus.split;
        TickType_t at = first ? bus.first_at : bus.rest_at;
        if (bus.pos == bus.size || at > bus.now + ticks) {
            bus.now += ticks;
            break;
        }
        if (bus.now < at) bus.now = at;
        size_t count = (first ? bus.split : bus.size) - bus.pos;
        if (count > length - n) count = length - n;
        memcpy((uint8_t *)buf + n, bus.reply + bus.pos, count);
        bus.pos += count;
        n += count;
    }
    return (int)n;
}

static void setup(const uint8_t *reply, size_t n)
{
    memset(&bus, 0, sizeof(bus));
    bus.reply = reply;
    bus.size = bus.split = n;
}
#define REPLY(bytes) setup((bytes), sizeof(bytes))

static void check(const char *name, bool ok)
{
    ok = ok && !locked;
    printf("%s %s (ticks=%u)\n", ok ? "PASS" : "FAIL", name, (unsigned)bus.now);
    if (ok) ++passed;
    else ++failed;
}
static void expect_error(const char *name, esp_err_t expected, unsigned ticks)
{
    uint16_t regs[2] = {0x1111, 0x2222};
    esp_err_t result = modbus_master_read_holding_regs(1, 0, 2, regs);
    if (result != expected) printf("  result=%d expected=%d\n", result, expected);
    check(name, result == expected && regs[0] == 0x1111 && regs[1] == 0x2222 && bus.now == ticks);
}

int main(void)
{
    static const uint8_t request[] = {1,3,0,0,0,2,0xc4,0x0b};
    static const uint8_t reply[] = {1,3,4,1,0,2,0x58,0xfb,0x55};
    static const uint8_t last_request[] = {1,3,0xff,0xff,0,1,0x84,0x2e};
    static const uint8_t single[] = {1,3,2,0x12,0x34,0xb5,0x33};
    static const uint8_t exception[] = {1,0x83,2,0xc0,0xf1};
    static const uint8_t wrong_id[] = {2,3,4,1,0,2,0x58,0xc8,0x55};
    static const uint8_t wrong_fc[] = {1,4,4,1,0,2,0x58,0xfa,0xe2};
    static const uint8_t wrong_size[] = {1,3,6,1,0,2,0x58,0x82,0x95};
    static const uint8_t bad_crc[] = {1,3,4,1,0,2,0x58,0xfb,0x54};
    uint16_t regs[2] = {0};
    modbus_master_config_t cfg = { UART_NUM_1, 17, 18, UART_PIN_NO_CHANGE, 9600, 500 };
    check("before init", modbus_master_read_holding_regs(1, 0, 2, regs) == ESP_ERR_INVALID_STATE);
    check("init", modbus_master_init(&cfg) == ESP_OK);
    REPLY(reply);
    check("two registers", modbus_master_read_holding_regs(1, 0, 2, regs) == ESP_OK &&
          bus.sent == 8 && !memcmp(bus.tx, request, 8) && regs[0] == 256 && regs[1] == 600);
    REPLY(single);
    check("last register", modbus_master_read_holding_regs(1, 0xffff, 1, regs) == ESP_OK &&
          !memcmp(bus.tx, last_request, 8) && regs[0] == 0x1234 && regs[1] == 600);
    setup(NULL, 0);
    check("address overflow", modbus_master_read_holding_regs(1, 0xffff, 2, regs) == ESP_ERR_INVALID_ARG && !bus.sent);
    check("station 0", modbus_master_read_holding_regs(0, 0, 2, regs) == ESP_ERR_INVALID_ARG && !bus.sent);
    check("station 248", modbus_master_read_holding_regs(248, 0, 2, regs) == ESP_ERR_INVALID_ARG && !bus.sent);
    check("count 0", modbus_master_read_holding_regs(1, 0, 0, regs) == ESP_ERR_INVALID_ARG && !bus.sent);
    check("count 126", modbus_master_read_holding_regs(1, 0, 126, regs) == ESP_ERR_INVALID_ARG && !bus.sent);
    check("no output buffer", modbus_master_read_holding_regs(1, 0, 2, NULL) == ESP_ERR_INVALID_ARG && !bus.sent);
    REPLY(exception);
    expect_error("exception without delay", ESP_ERR_INVALID_RESPONSE, 0);
    REPLY(wrong_id);
    expect_error("wrong ID", ESP_ERR_INVALID_RESPONSE, 0);
    REPLY(wrong_fc);
    expect_error("wrong function", ESP_ERR_INVALID_RESPONSE, 0);
    REPLY(wrong_size);
    expect_error("wrong byte count", ESP_ERR_INVALID_RESPONSE, 0);
    REPLY(bad_crc);
    expect_error("bad CRC", ESP_ERR_INVALID_CRC, 0);
    setup(NULL, 0);
    expect_error("silence", ESP_ERR_TIMEOUT, 50);
    setup(reply, 3);
    bus.first_at = 20;
    expect_error("partial frame", ESP_ERR_TIMEOUT, 50);
    REPLY(reply);
    bus.first_at = 20; bus.split = 3; bus.rest_at = 55;
    expect_error("late suffix", ESP_ERR_TIMEOUT, 50);
    REPLY(reply);
    bus.bad_read = true;
    expect_error("UART read failure", ESP_FAIL, 0);
    REPLY(reply);
    bus.bad_write = true;
    expect_error("UART write failure", ESP_FAIL, 0);
    REPLY(reply);
    bus.tx_result = ESP_ERR_TIMEOUT;
    expect_error("TX timeout", ESP_ERR_TIMEOUT, 0);
    REPLY(reply);
    bus.flush_result = ESP_FAIL;
    expect_error("flush failure", ESP_FAIL, 0);
    REPLY(reply);
    bus.first_at = 5; bus.split = 3; bus.rest_at = 15;
    check("recovery and split response", modbus_master_read_holding_regs(1, 0, 2, regs) == ESP_OK &&
          regs[0] == 256 && regs[1] == 600 && bus.now == 15);
    printf("%u passed, %u failed\n", passed, failed);
    return failed ? 1 : 0;
}
