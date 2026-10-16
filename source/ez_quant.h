#pragma once

#include "ez_def.h"

/* 4-bit quantization levels (0 ~ 15) */
#define EZ_QUANT_LEVELS 16

/* Calculate packed buffer byte size from vector dimension (e.g., 1024-dim -> 512 Bytes) */
#define EZ_QUANT_4BIT_PACKED_SIZE(dim) ((dim) / 2)

/**
 * Fast Walsh-Hadamard Transform (FWHT) in-place rotation
 * @param a Input/Output float array
 * @param n Vector dimension (must be a power of 2, e.g., 128, 256, 512, 1024)
 */
//void ez_fwht_f32(f32 *a, u32 n);

/**
 * Compress f32 vector into 4-bit packed buffer using RHT and Min-Max Affine Quantization
 * @param in_vec Raw float32 vector
 * @param dim Vector dimension (must be a power of 2)
 * @param out_packed Output packed byte buffer (length must be at least dim / 2)
 * @param out_min Output minimum boundary scalar (4-byte f32)
 * @param out_max Output maximum boundary scalar (4-byte f32)
 */
EZ_STATUS ez_quant_compress_f32_4bit(const f32* in_vec, u32 dim, u8* out_packed, f32* out_min, f32* out_max);

/**
 * Decompress 4-bit packed buffer back to f32 vector using inverse RHT
 * @param in_packed Input packed byte buffer (length is dim / 2)
 * @param min_val Minimum boundary scalar
 * @param max_val Maximum boundary scalar
 * @param dim Vector dimension (must be a power of 2)
 * @param out_vec Reconstructed float32 vector (length must be at least dim)
 */
EZ_STATUS ez_quant_decompress_4bit_f32(const u8* in_packed, f32 min_val, f32 max_val, u32 dim, f32* out_vec);