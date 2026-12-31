#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_http_server.h"
#include "psk_ap.h"
#include "espnow_example.h"

static const char *TAG = "psk_ap";

static httpd_handle_t s_server = NULL;
static rx_config_t   *s_cfg = NULL;

static const char BASE62[] =
    "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

static bool is_base62(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/* Four input boxes of 5 chars each (4 x 5 = 20) so the PSK is easy to
 * check against the screen/label; JS moves focus to the next box. */
static const char s_form_html[] =
    "<!DOCTYPE html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>MistelVow-RX PSK</title></head><body>"
    "<h3>MistelVow-RX PSK</h3>"
    "<form method='POST' action='/psk'>"
    "PSK (20 base62 chars, 4 groups of 5):<br>"
    "<input type='text' name='psk0' maxlength='5' size='6' "
    "pattern='[0-9A-Za-z]{5}' required>"
    "<input type='text' name='psk1' maxlength='5' size='6' "
    "pattern='[0-9A-Za-z]{5}' required>"
    "<input type='text' name='psk2' maxlength='5' size='6' "
    "pattern='[0-9A-Za-z]{5}' required>"
    "<input type='text' name='psk3' maxlength='5' size='6' "
    "pattern='[0-9A-Za-z]{5}' required><br>"
    "<input type='submit' value='Save'>"
    "</form>"
    "<script>"
    "var b=document.querySelectorAll(\"input[name^='psk']\");"
    "for(var i=0;i<b.length;i++){(function(el,n){el.addEventListener('input',"
    "function(){if(el.value.length===5&&b[n+1])b[n+1].focus();});})(b[i],i);}"
    "</script></body></html>";

static esp_err_t index_get_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, s_form_html, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

/* Extract one field value from an application/x-www-form-urlencoded body.
 * base62 needs no URL decoding. Returns false if the field is absent. */
static bool form_field(const char *body, const char *name, char *out, size_t out_size)
{
    size_t nlen = strlen(name);
    const char *p = body;
    while (p != NULL && *p != '\0') {
        const char *amp = strchr(p, '&');
        size_t seg_len = (amp != NULL) ? (size_t)(amp - p) : strlen(p);
        if (seg_len > nlen && strncmp(p, name, nlen) == 0 && p[nlen] == '=') {
            size_t vlen = seg_len - nlen - 1;
            if (vlen >= out_size) {
                return false;
            }
            memcpy(out, p + nlen + 1, vlen);
            out[vlen] = '\0';
            return true;
        }
        p = (amp != NULL) ? amp + 1 : NULL;
    }
    return false;
}

static esp_err_t psk_post_handler(httpd_req_t *req)
{
    /* body is application/x-www-form-urlencoded. The form posts four
     * fields psk0..psk3 of 5 base62 chars each; a single psk= field with
     * 20 chars is also accepted. */
    char buf[96];
    if (req->content_len == 0 || req->content_len >= sizeof(buf)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad content length");
        return ESP_FAIL;
    }
    int n = httpd_req_recv(req, buf, req->content_len);
    if (n <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "recv failed");
        return ESP_FAIL;
    }
    buf[n] = '\0';

    char psk[RX_PSK_BUF_LEN];
    if (form_field(buf, "psk", psk, sizeof(psk))) {
        /* legacy single field: must be exactly RX_PSK_LEN chars */
        if (strlen(psk) != RX_PSK_LEN) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                                "psk must be exactly 20 base62 chars");
            return ESP_FAIL;
        }
    } else {
        /* four groups of 5 chars: psk0..psk3 */
        for (int g = 0; g < 4; g++) {
            char name[8], seg[8];
            snprintf(name, sizeof(name), "psk%d", g);
            if (!form_field(buf, name, seg, sizeof(seg)) || strlen(seg) != 5) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                                    "each psk group must be exactly 5 base62 chars");
                return ESP_FAIL;
            }
            memcpy(psk + g * 5, seg, 5);
        }
        psk[RX_PSK_LEN] = '\0';
    }

    for (int i = 0; i < RX_PSK_LEN; i++) {
        if (!is_base62(psk[i])) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "psk must be base62");
            return ESP_FAIL;
        }
    }

    strcpy(s_cfg->hmac_psk, psk);
    esp_err_t ret = config_save(s_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "config_save failed: %s", esp_err_to_name(ret));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "nvs save failed");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "psk updated over web");

    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req,
        "<!DOCTYPE html><html><body><h3>PSK saved.</h3>"
        "<p>Close this page, then long-press the middle key on the device "
        "to return to normal mode.</p></body></html>",
        HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

esp_err_t psk_ap_start(rx_config_t *cfg, uint8_t channel,
                       char out_password[PSK_AP_PW_LEN + 1])
{
    if (cfg == NULL || out_password == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_server != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    s_cfg = cfg;

    for (int i = 0; i < PSK_AP_PW_LEN; i++) {
        out_password[i] = BASE62[esp_random() % 62];
    }
    out_password[PSK_AP_PW_LEN] = '\0';

    /* ESP-NOW must be down before switching the WiFi mode. */
    example_espnow_stop();

    if (esp_netif_get_handle_from_ifkey("WIFI_AP_DEF") == NULL) {
        esp_netif_create_default_wifi_ap();
    }
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));

    wifi_config_t ap_cfg = { 0 };
    memcpy(ap_cfg.ap.ssid, PSK_AP_SSID, strlen(PSK_AP_SSID));
    ap_cfg.ap.ssid_len = strlen(PSK_AP_SSID);
    memcpy(ap_cfg.ap.password, out_password, PSK_AP_PW_LEN);
    ap_cfg.ap.channel = channel;
    ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap_cfg.ap.max_connection = 4;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));

    httpd_config_t http_cfg = HTTPD_DEFAULT_CONFIG();
    http_cfg.server_port = 80;
    http_cfg.max_uri_handlers = 4;
    ESP_ERROR_CHECK(httpd_start(&s_server, &http_cfg));

    httpd_uri_t index_uri = {
        .uri = "/", .method = HTTP_GET, .handler = index_get_handler,
    };
    httpd_uri_t psk_uri = {
        .uri = "/psk", .method = HTTP_POST, .handler = psk_post_handler,
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(s_server, &index_uri));
    ESP_ERROR_CHECK(httpd_register_uri_handler(s_server, &psk_uri));

    ESP_LOGI(TAG, "PSK AP up: ssid=%s pw=%s ch=%u -> http://192.168.4.1/",
             PSK_AP_SSID, out_password, channel);
    return ESP_OK;
}

esp_err_t psk_ap_stop(uint8_t channel)
{
    if (s_server != NULL) {
        httpd_stop(s_server);
        s_server = NULL;
    }
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE));
    ESP_ERROR_CHECK(example_espnow_start());
    ESP_LOGI(TAG, "PSK AP down, back to STA on ch=%u", channel);
    return ESP_OK;
}
