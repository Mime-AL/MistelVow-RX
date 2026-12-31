#include "broadcast.h"
#include "psa/crypto.h"
#include <string.h>

/* HMAC-SHA256 via PSA Crypto (mbedTLS 3.6 / tf-psa-crypto has no public
 * mbedtls/sha256.h; PSA is the supported API in ESP-IDF 6.x).
 * Requires psa_crypto_init() to have been called (done in app_main). */

/* Extract num_bits of buf starting at bit_offset, MSB-first within each byte.
 * bit_offset 0 = MSB of buf[0]. */
uint32_t bcast_get_bits(const uint8_t *buf, int bit_offset, int num_bits)
{
    uint32_t value = 0;
    for (int i = 0; i < num_bits; i++) {
        int pos = bit_offset + i;                 /* absolute bit position */
        int byte_idx = pos / 8;
        int bit_idx  = 7 - (pos % 8);             /* MSB first in byte */
        value = (value << 1) | ((buf[byte_idx] >> bit_idx) & 1);
    }
    return value;
}

/* Verify the 10-byte truncated HMAC-SHA256 tag over msg. Returns 0 on match. */
static int hmac_sha256_verify(const uint8_t *key, size_t key_len,
                              const uint8_t *msg, size_t msg_len,
                              const uint8_t tag[BCAST_HASH_LEN])
{
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_VERIFY_HASH);
    psa_set_key_algorithm(&attr, PSA_ALG_HMAC(PSA_ALG_SHA_256));

    psa_key_id_t kid = PSA_KEY_ID_NULL;
    if (psa_import_key(&attr, key, key_len, &kid) != PSA_SUCCESS) {
        return -1;
    }
    psa_status_t st = psa_mac_verify(kid, PSA_ALG_HMAC(PSA_ALG_SHA_256),
                                     msg, msg_len, tag, BCAST_HASH_LEN);
    psa_destroy_key(kid);
    return (st == PSA_SUCCESS) ? 0 : -1;
}

int bcast_parse_frame(const uint8_t *data, int len, const uint8_t psk[BCAST_PSK_LEN], bcast_frame_t *out)
{
    if (data == NULL || psk == NULL || out == NULL) {
        return -1;
    }
    if (len != BCAST_FRAME_SHORT && len != BCAST_FRAME_FULL) {
        return -1;
    }

    /* GRO bit (bit 24) decides the expected payload length. */
    uint8_t gro = (uint8_t)bcast_get_bits(data, 24, 1);
    int payload_len = gro ? BCAST_PAYLOAD_FULL : BCAST_PAYLOAD_SHORT;
    if (len != payload_len + BCAST_HASH_LEN) {
        return -1;
    }

    /* Authenticate the payload before trusting any field. */
    if (hmac_sha256_verify(psk, BCAST_PSK_LEN, data, (size_t)payload_len,
                           data + payload_len) != 0) {
        return -1;
    }

    memset(out, 0, sizeof(*out));
    out->devid   = (uint8_t)bcast_get_bits(data, 0, 4);
    out->epoch   = (uint16_t)(bcast_get_bits(data, 4, 12) & BCAST_EPOCH_MASK);
    out->counter = (uint8_t)bcast_get_bits(data, 16, 8);
    out->gro     = gro;
    for (int i = 0; i < BCAST_NUM_CHANNELS; i++) {
        out->ch_onoff[i] = (uint8_t)bcast_get_bits(data, 25 + i, 1);
    }
    out->flash = (uint8_t)bcast_get_bits(data, 30, 1);

    /* Power levels: one byte per channel at Byte5-9, [fine:2][lamp:1][coarse:5] */
    if (gro) {
        for (int i = 0; i < BCAST_NUM_CHANNELS; i++) {
            uint8_t pwr = (uint8_t)bcast_get_bits(data, 32 + i * 8, 8);
            out->ch[i].fine   = (pwr >> 6) & 0x3;
            out->ch[i].lamp   = (pwr >> 5) & 0x1;
            out->ch[i].coarse = pwr & 0x1F;
        }
    }
    return 0;
}
