#ifndef EZ_SHA256_H
#define EZ_SHA256_H

#include "ez_def.h"

// SHA256 演算狀態結構
typedef struct {
    u8  data[64];
    u32 datalen;
    u64 bitlen;
    u32 state[8];
} EZ_SHA256_CTX;

// 函式原型：對齊標準 SHA256 邏輯
void ez_sha256_init(EZ_SHA256_CTX *ctx);
void ez_sha256_update(EZ_SHA256_CTX *ctx, const u8 data[], u32 len);
void ez_sha256_final(EZ_SHA256_CTX *ctx, u8 hash[]);

#endif