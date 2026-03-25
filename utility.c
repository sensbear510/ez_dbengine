#define EZ_ENGINE_EXPORTS 
#include "ez_engine.h"

// [一般化效率 Hash：FNV-1a 32-bit]
EZ_API u32 ez_util_compute_hash(ez_pcvoid data, u32 len) {
    ez_cpchar p = (ez_cpchar)data;
    u32 hash = 2166136261U; // FNV offset basis
    
    for (u32 i = 0; i < len; i++) {
        hash ^= p[i];
        hash *= 16777619U; // FNV prime
    }
    return hash;
}