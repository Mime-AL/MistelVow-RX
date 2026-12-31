#include "radio_channel.h"
#include "nvs_config.h"

static const uint8_t s_chan_2g4[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13 };
static const uint8_t s_chan_5g[]  = { 36, 40, 44, 48, 149, 153, 157, 161, 165 };

static const uint8_t *list_for(uint8_t band, uint8_t *count)
{
    if (band == RX_BAND_5G) {
        *count = sizeof(s_chan_5g);
        return s_chan_5g;
    }
    *count = sizeof(s_chan_2g4);
    return s_chan_2g4;
}

bool radio_channel_valid(uint8_t band, uint8_t channel)
{
    uint8_t n;
    const uint8_t *list = list_for(band, &n);
    for (uint8_t i = 0; i < n; i++) {
        if (list[i] == channel) {
            return true;
        }
    }
    return false;
}

uint8_t radio_channel_count(uint8_t band)
{
    uint8_t n;
    list_for(band, &n);
    return n;
}

uint8_t radio_channel_at(uint8_t band, uint8_t idx)
{
    uint8_t n;
    const uint8_t *list = list_for(band, &n);
    return list[idx % n];
}

uint8_t radio_channel_snap(uint8_t band, uint8_t channel)
{
    if (radio_channel_valid(band, channel)) {
        return channel;
    }
    return radio_channel_at(band, 0);
}
