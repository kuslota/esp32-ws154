#include "host_fakes.h"
#include "driver/spi_master.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* Include the real driver behind a tracing SPI wrapper. ESP-IDF and its SSD1681
 * RAM-address model come from the host fakes. */

static esp_err_t trace_polling(spi_device_handle_t, spi_transaction_t *);
static esp_err_t trace_interrupt(spi_device_handle_t, spi_transaction_t *);
#define spi_device_polling_transmit trace_polling
#define spi_device_transmit trace_interrupt
#define CONFIG_SSD1681_EXPERIMENTAL_INTERRUPT_FRAME_TX 1
#include "ssd1681_fast.c"
#undef spi_device_polling_transmit
#undef spi_device_transmit

static ssd1681_handle_t panel;
static ssd1681_handle_t *busy_panel = &panel;
static unsigned transaction_command;
static unsigned busy_pulses;
static bool omit_next_busy;

static void busy_pulse(void)
{
    if (omit_next_busy) return;
    host_gpio_level[8] = 1;
    busy_isr(*busy_panel);
    host_clock_us += 100;
    host_gpio_level[8] = 0;
    busy_isr(*busy_panel);
    ++busy_pulses;
}

static void record_transaction(const spi_transaction_t *tx)
{
    const uint8_t *bytes = tx->tx_buffer;
    size_t size = tx->length / 8;
    if (!host_gpio_level[HOST_SSD1681_PIN_DC]) {
        assert(size == 1);
        transaction_command = bytes[0];
        printf("C %02x\n", transaction_command);
        return;
    }

    printf("D %02x %zu", transaction_command, size);
    if (size <= 160) {
        for (size_t i = 0; i < size; ++i) printf(" %02x", bytes[i]);
    } else {
        uint32_t hash = 2166136261u;
        for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 16777619u;
        printf(" fnv=%08" PRIx32, hash);
    }
    puts("");
}

static esp_err_t trace_polling(spi_device_handle_t handle, spi_transaction_t *tx)
{
    record_transaction(tx);
    return spi_device_polling_transmit(handle, tx);
}

static esp_err_t trace_interrupt(spi_device_handle_t handle, spi_transaction_t *tx)
{
    record_transaction(tx);
    return spi_device_transmit(handle, tx);
}

static void stage(const char *text) { printf("S %s\n", text); }

static void init_fixture(void)
{
    busy_panel = &panel;
    host_fakes_reset();
    host_ssd1681_reset(false);
    host_semaphore_wait_hook = busy_pulse;
    transaction_command = 0;
    busy_pulses = 0;
    omit_next_busy = false;
}

static void ws154_cases(void)
{
    static uint8_t full[5000], black[5000], white[5000];
    memset(full, 0x5a, sizeof full);
    black[3] = 0x30;
    white[sizeof white - 5] = 0x03;
    ssd1681_timing_t timing;
    for (unsigned mode = 0; mode < 3; ++mode) {
        init_fixture();
        stage(mode == 0 ? "ws154-standard-open" : mode == 1 ? "ws154-dither-open" : "ws154-gray-open");
        assert(ssd1681_create(NULL, &panel) == ESP_OK);
        assert(ssd1681_power_on(panel) == ESP_OK);
        assert(ssd1681_vendor_full(panel, full, sizeof full, &timing) == ESP_OK);
        if (mode == 0) {
            stage("ws154-standard-partial");
            assert(ssd1681_vendor_partial(panel, full, sizeof full, &timing) == ESP_OK);
        } else {
            stage(mode == 1 ? "ws154-dither-scan" : "ws154-gray-scan");
            assert(ssd1681_vendor_enable_mixed(panel) == ESP_OK);
            assert(ssd1681_vendor_set_mixed_frames(panel, 1) == ESP_OK);
            if (mode == 2) {
                assert(ssd1681_vendor_gray_frame_rate(panel, 7) == ESP_OK);
                assert(ssd1681_vendor_gray_strength(panel, 2) == ESP_OK);
            }
            assert(ssd1681_vendor_mixed_scan(panel, black, white, sizeof black, &timing) == ESP_OK);
            assert(!host_ssd1681.outside_writes);
            assert(!memcmp(host_ssd1681.scanned[1][199], black, 25));
            assert(!memcmp(host_ssd1681.scanned[0][0], white + 4975, 25));
        }
        stage("ws154-close");
        assert(ssd1681_destroy(panel) == ESP_OK && host_gpio_level[6] == 1);
        assert(busy_pulses >= 2 && !host_ssd1681.outside_writes);
    }
}

enum { TOP = 24, ROWS = 152, PLANE = ROWS * 25 };
static uint8_t canvas[5000], black[5000], white[5000];

static void open_gdem(void)
{
    ssd1681_timing_t timing;
    memset(canvas, 0, sizeof canvas);
    for (unsigned row = 0; row < 200; ++row) canvas[row * 25] = (uint8_t)row;
    ssd1681_config_t config = BOARD_DEFAULT;
    config.panel = SSD1681_PANEL_GDEM0189T61;
    assert(ssd1681_create(&config, &panel) == ESP_OK);
    assert(ssd1681_power_on(panel) == ESP_OK);
    assert(ssd1681_vendor_full(panel, canvas, sizeof canvas, &timing) == ESP_OK);
    assert(host_ssd1681.ram_bytes == 2 * PLANE && !host_ssd1681.outside_writes);
    for (unsigned row = 0; row < ROWS; ++row)
        assert(host_ssd1681.scanned[0][row][0] == TOP + row && host_ssd1681.scanned[1][row][0] == TOP + row);
}

static void scan(void)
{
    ssd1681_timing_t timing;
    assert(ssd1681_vendor_mixed_scan(panel, black, white, sizeof black, &timing) == ESP_OK);
    assert(timing.upload_bytes && !host_ssd1681.outside_writes);
    assert(!memcmp(host_ssd1681.scanned[1], black + TOP * 25, PLANE));
    assert(!memcmp(host_ssd1681.scanned[0], white + TOP * 25, PLANE));
}

static void close_gdem(void) { assert(ssd1681_destroy(panel) == ESP_OK && host_gpio_level[6] == 1); }

static void mixed_case(bool gray)
{
    ssd1681_timing_t timing;
    init_fixture();
    stage(gray ? "gdem-gray-open" : "gdem-dither-open");
    open_gdem();
    assert(ssd1681_vendor_enable_mixed(panel) == ESP_OK);
    assert(ssd1681_vendor_set_mixed_frames(panel, 1) == ESP_OK);
    assert(ssd1681_vendor_set_fast_transport(panel, true) == ESP_OK);
    if (gray) {
        assert(ssd1681_vendor_gray_frame_rate(panel, 7) == ESP_OK);
        assert(ssd1681_vendor_gray_strength(panel, 0) == ESP_OK);
        assert(ssd1681_vendor_gray_strength(panel, 1) == ESP_ERR_NOT_SUPPORTED);
        assert(ssd1681_vendor_gray_wave_mode(panel, SSD1681_GRAY_WAVE_WEAK11) == ESP_ERR_NOT_SUPPORTED);
    }
    stage(gray ? "gdem-gray" : "gdem-dither");
    memset(black, 0, sizeof black); memset(white, 0, sizeof white);
    /* First and last visible rows, plus canvas rows the panel does not have. */
    black[TOP * 25] = 0x80; white[(TOP + ROWS) * 25 - 1] = 0x01;
    black[0] = 0x80; white[4999] = 0x01;
    scan();
    memset(black, 0, sizeof black); memset(white, 0, sizeof white);
    scan();
    assert(ssd1681_analog_power(panel, false, &timing) == ESP_OK);
    assert(ssd1681_vendor_mixed_resume(panel, &timing) == ESP_OK);
    black[100 * 25] = 0x10;
    scan();
    memset(black, 0, sizeof black); white[40 * 25] = 0x10;
    scan();
    memset(white, 0, sizeof white); white[41 * 25] = 0x10;
    assert(ssd1681_vendor_mixed_scan(panel, black, white, sizeof black, &timing) == ESP_OK);
    /* Only the four rows around the change are sent; the others are already clear in both planes. */
    assert(timing.upload_bytes == 2 * 4 * 25);
    assert(!memcmp(host_ssd1681.scanned[0], white + TOP * 25, PLANE) && !memcmp(host_ssd1681.scanned[1], black + TOP * 25, PLANE));
    stage(gray ? "gdem-gray-recovery" : "gdem-dither-recovery");
    assert(ssd1681_vendor_full(panel, canvas, sizeof canvas, &timing) == ESP_OK);
    close_gdem();
}

static void gdem_cases(void)
{
    ssd1681_timing_t timing;
    mixed_case(false);
    mixed_case(true);

    init_fixture();
    stage("gdem-vcom");
    open_gdem();
    assert(!ssd1681_gdem0189t61_vcom(0x17) && !ssd1681_gdem0189t61_vcom(0x45) && ssd1681_gdem0189t61_vcom(0x44));
    assert(ssd1681_vendor_enable_mixed(panel) == ESP_OK);
    assert(ssd1681_vendor_set_mixed_frames(panel, 1) == ESP_OK);
    scan();
    scan();
    assert(ssd1681_gdem0189t61_vcom(0x18));
    scan();
    assert(ssd1681_gdem0189t61_vcom(0x36));
    close_gdem();

    init_fixture();
    stage("gdem-standard");
    open_gdem();
    assert(ssd1681_vendor_partial(panel, canvas, sizeof canvas, &timing) == ESP_OK);
    close_gdem();

    init_fixture();
    stage("gdem-fault");
    open_gdem();
    assert(ssd1681_vendor_enable_mixed(panel) == ESP_OK);
    assert(ssd1681_vendor_set_mixed_frames(panel, 1) == ESP_OK);
    omit_next_busy = true;
    assert(ssd1681_vendor_mixed_scan(panel, black, white, sizeof black, &timing) == ESP_ERR_TIMEOUT);
    assert(panel->fault && !panel->powered && host_gpio_level[6] == 1);
    assert(ssd1681_destroy(panel) == ESP_OK);
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "gdem")) gdem_cases();
    else ws154_cases();
    return 0;
}
