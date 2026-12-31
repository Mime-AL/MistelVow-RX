/* ESPNOW Example - Receive Only

   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/

/*
   This example shows how to receive ESPNOW data.
   This device only receives ESPNOW data from other devices.
*/
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include <assert.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/timers.h"
#include "nvs_flash.h"
#include "esp_random.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_now.h"
#include "psa/crypto.h"
#include "espnow_example.h"
#include "broadcast.h"
#include "ssd1306.h"
#include "nvs_config.h"
#include "radio_channel.h"
#include "keypad.h"
#include "settings_menu.h"

#define ESPNOW_MAXDELAY 512

static const char *TAG = "espnow_example";

static QueueHandle_t s_example_espnow_queue = NULL;

static rx_config_t s_rx_config;

/* Replay protection, RAM only (NVS wear): one last-seen counter slot per
 * Device ID. The persisted per-device epoch lives in s_rx_config.epoch[] /
 * NVS (config_set_epoch); counters are never written to NVS. */
static uint8_t s_last_counter[BCAST_NUM_DEVIDS];
static bool    s_counter_seen[BCAST_NUM_DEVIDS];

static uint8_t s_example_broadcast_mac[ESP_NOW_ETH_ALEN] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

uint8_t example_wifi_channel(void)
{
    return radio_channel_snap(s_rx_config.wifi_band, s_rx_config.wifi_channel);
}

/* WiFi should start before using ESPNOW */
static void example_wifi_init(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK( esp_wifi_init(&cfg) );
    ESP_ERROR_CHECK( esp_wifi_set_storage(WIFI_STORAGE_RAM) );
    ESP_ERROR_CHECK( esp_wifi_set_mode(ESPNOW_WIFI_MODE) );
    ESP_ERROR_CHECK( esp_wifi_start());
    ESP_ERROR_CHECK( esp_wifi_set_channel(example_wifi_channel(), WIFI_SECOND_CHAN_NONE));

#if CONFIG_ESPNOW_ENABLE_LONG_RANGE
    ESP_ERROR_CHECK( esp_wifi_set_protocol(ESPNOW_WIFI_IF, WIFI_PROTOCOL_11B|WIFI_PROTOCOL_11G|WIFI_PROTOCOL_11N|WIFI_PROTOCOL_LR) );
#endif
}

/* ESPNOW receiving callback function is called in WiFi task.
 * Users should not do lengthy operations from this task. Instead, post
 * necessary data to a queue and handle it from a lower priority task. */
static void example_espnow_recv_cb(const esp_now_recv_info_t *recv_info, const uint8_t *data, int len)
{
    example_espnow_event_t evt;
    example_espnow_event_recv_cb_t *recv_cb = &evt.info.recv_cb;
    uint8_t * mac_addr = recv_info->src_addr;
    uint8_t * des_addr = recv_info->des_addr;

    if (mac_addr == NULL || data == NULL || len <= 0) {
        ESP_LOGE(TAG, "Receive cb arg error");
        return;
    }

    if (IS_BROADCAST_ADDR(des_addr)) {
        /* If added a peer with encryption before, the receive packets may be
         * encrypted as peer-to-peer message or unencrypted over the broadcast channel.
         * Users can check the destination address to distinguish it.
         */
        ESP_LOGD(TAG, "Receive broadcast ESPNOW data");
    } else {
        ESP_LOGD(TAG, "Receive unicast ESPNOW data");
    }

    evt.id = EXAMPLE_ESPNOW_RECV_CB;
    memcpy(recv_cb->mac_addr, mac_addr, ESP_NOW_ETH_ALEN);
    recv_cb->data = malloc(len);
    if (recv_cb->data == NULL) {
        ESP_LOGE(TAG, "Malloc receive data fail");
        return;
    }
    memcpy(recv_cb->data, data, len);
    recv_cb->data_len = len;
    if (xQueueSend(s_example_espnow_queue, &evt, ESPNOW_MAXDELAY) != pdTRUE) {
        ESP_LOGW(TAG, "Send receive queue fail");
        free(recv_cb->data);
    }
}

/* Replay check for one authenticated broadcast frame.
 * A frame is fresh when its epoch differs from the persisted one for its
 * Device ID (new epoch: persist it and restart the counter), or when its
 * counter is strictly newer than the last seen one in the same epoch
 * (8-bit wrap-aware signed delta). Returns true for fresh frames. */
static bool handle_bcast_frame(const bcast_frame_t *f)
{
    uint8_t devid = f->devid;   /* 4 bit on the wire, always < BCAST_NUM_DEVIDS */
    uint16_t stored = s_rx_config.epoch[devid] & BCAST_EPOCH_MASK;

    if (stored != f->epoch) {
        /* New epoch from this device: persist to NVS and reset its counter. */
        esp_err_t err = config_set_epoch(devid, f->epoch);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "persist epoch failed for devid=%u: %s", devid, esp_err_to_name(err));
        }
        s_rx_config.epoch[devid] = f->epoch;
        s_last_counter[devid] = f->counter;
        s_counter_seen[devid] = true;
        ESP_LOGI(TAG, "new epoch %u for devid=%u (persisted)", f->epoch, devid);
        return true;
    }
    if (!s_counter_seen[devid]) {
        /* First frame after boot in a known epoch: adopt its counter. */
        s_last_counter[devid] = f->counter;
        s_counter_seen[devid] = true;
        return true;
    }
    if ((int8_t)(f->counter - s_last_counter[devid]) > 0) {
        s_last_counter[devid] = f->counter;
        return true;
    }
    return false;   /* replayed or out-of-order counter in the same epoch */
}

static void example_espnow_task(void *pvParameter)
{
    example_espnow_event_t evt;

    while (xQueueReceive(s_example_espnow_queue, &evt, portMAX_DELAY) == pdTRUE) {
        switch (evt.id) {
            case EXAMPLE_ESPNOW_RECV_CB:
            {
                example_espnow_event_recv_cb_t *recv_cb = &evt.info.recv_cb;
                bcast_frame_t frame;

                /* Plaintext broadcast RX: no peer needed, receiving works
                 * without any peer list entry. Decode per BroadcastProtocol:
                 * payload + truncated HMAC-SHA256, keyed by the NVS PSK. */
                if (bcast_parse_frame(recv_cb->data, recv_cb->data_len,
                                      (const uint8_t *)s_rx_config.hmac_psk, &frame) != 0) {
                    ESP_LOGW(TAG, "Bad frame (len=%d) from "MACSTR, recv_cb->data_len, MAC2STR(recv_cb->mac_addr));
                    free(recv_cb->data);
                    break;
                }

                if (!handle_bcast_frame(&frame)) {
                    ESP_LOGW(TAG, "Replay dropped: devid=%u epoch=%u counter=%u from "MACSTR,
                             frame.devid, frame.epoch, frame.counter, MAC2STR(recv_cb->mac_addr));
                    free(recv_cb->data);
                    break;
                }

                int g = s_rx_config.proto_channel;   /* Group A-E = CH A-E, 0-4 */
                if (g >= BCAST_NUM_CHANNELS) {
                    g = 0;
                }
                ESP_LOGI(TAG, "BCAST dev=%u ep=%u cnt=%u gro=%u flash=%u ch=%d%d%d%d%d grp=%c:%s from "MACSTR,
                         frame.devid, frame.epoch, frame.counter, frame.gro, frame.flash,
                         frame.ch_onoff[0], frame.ch_onoff[1], frame.ch_onoff[2],
                         frame.ch_onoff[3], frame.ch_onoff[4],
                         'A' + g, frame.ch_onoff[g] ? "ON" : "off", MAC2STR(recv_cb->mac_addr));
                if (frame.gro && frame.ch_onoff[g]) {
                    ESP_LOGI(TAG, "  grp %c power: coarse=%u fine=%u lamp=%u",
                             'A' + g, frame.ch[g].coarse, frame.ch[g].fine, frame.ch[g].lamp);
                }
                free(recv_cb->data);
                break;
            }
            default:
                ESP_LOGE(TAG, "Callback type error: %d", evt.id);
                break;
        }
    }
}

esp_err_t example_espnow_start(void)
{
    if (s_example_espnow_queue == NULL) {
        s_example_espnow_queue = xQueueCreate(ESPNOW_QUEUE_SIZE, sizeof(example_espnow_event_t));
        if (s_example_espnow_queue == NULL) {
            ESP_LOGE(TAG, "Create queue fail");
            return ESP_FAIL;
        }
        /* 4K stack: the task verifies HMAC-SHA256 (PSA) and writes NVS epochs */
        xTaskCreate(example_espnow_task, "example_espnow_task", 4096, NULL, 4, NULL);
    }

    /* Initialize ESPNOW and register receiving callback function. */
    ESP_ERROR_CHECK( esp_now_init() );
    ESP_ERROR_CHECK( esp_now_register_recv_cb(example_espnow_recv_cb) );
#if CONFIG_ESPNOW_ENABLE_POWER_SAVE
    ESP_ERROR_CHECK( esp_now_set_wake_window(CONFIG_ESPNOW_WAKE_WINDOW) );
    ESP_ERROR_CHECK( esp_wifi_connectionless_module_set_wake_interval(CONFIG_ESPNOW_WAKE_INTERVAL) );
#endif

    /* Add the broadcast address as a peer so we can pin its PHY rate.
     * Plaintext RX needs no LMK/encryption; channel 0 = follow the
     * interface channel (updated in example_espnow_apply_channel). */
    esp_now_peer_info_t bcast_peer = {
        .peer_addr = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF },
        .lmk = { 0 },
        .channel = 0,
        .ifidx = ESPNOW_WIFI_IF,
        .encrypt = false,
        .priv = NULL,
    };
    ESP_ERROR_CHECK( esp_now_add_peer(&bcast_peer) );

    /* HT20 MCS3 with long guard interval (800 ns): 26 Mbps @ 2.4G,
     * 54 Mbps @ 5G. Matches the TX side so both ends use the same PHY
     * rate for broadcast frames. */
    esp_now_rate_config_t rate_cfg = {
        .phymode = WIFI_PHY_MODE_HT20,
        .rate = WIFI_PHY_RATE_MCS3_LGI,
        .ersu = false,
        .dcm = false,
    };
    ESP_ERROR_CHECK( esp_now_set_peer_rate_config(bcast_peer.peer_addr, &rate_cfg) );
    ESP_LOGI(TAG, "ESP-NOW broadcast peer rate set: HT20 MCS3 LGI");

    return ESP_OK;
}

void example_espnow_stop(void)
{
    /* Keep queue and recv task alive so start() can be called again after
     * the PSK config AP releases the WiFi interface. Remove the broadcast
     * peer first so a later start() can re-add it cleanly. */
    esp_now_del_peer(s_example_broadcast_mac);
    esp_now_deinit();
}

esp_err_t example_espnow_apply_channel(uint8_t channel)
{
    /* Plaintext broadcast RX: switch the radio channel, then re-apply the
     * broadcast peer's channel + MCS3 LGI rate so the peer follows the
     * new channel and keeps the pinned PHY rate. */
    esp_err_t ret = esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "set channel %u failed: %s", channel, esp_err_to_name(ret));
        return ret;
    }

    esp_now_peer_info_t bcast_peer = {
        .peer_addr = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF },
        .lmk = { 0 },
        .channel = channel,
        .ifidx = ESPNOW_WIFI_IF,
        .encrypt = false,
        .priv = NULL,
    };
    esp_err_t err = esp_now_mod_peer(&bcast_peer);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "mod broadcast peer channel failed: %s", esp_err_to_name(err));
    }

    esp_now_rate_config_t rate_cfg = {
        .phymode = WIFI_PHY_MODE_HT20,
        .rate = WIFI_PHY_RATE_MCS3_LGI,
        .ersu = false,
        .dcm = false,
    };
    err = esp_now_set_peer_rate_config(bcast_peer.peer_addr, &rate_cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "re-apply MCS3 LGI rate failed: %s", esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "ESP-NOW now on channel %u (HT20 MCS3 LGI)", channel);
    return ESP_OK;
}

void app_main(void)
{
    // Initialize NVS
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK( nvs_flash_erase() );
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK( ret );

    /* PSA Crypto is required for HMAC-SHA256 verification of broadcast frames */
    ESP_ERROR_CHECK( psa_crypto_init() );

    /* Load persisted config from NVS (write-back happens in protocol code). */
    ESP_ERROR_CHECK( config_load(&s_rx_config) );

    /* OLED: SSD1306 128x32 on I2C (SDA=IO8, SCL=IO9) */
    ESP_ERROR_CHECK( oled_init() );
    oled_write_line(0, "MSTVW-RX");
    oled_write_line(1, "READY");

    example_wifi_init();
    example_espnow_start();

    /* Three buttons on IO1/IO2/IO3 drive the settings menu on the OLED. */
    settings_menu_start(&s_rx_config, keypad_init());
}
