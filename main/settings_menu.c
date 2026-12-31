#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_log.h"
#include "ssd1306.h"
#include "keypad.h"
#include "psk_ap.h"
#include "radio_channel.h"
#include "espnow_example.h"
#include "settings_menu.h"

static const char *TAG = "settings_menu";

typedef enum {
    UI_NORMAL = 0,
    UI_MENU,
    UI_EDIT,
    UI_PSK,
} ui_state_t;

enum {
    ITEM_BAND = 0,   /* 无线电频道: 2.4G / 5G */
    ITEM_CHAN,       /* 信道号 (valid combos per docs/RadioChannel.md) */
    ITEM_GROUP,      /* 协议分组 Group A-E (= protocol channel pch 0-4) */
    ITEM_PROT,       /* 输出协议 G1/G2 (目前只显示，暂无输出功能) */
    ITEM_PSK,        /* PSK: starts AP + http server */
    ITEM_TIMEOUT,    /* 屏幕休眠超时（分钟），0 = 不休眠 */
    MENU_COUNT
};

static const char *const s_item_names[MENU_COUNT] = { "BAND", "CHAN", "GROUP", "PROT", "PSK", "TMOUT" };

#define GROUP_COUNT    5   /* Group A-E */
#define PROTOCOL_COUNT 2   /* G1 / G2 */

/* PSK provisioning: row 0 scrolls the config IP, row 1 shows the AP password. */
#define PSK_SCROLL_MS  900
#define PSK_IP_STR     "192.168.4.1 "   /* trailing space = gap between scroll loops */

/* Screen sleep: after sleep_timeout_min idle minutes dim to 5%, then 2 more
 * minutes with display off. Any key press wakes the screen. */
#define SLEEP_OFF_EXTRA_MS  (2 * 60 * 1000)
#define SLEEP_POLL_MS       1000          /* idle check period outside PSK mode */

static rx_config_t *s_cfg = NULL;
static QueueHandle_t s_key_queue = NULL;
static ui_state_t   s_state = UI_NORMAL;
static int          s_sel = 0;
static uint8_t      s_psk_scroll = 0;
static TickType_t   s_last_key_tick = 0;
static bool         s_dimmed = false;
static bool         s_screen_off = false;

/* Write one text-grid line (padded with spaces) with optional inverse video. */
static void oled_line(uint8_t row, const char *s, bool inverse)
{
    size_t len = (s != NULL) ? strlen(s) : 0;
    for (uint8_t c = 0; c < OLED_COLS; c++) {
        char ch = (c < len) ? s[c] : ' ';
        oled_set_char(row, c, ch, inverse);
    }
    oled_flush();
}

static void format_value(int item, char *buf, size_t len)
{
    switch (item) {
    case ITEM_BAND:
        snprintf(buf, len, "%s", s_cfg->wifi_band == RX_BAND_5G ? "5G" : "2.4G");
        break;
    case ITEM_CHAN:
        snprintf(buf, len, "C%u", s_cfg->wifi_channel);
        break;
    case ITEM_GROUP:
        snprintf(buf, len, "%c", 'A' + s_cfg->proto_channel);
        break;
    case ITEM_PROT:
        snprintf(buf, len, "G%u", s_cfg->protocol + 1);
        break;
    case ITEM_PSK:
        snprintf(buf, len, "OPEN");
        break;
    case ITEM_TIMEOUT:
        if (s_cfg->sleep_timeout_min == 0) {
            snprintf(buf, len, "OFF");
        } else {
            snprintf(buf, len, "%uMIN", s_cfg->sleep_timeout_min);
        }
        break;
    default:
        snprintf(buf, len, "OPEN");
        break;
    }
}

static void render_normal(void)
{
    char l1[OLED_COLS + 1];
    snprintf(l1, sizeof(l1), "C%u G%c", s_cfg->wifi_channel, 'A' + s_cfg->proto_channel);
    oled_line(0, "MSTVW-RX", false);
    oled_line(1, l1, false);
}

static void render_menu(void)
{
    char l0[OLED_COLS + 1], l1[OLED_COLS + 1];
    snprintf(l0, sizeof(l0), ">%s", s_item_names[s_sel]);
    format_value(s_sel, l1, sizeof(l1));
    /* browsing: nothing inverted, '>' just marks the current item */
    oled_line(0, l0, false);
    oled_line(1, l1, false);
}

static void render_edit(void)
{
    char l1[OLED_COLS + 1];
    format_value(s_sel, l1, sizeof(l1));
    /* selected item is shown inverted */
    oled_line(0, s_item_names[s_sel], true);
    oled_line(1, l1, true);
}

/* dir: +1 = up key, -1 = down key. Values wrap around. */
static void adjust(int item, int dir)
{
    switch (item) {
    case ITEM_BAND:
        s_cfg->wifi_band = (s_cfg->wifi_band == RX_BAND_5G) ? RX_BAND_2G4 : RX_BAND_5G;
        if (!radio_channel_valid(s_cfg->wifi_band, s_cfg->wifi_channel)) {
            s_cfg->wifi_channel = radio_channel_at(s_cfg->wifi_band, 0);
        }
        break;
    case ITEM_CHAN: {
        uint8_t n = radio_channel_count(s_cfg->wifi_band);
        int idx = 0;
        for (uint8_t i = 0; i < n; i++) {
            if (radio_channel_at(s_cfg->wifi_band, i) == s_cfg->wifi_channel) {
                idx = i;
                break;
            }
        }
        idx = (idx + dir + (int)n) % (int)n;
        s_cfg->wifi_channel = radio_channel_at(s_cfg->wifi_band, (uint8_t)idx);
        break;
    }
    case ITEM_GROUP:
        s_cfg->proto_channel =
            (uint8_t)((s_cfg->proto_channel + dir + GROUP_COUNT) % GROUP_COUNT);
        break;
    case ITEM_PROT:
        s_cfg->protocol =
            (uint8_t)((s_cfg->protocol + dir + PROTOCOL_COUNT) % PROTOCOL_COUNT);
        break;
    case ITEM_TIMEOUT:
        /* 0 = OFF, 1..RX_TIMEOUT_MIN_MAX minutes, wraps around */
        s_cfg->sleep_timeout_min = (uint8_t)((s_cfg->sleep_timeout_min + dir +
                                              RX_TIMEOUT_MIN_MAX + 1) % (RX_TIMEOUT_MIN_MAX + 1));
        break;
    default:
        break;
    }
}

/* Any key press wakes the screen: display on + full contrast. */
static void wake_screen(void)
{
    if (s_screen_off) {
        oled_display_on(true);
        s_screen_off = false;
    }
    if (s_dimmed) {
        oled_set_contrast(OLED_CONTRAST_FULL);
        s_dimmed = false;
    }
}

/* Dim to 5% after sleep_timeout_min idle minutes, display off 2 minutes later.
 * PSK provisioning keeps the screen on. Tick subtraction is wrap-safe. */
static void check_sleep(TickType_t now)
{
    if (s_cfg->sleep_timeout_min == 0 || s_state == UI_PSK) {
        return;
    }
    uint32_t idle_ms = (uint32_t)(now - s_last_key_tick) * portTICK_PERIOD_MS;
    uint32_t tmo_ms = (uint32_t)s_cfg->sleep_timeout_min * 60 * 1000;
    if (!s_dimmed && !s_screen_off && idle_ms >= tmo_ms) {
        oled_set_contrast(OLED_CONTRAST_DIM);
        s_dimmed = true;
        ESP_LOGI(TAG, "screen dimmed to 5%% after %u min idle", s_cfg->sleep_timeout_min);
    }
    if (s_dimmed && !s_screen_off && idle_ms >= tmo_ms + SLEEP_OFF_EXTRA_MS) {
        oled_display_on(false);
        s_screen_off = true;
        ESP_LOGI(TAG, "screen off (2 min after dim)");
    }
}

/* Row 0 in UI_PSK: scrolling window over PSK_IP_STR, one char per PSK_SCROLL_MS. */
static void render_psk_ip(void)
{
    char l0[OLED_COLS + 1];
    size_t len = strlen(PSK_IP_STR);
    for (uint8_t c = 0; c < OLED_COLS; c++) {
        l0[c] = PSK_IP_STR[(s_psk_scroll + c) % len];
    }
    l0[OLED_COLS] = '\0';
    oled_line(0, l0, false);
    s_psk_scroll = (uint8_t)((s_psk_scroll + 1) % len);
}

static void enter_psk(void)
{
    char pw[PSK_AP_PW_LEN + 1];
    uint8_t ch = example_wifi_channel();
    esp_err_t ret = psk_ap_start(s_cfg, ch, pw);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "psk_ap_start failed: %s", esp_err_to_name(ret));
        oled_line(0, "PSK", false);
        oled_line(1, "ERROR", false);
        vTaskDelay(pdMS_TO_TICKS(1500));
        s_state = UI_MENU;
        render_menu();
        return;
    }
    s_state = UI_PSK;
    s_psk_scroll = 0;
    wake_screen();                      /* provisioning always keeps the screen on */
    render_psk_ip();                    /* row 0: scrolling config IP */
    oled_line(1, pw, false);             /* row 1: AP password, shown only on screen */
}

static void exit_psk(void)
{
    esp_err_t ret = psk_ap_stop(example_wifi_channel());
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "psk_ap_stop failed: %s", esp_err_to_name(ret));
    }
}

/* Persist the config and make BAND/CHAN take effect on the radio right
 * away (GROUP/PROT/PSK are protocol-level and need no radio change). */
static void save_and_apply(void)
{
    ESP_ERROR_CHECK(config_save(s_cfg));
    esp_err_t ret = example_espnow_apply_channel(example_wifi_channel());
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "apply channel failed: %s", esp_err_to_name(ret));
    }
}

static void ui_task(void *arg)
{
    key_event_t ev;
    render_normal();

    while (1) {
        /* PSK mode wakes up to scroll row 0; other states poll for screen sleep. */
        TickType_t wait = (s_state == UI_PSK) ? pdMS_TO_TICKS(PSK_SCROLL_MS)
                                               : pdMS_TO_TICKS(SLEEP_POLL_MS);
        if (xQueueReceive(s_key_queue, &ev, wait) != pdTRUE) {
            if (s_state == UI_PSK) {
                render_psk_ip();
            } else {
                check_sleep(xTaskGetTickCount());
            }
            continue;
        }
        s_last_key_tick = xTaskGetTickCount();   /* any key restarts the idle timer */
        wake_screen();
        switch (s_state) {
        case UI_NORMAL:
            if (ev.key == KEY_ID_MID && ev.action == KEY_ACTION_PRESS) {
                s_state = UI_MENU;
                s_sel = 0;
                render_menu();
            }
            break;

        case UI_MENU:
            if (ev.key == KEY_ID_UP && ev.action == KEY_ACTION_PRESS) {
                s_sel = (s_sel + MENU_COUNT - 1) % MENU_COUNT;
                render_menu();
            } else if (ev.key == KEY_ID_DOWN && ev.action == KEY_ACTION_PRESS) {
                s_sel = (s_sel + 1) % MENU_COUNT;
                render_menu();
            } else if (ev.key == KEY_ID_MID && ev.action == KEY_ACTION_PRESS) {
                if (s_sel == ITEM_PSK) {
                    enter_psk();
                } else {
                    s_state = UI_EDIT;
                    render_edit();
                }
            } else if (ev.key == KEY_ID_MID && ev.action == KEY_ACTION_LONG) {
                save_and_apply();
                s_state = UI_NORMAL;
                render_normal();
            }
            break;

        case UI_EDIT:
            if (ev.key == KEY_ID_UP && ev.action == KEY_ACTION_PRESS) {
                adjust(s_sel, +1);
                render_edit();
            } else if (ev.key == KEY_ID_DOWN && ev.action == KEY_ACTION_PRESS) {
                adjust(s_sel, -1);
                render_edit();
            } else if (ev.key == KEY_ID_MID && ev.action == KEY_ACTION_PRESS) {
                save_and_apply();
                s_state = UI_MENU;
                render_menu();
            } else if (ev.key == KEY_ID_MID && ev.action == KEY_ACTION_LONG) {
                save_and_apply();
                s_state = UI_NORMAL;
                render_normal();
            }
            break;

        case UI_PSK:
            if (ev.key == KEY_ID_MID && ev.action == KEY_ACTION_LONG) {
                exit_psk();
                s_state = UI_NORMAL;
                render_normal();
            }
            break;
        }
    }
}

void settings_menu_start(rx_config_t *cfg, QueueHandle_t key_queue)
{
    s_cfg = cfg;
    s_key_queue = key_queue;
    s_state = UI_NORMAL;
    s_sel = 0;
    s_last_key_tick = xTaskGetTickCount();
    s_dimmed = false;
    s_screen_off = false;
    xTaskCreate(ui_task, "settings_ui", 4096, NULL, 5, NULL);
    ESP_LOGI(TAG, "settings menu ready");
}
