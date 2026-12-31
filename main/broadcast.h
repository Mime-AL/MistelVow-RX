#ifndef BROADCAST_H
#define BROADCAST_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Protocol constants — mirror of the TX side (MistelVow-TX/main/broadcast.h)
 * and docs/BroadcastProtocol.xlsx. Bit layout is MSB-first within each byte:
 *   bit  0- 3 : Device ID (4 bit)
 *   bit  4-15 : Epoch, low 12 bits
 *   bit 16-23 : Counter (8 bit)
 *   bit 24    : GRO (1 = power levels present, 9-byte payload; 0 = 4-byte payload)
 *   bit 25-29 : CH A-E on/off (1 = on)
 *   bit 30    : flash (0 = trigger flash, 1 = no flash / config transfer only)
 *   bit 31    : 0 (always)
 *   bit 32-71 : Byte5-9, one byte per channel [fine:2][lamp:1][coarse:5] (GRO=1 only)
 *   then     : HMAC-SHA256(payload) truncated to 10 bytes
 */
#define BCAST_HASH_LEN          10      /* HMAC-SHA256 truncated to 10 bytes */
#define BCAST_PAYLOAD_FULL      9       /* full payload: 72 bits, Byte1-9 (GRO=1) */
#define BCAST_PAYLOAD_SHORT     4       /* short payload: 32 bits, Byte1-4 (GRO=0) */
#define BCAST_FRAME_SHORT       (BCAST_PAYLOAD_SHORT + BCAST_HASH_LEN)  /* 14 bytes */
#define BCAST_FRAME_FULL        (BCAST_PAYLOAD_FULL + BCAST_HASH_LEN)   /* 19 bytes */

#define BCAST_NUM_CHANNELS      5       /* CH A-E */
#define BCAST_NUM_DEVIDS        16      /* Device ID is 4 bit on the wire */
#define BCAST_PSK_LEN           20      /* 20 base62 chars, used directly as HMAC key */
#define BCAST_EPOCH_MASK        0xFFF   /* epoch is 12 bit on the wire */

/* One decoded broadcast frame. */
typedef struct {
    uint8_t  devid;                             /* 0-15 */
    uint16_t epoch;                             /* 12 bit */
    uint8_t  counter;                           /* 8 bit */
    uint8_t  gro;                               /* 1 = ch[] power levels are valid */
    uint8_t  flash;                             /* 1 = no flash (config only), 0 = trigger flash */
    uint8_t  ch_onoff[BCAST_NUM_CHANNELS];     /* CH A-E, 1 = on */
    struct {
        uint8_t fine;                           /* high 2 bits of the per-channel byte */
        uint8_t lamp;                           /* modelling lamp, middle bit */
        uint8_t coarse;                         /* low 5 bits */
    } ch[BCAST_NUM_CHANNELS];                  /* valid only when gro == 1 */
} bcast_frame_t;

/* Extract num_bits of buf starting at bit_offset, MSB-first within each byte
 * (bit_offset 0 = MSB of buf[0]). Inverse of the TX-side bcast_put_bits. */
uint32_t bcast_get_bits(const uint8_t *buf, int bit_offset, int num_bits);

/* Parse one received broadcast frame:
 *  - len must be BCAST_FRAME_SHORT or BCAST_FRAME_FULL and match the GRO bit
 *  - HMAC-SHA256(psk, payload) truncated to 10 bytes must equal the trailing hash
 *  - on success all fields are filled into *out
 * Returns 0 on success, -1 on any failure (bad args / bad length / bad MAC).
 * Requires psa_crypto_init() to have been called. */
int bcast_parse_frame(const uint8_t *data, int len, const uint8_t psk[BCAST_PSK_LEN], bcast_frame_t *out);

#ifdef __cplusplus
}
#endif

#endif /* BROADCAST_H */
