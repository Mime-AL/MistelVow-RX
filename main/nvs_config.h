#ifndef NVS_CONFIG_H
#define NVS_CONFIG_H

#include <stdint.h>
#include "esp_err.h"

#define CONFIG_NVS_NAMESPACE   "mistelvow"

#define RX_PSK_LEN             20        /* base62 chars */
#define RX_PSK_BUF_LEN         (RX_PSK_LEN + 1)
#define RX_EPOCH_COUNT         16        /* epoch_0 .. epoch_15 */
#define RX_EPOCH_MASK          0x3FFF    /* 14-bit epoch value */

#define RX_BAND_2G4            0
#define RX_BAND_5G             1

#define RX_PROTOCOL_G1         0
#define RX_PROTOCOL_G2         1

#define RX_TIMEOUT_MIN_MAX     10        /* menu range: 0=OFF, 1..10 minutes */

/* RX configuration. Everything is persisted in NVS except pwr_coarse /
 * pwr_fine, which live in RAM only. */
typedef struct {
    uint8_t  wifi_band;                 /* RX_BAND_2G4 / RX_BAND_5G */
    uint8_t  wifi_channel;              /* ESP-NOW channel */
    uint8_t  proto_channel;             /* protocol channel, 1 byte */
    uint8_t  protocol;                  /* output protocol: RX_PROTOCOL_G1/G2 */
    uint8_t  pwr_coarse;                /* coarse TX power, RAM only, not persisted */
    uint8_t  pwr_fine;                  /* fine TX power, RAM only, not persisted */
    uint8_t  sleep_timeout_min;        /* screen sleep timeout in minutes, 0 = never */
    char     hmac_psk[RX_PSK_BUF_LEN];  /* 20 base62 chars + NUL */
    uint16_t epoch[RX_EPOCH_COUNT];     /* 14-bit epochs, epoch_0..epoch_15 */
} rx_config_t;

/* Load config from NVS; missing keys fall back to defaults. */
esp_err_t config_load(rx_config_t *cfg);

/* Save config to NVS (pwr_coarse/pwr_fine are skipped, RAM only).
 * Called by the menu / web config when settings change. */
esp_err_t config_save(const rx_config_t *cfg);

/* Read/write a single epoch slot (idx 0..15, value masked to 14 bits). */
esp_err_t config_set_epoch(uint8_t idx, uint16_t epoch);
esp_err_t config_get_epoch(uint8_t idx, uint16_t *epoch);

#endif
