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

/* --- Physical Sector Alignment --- */
/* Universal 4K base for sector-aligned DMA I/O */
#define EZ_IO_SECTOR_SIZE    4096   
/* Using your EXACT constant name from the codebase */
#define EZ_IO_BLOCK_SIZE     65536

#define EZ_PHYSICAL_ALIGN_UNIT    512

typedef enum {
    EZ_IO_MODE_AUTO   = -1, 
    EZ_IO_MODE_JET    = 0,  
    EZ_IO_MODE_LEGACY = 1,  
    EZ_IO_MODE_ASYNC  = 2    
} EZ_IO_MODE;

typedef enum {
    EZ_IO_IDLE = 0,
    EZ_IO_PENDING,
    EZ_IO_SUCCESS,
    EZ_IO_ERROR
} EZ_IO_STATUS;

#if defined(_MSC_VER)
    #define EZ_ALIGN64 __declspec(align(64))
#else
    #define EZ_ALIGN64 __attribute__((aligned(64)))
#endif

/**
 * EZ_IO_SLOT (64-byte Cache Line Aligned)
 * m_u32_mode: 0=Jet(IoRing/uring), 1=Event(IOCP/epoll), 4=kqueue
 */
typedef EZ_ALIGN64 struct {
    /* --- [0-7] Core Status and Length --- */
    vu32        m_vu32_status;      /* Atomic status indicator */
    u32         m_u32_length;       /* I/O payload length */

    /* --- [8-39] Physical Context (32 Bytes) --- */
    union {
#if defined(_WIN32)
        OVERLAPPED m_ov;            /* Windows overlapped I/O structure */
#endif
        struct {
            /* 🌟 [8-11] Mode Branding: Identifies the driver used for this slot */
            u32     m_u32_mode;     /* 0: IORing/uring, 1: epoll/IOCP, 4: kqueue */
            /* [36-39] Raw system error code */
            s32     m_s32_sys_err;            
            /* [12-35] Padding to match OVERLAPPED size */
            u32     m_pad_inner[6];            
        } m_st_ctx;
    } m_u_io_ctx;

    /* --- [40-63] Target Resource Pointers --- */
    ez_pvoid    m_pfd_h;            /* File handle or Descriptor */
    u64         m_u64_offset;       /* Target file offset */
    ez_pvoid    m_pbuffer;          /* Data buffer pointer */

} EZ_IO_SLOT; 

ez_static_assert(sizeof(EZ_IO_SLOT) == 64, "Physical Alignment Error: Structure size shifted!");

EZ_API EZ_IO_SLOT* ez_io_get_ring();
EZ_API s32 ez_io_init(s32 forced_mode);
EZ_API s32 ez_io_submit_write(u32 slot_idx);
EZ_API s32 ez_io_shutdown();
EZ_API ez_void ez_io_poll();
EZ_API EZ_STATUS io_safe_read(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size);