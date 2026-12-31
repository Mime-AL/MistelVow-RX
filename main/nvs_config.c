#include <stdio.h>
#include <string.h>
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include "nvs_config.h"

static const char *TAG = "nvs_config";

#define DEFAULT_PSK "0123456789ABCDEFGHIJ"   /* 20 base62 chars */
#define DEFAULT_PWR_COARSE 7                    /* RAM-only, not persisted */
#define DEFAULT_PWR_FINE   0                    /* RAM-only, not persisted */
#define DEFAULT_TIMEOUT_MIN 5                   /* screen sleep timeout, minutes */

static bool is_base62(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static void config_defaults(rx_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->wifi_band = RX_BAND_2G4;
    cfg->wifi_channel = CONFIG_ESPNOW_CHANNEL;
    cfg->proto_channel = 0;
    cfg->protocol = RX_PROTOCOL_G1;
    cfg->pwr_coarse = DEFAULT_PWR_COARSE;
    cfg->pwr_fine = DEFAULT_PWR_FINE;
    cfg->sleep_timeout_min = DEFAULT_TIMEOUT_MIN;
    strcpy(cfg->hmac_psk, DEFAULT_PSK);
    for (int i = 0; i < RX_EPOCH_COUNT; i++) {
        cfg->epoch[i] = 0;
    }
}

esp_err_t config_load(rx_config_t *cfg)
{
    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    config_defaults(cfg);

    nvs_handle_t h;
    esp_err_t ret = nvs_open(CONFIG_NVS_NAMESPACE, NVS_READWRITE, &h);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "nvs_open failed (%s), using defaults", esp_err_to_name(ret));
        return ESP_OK; /* first boot: no namespace yet, defaults are fine */
    }

    nvs_get_u8(h, "band", &cfg->wifi_band);
    nvs_get_u8(h, "chan", &cfg->wifi_channel);
    nvs_get_u8(h, "pch", &cfg->proto_channel);
    nvs_get_u8(h, "prt", &cfg->protocol);
    if (cfg->protocol > RX_PROTOCOL_G2) {
        cfg->protocol = RX_PROTOCOL_G1;
    }
    nvs_get_u8(h, "tmo", &cfg->sleep_timeout_min);
    if (cfg->sleep_timeout_min > RX_TIMEOUT_MIN_MAX) {
        cfg->sleep_timeout_min = DEFAULT_TIMEOUT_MIN;
    }
    /* pwc/pwf are intentionally not loaded: they are RAM-only settings. */

    size_t len = sizeof(cfg->hmac_psk);
    if (nvs_get_str(h, "psk", cfg->hmac_psk, &len) == ESP_OK) {
        if (len != RX_PSK_BUF_LEN) {
            ESP_LOGW(TAG, "psk bad length %d, reset to default", (int)len);
            strcpy(cfg->hmac_psk, DEFAULT_PSK);
        } else {
            for (int i = 0; i < RX_PSK_LEN; i++) {
                if (!is_base62(cfg->hmac_psk[i])) {
                    ESP_LOGW(TAG, "psk bad char at %d, reset to default", i);
                    strcpy(cfg->hmac_psk, DEFAULT_PSK);
                    break;
                }
            }
        }
    }

    for (int i = 0; i < RX_EPOCH_COUNT; i++) {
        char key[8];
        snprintf(key, sizeof(key), "ep%u", i);
        uint16_t v = 0;
        if (nvs_get_u16(h, key, &v) == ESP_OK) {
            cfg->epoch[i] = v & RX_EPOCH_MASK;
        }
    }

    nvs_close(h);
    ESP_LOGI(TAG, "config loaded: band=%u chan=%u pch=%u prt=%u pwr=%u/%u psk=%.20s ep0=%u",
             cfg->wifi_band, cfg->wifi_channel, cfg->proto_channel, cfg->protocol,
             cfg->pwr_coarse, cfg->pwr_fine, cfg->hmac_psk, cfg->epoch[0]);
    return ESP_OK;
}

esp_err_t config_save(const rx_config_t *cfg)
{
    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    esp_err_t ret = nvs_open(CONFIG_NVS_NAMESPACE, NVS_READWRITE, &h);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(ret));
        return ret;
    }
    nvs_set_u8(h, "band", cfg->wifi_band);
    nvs_set_u8(h, "chan", cfg->wifi_channel);
    nvs_set_u8(h, "pch", cfg->proto_channel);
    nvs_set_u8(h, "prt", cfg->protocol);
    nvs_set_u8(h, "tmo", cfg->sleep_timeout_min);
    /* pwc/pwf are intentionally not saved: they are RAM-only settings. */
    nvs_set_str(h, "psk", cfg->hmac_psk);
    for (int i = 0; i < RX_EPOCH_COUNT; i++) {
        char key[8];
        snprintf(key, sizeof(key), "ep%u", i);
        nvs_set_u16(h, key, cfg->epoch[i] & RX_EPOCH_MASK);
    }
    ret = nvs_commit(h);
    nvs_close(h);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "nvs_commit failed: %s", esp_err_to_name(ret));
    }
    return ret;
}

esp_err_t config_set_epoch(uint8_t idx, uint16_t epoch)
{
    if (idx >= RX_EPOCH_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    char key[8];
    snprintf(key, sizeof(key), "ep%u", idx);
    nvs_handle_t h;
    esp_err_t ret = nvs_open(CONFIG_NVS_NAMESPACE, NVS_READWRITE, &h);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = nvs_set_u16(h, key, epoch & RX_EPOCH_MASK);
    if (ret == ESP_OK) {
        ret = nvs_commit(h);
    }
    nvs_close(h);
    return ret;
}

esp_err_t config_get_epoch(uint8_t idx, uint16_t *epoch)
{
    if (idx >= RX_EPOCH_COUNT || epoch == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    char key[8];
    snprintf(key, sizeof(key), "ep%u", idx);
    nvs_handle_t h;
    esp_err_t ret = nvs_open(CONFIG_NVS_NAMESPACE, NVS_READONLY, &h);
    if (ret != ESP_OK) {
        return ret;
    }
    uint16_t v = 0;
    ret = nvs_get_u16(h, key, &v);
    nvs_close(h);
    if (ret == ESP_OK) {
        *epoch = v & RX_EPOCH_MASK;
    }
    return ret;
}
