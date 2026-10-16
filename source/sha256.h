#ifndef EZ_SHA256_H
#define EZ_SHA256_H

#include "ez_def.h"

/**
 * EZ_SHA256_CTX
 * Maintains the internal state, buffered data, and bit count for the SHA-256 algorithm.
 * Aligned with standard physical specifications for cryptographic hashing.
 */
typedef struct {
    u8  data[64];       /* 512-bit message block buffer */
    u32 datalen;        /* Current length of data in the buffer */
    u64 bitlen;         /* Total length of the processed message in bits */
    u32 state[8];       /* Intermediate hash values (h0 through h7) */
} EZ_SHA256_CTX;

/* --- [SHA-256 API Prototypes] --- */

/**
 * Initializes the SHA-256 context with the standard initialization vector (IV).
 */
void ez_sha256_init(EZ_SHA256_CTX *ctx);

/**
 * Processes incoming data in blocks. Updates the context state as data arrives.
 */
void ez_sha256_update(EZ_SHA256_CTX *ctx, const u8 data[], u32 len);

/**
 * Finalizes the hash calculation, applies padding, and outputs the resulting 256-bit digest.
 */
void ez_sha256_final(EZ_SHA256_CTX *ctx, u8 hash[]);

#endif