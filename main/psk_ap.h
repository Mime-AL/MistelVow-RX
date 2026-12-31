#ifndef PSK_AP_H
#define PSK_AP_H

#include <stdint.h>
#include "esp_err.h"
#include "nvs_config.h"

/* AP used while configuring the PSK over web. The SSID is exactly 8 chars
 * so it fits one OLED line; the WPA2 password is a random 8-char base62
 * string shown on the OLED. */
#define PSK_AP_SSID      "MSTVW-RX"
#define PSK_AP_PW_LEN    8

/* Switch WiFi to AP mode (SSID PSK_AP_SSID, WPA2 password = random 8-char
 * base62 written to out_password) and start an HTTP server on port 80
 * serving a form to submit the 20-char base62 PSK (POST /psk).
 * ESP-NOW is stopped while the AP is up.
 * channel must be a valid combo from docs/RadioChannel.md. */
esp_err_t psk_ap_start(rx_config_t *cfg, uint8_t channel,
                       char out_password[PSK_AP_PW_LEN + 1]);

/* Stop the HTTP server and the AP, restore STA mode and ESP-NOW on the
 * given channel. */
esp_err_t psk_ap_stop(uint8_t channel);

#endif
