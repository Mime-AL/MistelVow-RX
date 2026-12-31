#ifndef KEYPAD_H
#define KEYPAD_H

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

/* Three tactile switches on IO1/IO2/IO3, read with the internal pull-ups
 * (pressed = low level). IO1 = down key, IO2 = middle key, IO3 = up key. */
#define KEYPAD_GPIO_DOWN   1
#define KEYPAD_GPIO_MID    2
#define KEYPAD_GPIO_UP     3

typedef enum {
    KEY_ID_DOWN = 0,
    KEY_ID_MID,
    KEY_ID_UP,
    KEY_ID_COUNT
} key_id_t;

typedef enum {
    KEY_ACTION_PRESS = 0,   /* debounced press; up/down also auto-repeat while held */
    KEY_ACTION_LONG,        /* middle key held past the long-press threshold */
} key_action_t;

typedef struct {
    key_id_t     key;
    key_action_t action;
} key_event_t;

/* Configure the three GPIOs (input, internal pull-up) and start the scan
 * task. Returns the queue that receives key_event_t items. */
QueueHandle_t keypad_init(void);

#endif
