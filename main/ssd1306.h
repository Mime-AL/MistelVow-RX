#ifndef SSD1306_H
#define SSD1306_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_types.h"

/* OLED panel: SSD1306, 128x32, I2C. Text grid: 2 rows x 8 cols of 16x16 cells. */
#define OLED_WIDTH        128
#define OLED_HEIGHT       32
#define OLED_PAGES        (OLED_HEIGHT / 8)

#define OLED_I2C_PORT     I2C_NUM_0
#define OLED_SDA_GPIO     8
#define OLED_SCL_GPIO     9
#define OLED_I2C_ADDR     0x3C
#define OLED_I2C_FREQ_HZ  100000   /* SSD1306 standard mode; 400kHz is out of spec for many modules */

/* Optional reset pin. Set to the GPIO wired to the module's RST, or -1 if unused. */
#define OLED_RST_GPIO     (-1)

#define OLED_ROWS         2
#define OLED_COLS         8
#define OLED_CHAR_W       16
#define OLED_CHAR_H       16

esp_err_t oled_init(void);

/* Contrast (brightness) levels: full = 0xFF, dim ≈ 5%. */
#define OLED_CONTRAST_FULL  0xFF
#define OLED_CONTRAST_DIM   ((uint8_t)(0xFF * 0.05f))

/* Set contrast via 0x81 SET CONTRAST, level 0x00..0xFF (higher = brighter). */
esp_err_t oled_set_contrast(uint8_t level);

/* Panel power: on = 0xAF DISPLAY ON, off = 0xAE DISPLAY OFF (GDDRAM is kept). */
esp_err_t oled_display_on(bool on);

/* Clear screen (framebuffer + panel). */
esp_err_t oled_clear(void);

/* Push the whole framebuffer to the panel. */
esp_err_t oled_flush(void);

/* Draw one 16x16 glyph at pixel column x, starting at 8-aligned page y_page.
 * inverse=true renders the inverted (negative) form. */
esp_err_t oled_draw_char(int x, int y_page, char c, bool inverse);

/* Place a character at text-grid position (row 0..1, col 0..7). Framebuffer only. */
esp_err_t oled_set_char(uint8_t row, uint8_t col, char c, bool inverse);

/* Write a whole line: up to 8 chars at (row, 0..7), shorter strings padded with
 * spaces, longer strings truncated. Clears the line first, then flushes. */
esp_err_t oled_write_line(uint8_t row, const char *str);

#endif
