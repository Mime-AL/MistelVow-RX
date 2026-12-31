#include <string.h>
#include "freertos/FreeRTOS.h"
#include "driver/i2c_master.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "ssd1306.h"
#include "font16x16.h"

static const char *TAG = "ssd1306";

#define I2C_TIMEOUT_MS 1000

static i2c_master_bus_handle_t s_bus = NULL;
static i2c_master_dev_handle_t s_dev = NULL;
static uint8_t s_fb[OLED_PAGES][OLED_WIDTH];

static esp_err_t oled_cmd(const uint8_t *cmds, size_t len)
{
    uint8_t buf[32];
    if (len > sizeof(buf) - 1) {
        return ESP_ERR_INVALID_SIZE;
    }
    buf[0] = 0x00; /* control byte: command */
    memcpy(buf + 1, cmds, len);
    return i2c_master_transmit(s_dev, buf, len + 1, I2C_TIMEOUT_MS);
}

esp_err_t oled_init(void)
{
    if (OLED_RST_GPIO >= 0) {
        gpio_set_direction(OLED_RST_GPIO, GPIO_MODE_OUTPUT);
        gpio_set_level(OLED_RST_GPIO, 0);
        vTaskDelay(10 / portTICK_PERIOD_MS);
        gpio_set_level(OLED_RST_GPIO, 1);
        vTaskDelay(10 / portTICK_PERIOD_MS);
    }

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = OLED_I2C_PORT,
        .sda_io_num = OLED_SDA_GPIO,
        .scl_io_num = OLED_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t ret = i2c_new_master_bus(&bus_cfg, &s_bus);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus failed: %s", esp_err_to_name(ret));
        return ret;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = OLED_I2C_ADDR,
        .scl_speed_hz = OLED_I2C_FREQ_HZ,
    };
    ret = i2c_master_bus_add_device(s_bus, &dev_cfg, &s_dev);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "i2c_master_bus_add_device failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = i2c_master_probe(s_bus, OLED_I2C_ADDR, I2C_TIMEOUT_MS);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "no device at 0x%02X: %s", OLED_I2C_ADDR, esp_err_to_name(ret));
        return ret;
    }

    /* SSD1306 init sequence for 128x32, matching the vendor C51 example
     * (docs/0.91OLED.../SRC/oled.c): page addressing (no 0x20 command),
     * charge pump on, contrast 0xFF. */
    static const uint8_t init_seq[] = {
        0xAE,       // display off
        0x40,       // start line = 0
        0xB0,       // page 0
        0xC8,       // COM output scan direction: remapped
        0x81, 0xFF, // contrast (max, per C51 example)
        0xA1,       // segment remap
        0xA6,       // normal (non-inverted) display
        0xA8, 0x1F, // multiplex ratio = 32
        0xD3, 0x00, // display offset = 0
        0xD5, 0xF0, // clock divide ratio / osc freq (per C51 example)
        0xD9, 0x22, // pre-charge period (per C51 example)
        0xDA, 0x02, // COM pins config for 32-row panel
        0xDB, 0x49, // VCOMH deselect level (per C51 example)
        0x8D, 0x14, // charge pump on
        0xAF,       // display on
    };
    ret = oled_cmd(init_seq, sizeof(init_seq));
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "init sequence failed: %s", esp_err_to_name(ret));
        return ret;
    }
    vTaskDelay(100 / portTICK_PERIOD_MS);

    memset(s_fb, 0, sizeof(s_fb));
    ret = oled_flush();
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "SSD1306 ready at 0x%02X, %d Hz", OLED_I2C_ADDR, OLED_I2C_FREQ_HZ);
    }
    return ret;
}

esp_err_t oled_set_contrast(uint8_t level)
{
    const uint8_t cmd[] = { 0x81, level };
    return oled_cmd(cmd, sizeof(cmd));
}

esp_err_t oled_display_on(bool on)
{
    const uint8_t cmd[] = { on ? 0xAF : 0xAE };
    return oled_cmd(cmd, sizeof(cmd));
}

esp_err_t oled_flush(void)
{
    /* Page addressing mode (default, as in the C51 example): position each page
     * with 0xB0+page / 0x00 / 0x10, then send 128 data bytes for that page. */
    for (int p = 0; p < OLED_PAGES; p++) {
        const uint8_t pos[] = { 0xB0 + p, 0x00, 0x10 };
        esp_err_t ret = oled_cmd(pos, sizeof(pos));
        if (ret != ESP_OK) {
            return ret;
        }
        uint8_t buf[1 + OLED_WIDTH];
        buf[0] = 0x40; /* control byte: data */
        memcpy(buf + 1, s_fb[p], OLED_WIDTH);
        ret = i2c_master_transmit(s_dev, buf, sizeof(buf), I2C_TIMEOUT_MS);
        if (ret != ESP_OK) {
            return ret;
        }
    }
    return ESP_OK;
}

esp_err_t oled_clear(void)
{
    memset(s_fb, 0, sizeof(s_fb));
    return oled_flush();
}

esp_err_t oled_draw_char(int x, int y_page, char c, bool inverse)
{
    if (x < 0 || x + OLED_CHAR_W > OLED_WIDTH || y_page < 0 || y_page + 2 > OLED_PAGES) {
        return ESP_ERR_INVALID_ARG;
    }
    if ((uint8_t)c < FONT16X16_FIRST || (uint8_t)c >= FONT16X16_FIRST + FONT16X16_COUNT) {
        c = ' ';
    }
    const uint8_t *g = font16x16[inverse ? 1 : 0][(uint8_t)c - FONT16X16_FIRST];
    for (int col = 0; col < OLED_CHAR_W; col++) {
        s_fb[y_page + 0][x + col] = g[col * 2 + 0];
        s_fb[y_page + 1][x + col] = g[col * 2 + 1];
    }
    return ESP_OK;
}

esp_err_t oled_set_char(uint8_t row, uint8_t col, char c, bool inverse)
{
    if (row >= OLED_ROWS || col >= OLED_COLS) {
        return ESP_ERR_INVALID_ARG;
    }
    return oled_draw_char(col * OLED_CHAR_W, row * (OLED_CHAR_H / 8), c, inverse);
}

esp_err_t oled_write_line(uint8_t row, const char *str)
{
    if (row >= OLED_ROWS || str == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    for (int i = 0; i < OLED_COLS; i++) {
        char c = str[i];
        if (c == '\0') {
            c = ' ';
        }
        oled_set_char(row, i, c, false);
    }
    return oled_flush();
}
