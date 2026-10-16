#include "ez_engine.h"
/**
 * Physical Alignment: Managing cross-platform C11 stdatomic support variance.
 * Implementation Strategy:
 * - MSVC: Even with C11 enabled, stdatomic.h support can be inconsistent. 
 * Falling back to stable Windows-native atomic types or intrinsics.
 * - GCC/Clang (Linux/Android/iOS): Utilizing standard C11 stdatomic.h.
 */
#if defined(_MSC_VER)
    #include <windows.h>    
#else
    #include <stdatomic.h>    
#endif

/* Using your EXACT constant name from the codebase */

#define EZ_IO_QUEUE_DEPTH    256
#define EZ_PHYSICAL_ALIGN_UNIT    512
#define EZ_PHYSICAL_UINT_MASK (EZ_PHYSICAL_ALIGN_UNIT - 1)

#ifndef IORING_WRITE_FLAGS_NONE
    #define IORING_WRITE_FLAGS_NONE 0
#endif

typedef enum {
    EZ_IO_IDLE = 0,
    EZ_IO_PENDING,
    EZ_IO_SUCCESS,
    EZ_IO_READ,
    EZ_IO_WRITE,
    EZ_IO_ERROR
} EZ_IO_STATUS;

#if defined(_MSC_VER)
    #define EZ_ALIGN64 __declspec(align(64))
#else
    #define EZ_ALIGN64 __attribute__((aligned(64)))
#endif

/**
 * EZ_IO_SLOT (64-byte Cache Line Aligned)
 * m_u32_mode: 0=Jet(IoRing/uring), 1=Event(IOCP), 2=ASYNC(pread/pwrite)
 */
EZ_PACKED_START
typedef EZ_ALIGN64 struct {
    /* --- [0-7] Core Status and Length --- */
    vu32        m_vu32_status;      /* Atomic status indicator */
    u32         m_u32_length;       /* I/O payload length */        
    u32         m_u32_op;
    u32         m_pad0;
    /* --- [8-39] Physical Context (32 Bytes) --- */
    #if defined(_WIN32)
        OVERLAPPED m_ov;            /* Windows overlapped I/O structure */
    #elif defined(__linux__)
        ez_pvoid    m_uring_data;   /* 8 Bytes: io_uring user_data or SQE pointer */
        u8          m_uring_pad[24];
    #elif defined(__APPLE__)
        u8          m_apple_pad[32];/* 32 Bytes: Apple ASYNC pread/pwrite alignment pad */
    #else
        /* WASM / Emscripten fallback: 32-byte padding to preserve 128-byte cache alignment */    
        u8          m_wasm_pad[32];
    #endif
    struct {
        /* 🌟 [8-11] Mode Branding: Identifies the driver used for this slot */
        u32     m_u32_mode;     /* 0: IORing/uring, 1: IOCP, 2: ASYNC */
        /* [36-39] Raw system error code */
        s32     m_s32_sys_err;            
    } m_st_ctx;
    /* --- [40-63] Target Resource Pointers --- */
    ez_pvoid    m_pfd_h;            /* File handle or Descriptor */
    u64         m_u64_offset;       /* Target file offset */
    ez_pvoid    m_pbuffer;          /* Data buffer pointer */    
    u8          m_pad[48];
} EZ_IO_SLOT; 
EZ_PACKED_END

ez_static_assert(sizeof(EZ_IO_SLOT) == 128, "Physical Alignment Error: Structure size shifted!");

EZ_API EZ_IO_SLOT* ez_io_get_ring();
EZ_API s32 ez_io_init(s32 forced_mode, u32 slot_count, u32 block_size);
EZ_API s32 ez_io_submit_write(u32 slot_idx);
EZ_API s32 ez_io_shutdown();
EZ_API ez_void ez_io_poll();
EZ_API EZ_STATUS _platform_read_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len);