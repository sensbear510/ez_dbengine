#define EZ_ENGINE_EXPORTS 
#include "ez_engine_io.h"
#include <stdio.h>
#include <string.h>
#include <malloc.h>

/* [1] 物理變數定義：統一使用 vu32 [cite: 2026-03-20] */
static EZ_IO_SLOT* g_io_ring    = NULL; 
static vu32        g_pending_io = 0; // 統一使用您的 vu32 定義

#if defined(__linux__)
    #include <liburing.h>
    struct io_uring g_ring;
#elif defined(__APPLE__)
    #include <sys/event.h>
    #include <aio.h>
    #include <libkern/OSAtomic.h>
    int g_kq_fd = -1;
#endif

/* [2] Windows 專屬：核心 Callback 實體 [cite: 2026-02-26] */
#if defined(_WIN32)
void CALLBACK ez_win_io_callback(DWORD err, DWORD bytes, LPOVERLAPPED pol) {
    // 透過 hEvent 物理回推 Slot 索引 [cite: 2026-03-20]
    u32 slot_idx = (u32)(uintptr_t)pol->hEvent;
    EZ_IO_SLOT* slot = &g_io_ring[slot_idx];
    
    slot->m_u_io_ctx.m_st_ctx.m_s32_sys_err = (s32)err;
    
    if (err == 0 && bytes == slot->m_u32_length) {
        EZ_ATOMIC_SET(&slot->m_vu32_status, EZ_IO_SUCCESS); // 撥燈：成功 [cite: 2026-03-20]
    } else {
        EZ_ATOMIC_SET(&slot->m_vu32_status, EZ_IO_ERROR);   // 撥燈：錯誤 [cite: 2026-03-20]
    }

    // [核心] Windows 原子減一：使用轉接頭對接 vu32 [cite: 2026-03-24]
    InterlockedDecrement((volatile long*)&g_pending_io); 
}
#endif

/* [3] 初始化：4KB 對齊地基 [cite: 2026-03-20] */
EZ_API s32 ez_io_init() {
    if (g_io_ring != NULL) return EZ_SUCCESS;

#if defined(_WIN32)
    g_io_ring = (EZ_IO_SLOT*)_aligned_malloc(sizeof(EZ_IO_SLOT) * 64, 4096);
#else
    if (posix_memalign((void**)&g_io_ring, 4096, sizeof(EZ_IO_SLOT) * 64) != 0) return EZ_ERR_MALLOC;
#endif
    if (!g_io_ring) return EZ_ERR_MALLOC;

    memset(g_io_ring, 0, sizeof(EZ_IO_SLOT) * 64);

#if defined(__linux__)
    if (io_uring_queue_init(64, &g_ring, 0) != 0) return EZ_ERR_IO_INIT;
#elif defined(__APPLE__)
    g_kq_fd = kqueue();
    if (g_kq_fd == -1) return EZ_ERR_IO_INIT;
#endif
    return EZ_SUCCESS;
}

/* [4] 噴射投遞：細分平台版本 [cite: 2026-02-26, 2026-03-20] */
EZ_API s32 ez_io_submit_write(u32 slot_idx) {
    EZ_IO_SLOT* slot = &g_io_ring[slot_idx];
    EZ_ATOMIC_SET(&slot->m_vu32_status, EZ_IO_PENDING);

#if defined(_WIN32)
    OVERLAPPED* pov = &slot->m_u_io_ctx.m_ov;
    memset(pov, 0, sizeof(OVERLAPPED));
    pov->Offset = (u32)(slot->m_u64_offset & 0xFFFFFFFF);
    pov->OffsetHigh = (u32)(slot->m_u64_offset >> 32);
    pov->hEvent = (HANDLE)(uintptr_t)slot_idx;

    if (WriteFileEx((HANDLE)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, pov, (LPOVERLAPPED_COMPLETION_ROUTINE)ez_win_io_callback)) {
        InterlockedIncrement((volatile long*)&g_pending_io); 
        return EZ_SUCCESS;
    }

#elif defined(__linux__)
    struct io_uring_sqe *sqe = io_uring_get_sqe(&g_ring);
    if (!sqe) return EZ_ERR_IO_SUBMIT;
    io_uring_prep_write(sqe, (int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, slot->m_u64_offset);
    io_uring_sqe_set_data64(sqe, (u64)slot_idx);
    if (io_uring_submit(&g_ring) >= 0) {
        __sync_fetch_and_add(&g_pending_io, 1);
        return EZ_SUCCESS;
    }

#elif defined(__APPLE__)
    struct aiocb* pab = &slot->m_u_io_ctx.m_aio;
    memset(pab, 0, sizeof(struct aiocb));
    pab->aio_fildes = (int)(intptr_t)slot->m_pfd_h;
    pab->aio_buf = slot->m_pbuffer;
    pab->aio_nbytes = slot->m_u32_length;
    pab->aio_offset = slot->m_u64_offset;
    pab->aio_sigevent.sigev_notify = SIGEV_KEVENT;
    pab->aio_sigevent.sigev_notify_kqueue = g_kq_fd;
    pab->aio_sigevent.sigev_value.sival_ptr = (void*)(uintptr_t)slot_idx;
    if (aio_write(pab) == 0) {
        OSAtomicIncrement32((volatile int32_t*)&g_pending_io);
        return EZ_SUCCESS;
    }
#endif
    EZ_ATOMIC_SET(&slot->m_vu32_status, EZ_IO_ERROR);
    return EZ_ERR_IO_SUBMIT;
}

/* [5] 收割輪詢：跨平台物理同步 [cite: 2026-03-24] */
EZ_API ez_void ez_io_poll() {
    // 髒標記檢查：若無 Pending IO 則直接返回，節省算力 [cite: 2026-03-20]
    if (EZ_ATOMIC_GET(&g_pending_io) == 0) return;

#if defined(_WIN32)
    // Windows 特性：進入可警醒狀態以執行 ez_win_io_callback [cite: 2026-02-26]
    SleepEx(0, TRUE); 

#elif defined(__linux__)
    // Ubuntu 特性：批量收割 CQE 以提升噴射效率 [cite: 2026-02-26]
    struct io_uring_cqe *cqe;
    unsigned head;
    u32 count = 0; // 物理計數：追蹤本次收割數量
    
    io_uring_for_each_cqe(&g_ring, head, cqe) {
        u32 idx = (u32)io_uring_cqe_get_data64(cqe);
        EZ_IO_SLOT* slot = &g_io_ring[idx];
        
        // 將核心結果回填至 Slot [cite: 2026-03-20]
        slot->m_u_io_ctx.m_st_ctx.m_s32_sys_err = cqe->res < 0 ? -cqe->res : 0;
        EZ_ATOMIC_SET(&slot->m_vu32_status, cqe->res >= 0 ? EZ_IO_SUCCESS : EZ_IO_ERROR);
        
        // Linux 原子減一 [cite: 2026-03-24]
        __sync_fetch_and_sub(&g_pending_io, 1);
        count++;
    }
    // 精確進位：告訴核心我們處理了多少個 CQE [cite: 2026-02-26]
    if (count > 0) io_uring_cq_advance(&g_ring, count);

#elif defined(__APPLE__)
    // Apple 特性：kqueue 必須配合 aio_return 釋放內核資源 [cite: 2026-02-26]
    struct kevent ev;
    struct timespec ts = {0, 0}; // 非阻塞輪詢
    
    if (kevent(g_kq_fd, NULL, 0, &ev, 1, &ts) > 0) {
        u32 idx = (u32)(uintptr_t)ev.udata;
        EZ_IO_SLOT* slot = &g_io_ring[idx];
        
        // 關鍵修正：補回 Apple 核心資源回收，否則會洩漏 [cite: 2026-02-26]
        aio_return(&slot->m_u_io_ctx.m_aio); 
        
        EZ_ATOMIC_SET(&slot->m_vu32_status, EZ_IO_SUCCESS);
        
        // Apple 原子減一 [cite: 2026-03-24]
        OSAtomicDecrement32((volatile int32_t*)&g_pending_io);
    }
#endif
}

// 釋放地基 [cite: 2026-03-20]
EZ_API s32 ez_io_shutdown() {
    if (!g_io_ring) return EZ_SUCCESS;
#if defined(_WIN32)
    _aligned_free(g_io_ring);
#else
    free(g_io_ring);
#endif
    g_io_ring = NULL;
    return EZ_SUCCESS;
}

EZ_API EZ_IO_SLOT* ez_io_get_ring() { return g_io_ring; }