#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "keypad.h"

#define KEYPAD_POLL_MS          10
#define KEYPAD_DEBOUNCE_TICKS   3     /* 30 ms stable before accepting a level */
#define KEYPAD_LONG_PRESS_MS    1000  /* middle key: hold this long for a long press */
#define KEYPAD_REPEAT_DELAY_MS  600   /* up/down: hold this long before auto-repeat */
#define KEYPAD_REPEAT_RATE_MS   150   /* up/down: repeat interval */

static const char *TAG = "keypad";

static QueueHandle_t s_key_queue = NULL;

typedef struct {
    gpio_num_t gpio;
    bool       stable;        /* debounced level, true = pressed */
    uint8_t    bounce_cnt;
    int64_t    press_since;   /* esp_timer_get_time() when the press was accepted */
    int64_t    last_repeat;
    bool       long_fired;
} key_state_t;

static key_state_t s_keys[KEY_ID_COUNT] = {
    [KEY_ID_DOWN] = { .gpio = KEYPAD_GPIO_DOWN },
    [KEY_ID_MID]  = { .gpio = KEYPAD_GPIO_MID  },
    [KEY_ID_UP]   = { .gpio = KEYPAD_GPIO_UP   },
};

static void keypad_fire(key_id_t id, key_action_t action)
{
    key_event_t ev = { .key = id, .action = action };
    if (xQueueSend(s_key_queue, &ev, 0) != pdTRUE) {
        ESP_LOGW(TAG, "key event queue full, dropping key=%d action=%d", id, action);
    }
}

static void keypad_scan_task(void *arg)
{
    while (1) {
        int64_t now = esp_timer_get_time();
        for (int i = 0; i < KEY_ID_COUNT; i++) {
            key_state_t *k = &s_keys[i];
            bool raw = (gpio_get_level(k->gpio) == 0);   /* low level = pressed */

            if (raw != k->stable) {
                if (++k->bounce_cnt >= KEYPAD_DEBOUNCE_TICKS) {
                    k->stable = raw;
                    k->bounce_cnt = 0;
                    if (raw) {
                        k->press_since = now;
                        k->last_repeat = now;
                        k->long_fired = false;
                        /* middle key waits for release/long threshold to tell
                         * short from long; up/down fire immediately */
                        if (i != KEY_ID_MID) {
                            keypad_fire((key_id_t)i, KEY_ACTION_PRESS);
                        }
                    } else if (i == KEY_ID_MID && !k->long_fired) {
                        keypad_fire(KEY_ID_MID, KEY_ACTION_PRESS);
                    }
                }
            } else {
                k->bounce_cnt = 0;
            }

            if (k->stable) {
                if (i == KEY_ID_MID) {
                    if (!k->long_fired &&
                        now - k->press_since >= (int64_t)KEYPAD_LONG_PRESS_MS * 1000) {
                        k->long_fired = true;
                        keypad_fire(KEY_ID_MID, KEY_ACTION_LONG);
                    }
                } else if (now - k->press_since >= (int64_t)KEYPAD_REPEAT_DELAY_MS * 1000 &&
                           now - k->last_repeat >= (int64_t)KEYPAD_REPEAT_RATE_MS * 1000) {
                    k->last_repeat = now;
                    keypad_fire((key_id_t)i, KEY_ACTION_PRESS);
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(KEYPAD_POLL_MS));
    }
}

QueueHandle_t keypad_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << KEYPAD_GPIO_DOWN) |
                        (1ULL << KEYPAD_GPIO_MID) |
                        (1ULL << KEYPAD_GPIO_UP),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,     /* internal pull-up */
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));

    s_key_queue = xQueueCreate(16, sizeof(key_event_t));
    ESP_ERROR_CHECK(s_key_queue == NULL ? ESP_ERR_NO_MEM : ESP_OK);

    xTaskCreate(keypad_scan_task, "keypad_scan", 2048, NULL, 5, NULL);
    ESP_LOGI(TAG, "keypad ready: down=IO%d mid=IO%d up=IO%d (internal pull-up)",
             KEYPAD_GPIO_DOWN, KEYPAD_GPIO_MID, KEYPAD_GPIO_UP);
    return s_key_queue;
}
