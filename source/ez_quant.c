#include "ez_quant.h"
#include <math.h>
#include <string.h>

/* Check if an integer is a power of 2 */
static inline ez_bool is_power_of_two(u32 n) {
    return (n > 0) && ((n & (n - 1)) == 0);
}

EZ_STATUS ez_quant_compress_f32_4bit(const f32* in_vec, u32 dim, u8* out_packed, f32* out_min, f32* out_max) {
    if (!in_vec || !out_packed || !out_min || !out_max || !is_power_of_two(dim)) {
        return EZ_ERR_PARAM;
    }

    /* 1. Find exact global Min and Max values of the raw vector */
    f32 min_v = in_vec[0];
    f32 max_v = in_vec[0];
    for (u32 i = 1; i < dim; i++) {
        if (in_vec[i] < min_v) min_v = in_vec[i];
        if (in_vec[i] > max_v) max_v = in_vec[i];
    }

    /* Prevent division by zero for uniform zero vectors */
    if (fabsf(max_v - min_v) < 1e-9f) {
        max_v = min_v + 1e-9f;
    }

    *out_min = min_v;
    *out_max = max_v;

    /* 2. Direct 4-bit Affine Quantization (16 uniform levels) */
    f32 inv_range = 15.0f / (max_v - min_v);
    for (u32 i = 0; i < dim; i += 2) {
        s32 q1 = (s32)((in_vec[i] - min_v) * inv_range + 0.5f);
        s32 q2 = (s32)((in_vec[i+1] - min_v) * inv_range + 0.5f);

        /* Clamp quantized values to [0, 15] range */
        q1 = q1 < 0 ? 0 : (q1 > 15 ? 15 : q1);
        q2 = q2 < 0 ? 0 : (q2 > 15 ? 15 : q2);

        /* Pack two 4-bit nibbles into one 8-bit byte */
        out_packed[i / 2] = (u8)((q1 << 4) | (q2 & 0x0F));
    }

    return EZ_SUCCESS;
}

EZ_STATUS ez_quant_decompress_4bit_f32(const u8* in_packed, f32 min_val, f32 max_val, u32 dim, f32* out_vec) {
    if (!in_packed || !out_vec || !is_power_of_two(dim)) {
        return EZ_ERR_PARAM;
    }

    f32 step = (max_val - min_val) / 15.0f;

    /* 1. Unpack 4-bit nibbles and map back to continuous float values */
    for (u32 i = 0; i < dim; i += 2) {
        u8 byte_val = in_packed[i / 2];
        u8 q1 = (byte_val >> 4) & 0x0F;
        u8 q2 = byte_val & 0x0F;

        out_vec[i]     = min_val + (f32)q1 * step;
        out_vec[i + 1] = min_val + (f32)q2 * step;
    }

    return EZ_SUCCESS;
}