#ifndef SETTINGS_MENU_H
#define SETTINGS_MENU_H

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "nvs_config.h"

/* Start the settings UI task. It consumes key events from the queue returned
 * by keypad_init(). cfg is the live config; edits are persisted with
 * config_save() when confirmed or when leaving the menu.
 *
 * Keys: IO1 down, IO2 middle, IO3 up (see keypad.h).
 *  - normal mode: short middle press enters the settings menu
 *  - menu: up/down move the selection, short middle enters edit (PSK starts
 *    the web config AP instead), long middle returns to normal mode
 *  - edit: up/down adjust the value, short middle saves and goes back to
 *    the menu, long middle saves and returns to normal mode
 * Menu items: BAND (2.4G/5G), CHAN (RadioChannel.md combos), GROUP (A-E =
 * protocol channel pch), PROT (output protocol G1/G2, display only for now),
 * PSK (AP + http form), TMOUT (screen sleep timeout in minutes, 0 = never). */
void settings_menu_start(rx_config_t *cfg, QueueHandle_t key_queue);

#endif
