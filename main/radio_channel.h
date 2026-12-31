#ifndef RADIO_CHANNEL_H
#define RADIO_CHANNEL_H

#include <stdbool.h>
#include <stdint.h>

/* Valid frequency/channel combinations from docs/RadioChannel.md.
 * 2.4 GHz: channels 1-13. 5 GHz: 36/40/44/48/149/153/157/161/165
 * (DFS channels 52-144 are deliberately excluded to avoid radar
 * detection pauses). band is RX_BAND_2G4 or RX_BAND_5G. */

bool     radio_channel_valid(uint8_t band, uint8_t channel);
uint8_t  radio_channel_count(uint8_t band);
uint8_t  radio_channel_at(uint8_t band, uint8_t idx);
/* Return channel unchanged if valid for band, otherwise the first
 * valid channel of that band. */
uint8_t  radio_channel_snap(uint8_t band, uint8_t channel);

#endif
