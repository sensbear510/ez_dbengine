#include "ez_engine.h"
// 物理對齊：處理各平台對 C11 stdatomic 的支援差異
#if defined(_MSC_VER)
    // MSVC 即使開啟 C11，有時仍不喜歡 stdatomic.h
    // 我們改用更穩定的內建原子型別或直接定義
    #include <windows.h>    
    #define EZ_ATOMIC_SET(ptr, val) InterlockedExchange((pvu32)(ptr), (long)(val))
    #define EZ_ATOMIC_GET(ptr)      InterlockedExchangeAdd((pvu32)(ptr), 0)
#else
    // Linux / Android / iOS (GCC & Clang)
    #include <stdatomic.h>    
    #define EZ_ATOMIC_SET(ptr, val) atomic_store(ptr, val)
    #define EZ_ATOMIC_GET(ptr)      atomic_load(ptr)
#endif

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
typedef EZ_ALIGN64 struct {
    /* --- [0-7] 核心狀態與長度 --- */
    vu32        m_vu32_status;      // 原子狀態
    u32         m_u32_length;       // I/O 長度 (移到前面湊 8 bytes)

    /* --- [8-39] 物理置換區 (32 Bytes) --- */
    union {
#if defined(_WIN32)
        OVERLAPPED m_ov;            // Windows 專用通訊結構
#endif
        struct {
            u32     m_pad_inner[7]; // 預留 28 bytes
            s32     m_s32_sys_err;  // [36-39] 系統錯誤碼塞在這裡！
        } m_st_ctx;
    } m_u_io_ctx;

    /* --- [40-63] 核心資料指標 (24 Bytes) --- */
    ez_pvoid    m_pfd_h;            // Windows HANDLE 或 Linux fd
    u64         m_u64_offset;       // 檔案偏移量
    ez_pvoid    m_pbuffer;          // 數據緩衝區指標

} EZ_IO_SLOT; 

// 物理強制檢查：確保一個 Slot 剛好佔據一個 CPU Cache Line
ez_static_assert(sizeof(EZ_IO_SLOT) == 64, "物理對齊失敗：非精確 64-byte 邊界！");

EZ_API EZ_IO_SLOT* ez_io_get_ring();
EZ_API s32 ez_io_init();
EZ_API s32 ez_io_submit_write(u32 slot_idx);
EZ_API s32 ez_io_shutdown();
EZ_API ez_void ez_io_poll();
EZ_API EZ_STATUS io_safe_read(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size);