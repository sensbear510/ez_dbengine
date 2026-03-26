#define EZ_ENGINE_EXPORTS 
#include "ez_engine_io.h"
#include <stdio.h>
#include <string.h>
#include <malloc.h>

/* [1] 物理變數與叫號計數器 [cite: 5, 2026-03-25] */
static s32         g_io_final_mode = -1; 
static EZ_IO_SLOT* g_io_ring       = NULL; 
static vu32        g_pending_io    = 0;
static vu32        g_next_slot     = 0; // 核心修正：自動叫號，避免 Slot 覆蓋 [cite: 5, 2026-03-25]

#if defined(_WIN32)
    /* --- Windows 專屬：手動定義區 (防爆、防舊 SDK) [cite: 5, 2026-03-25] --- */
    typedef void* HIORING;
    #define IORING_VERSION_3 3
    typedef struct IORING_CREATE_FLAGS { u32 Required; u32 Advisory; } IORING_CREATE_FLAGS;
    typedef struct IORING_CAPABILITIES { u32 V; u32 F; u32 S; u32 C; u32 R[12]; } IORING_CAPABILITIES;
    typedef struct IORING_BUFFER_REF { void* Address; u32 Index; u32 Padding; } IORING_BUFFER_REF;
    typedef struct IORING_HANDLE_REF { void* Handle; u32 Index; u32 Padding; } IORING_HANDLE_REF;

    typedef HRESULT (WINAPI *PFN_QUERY_IORING)(IORING_CAPABILITIES*);
    typedef HRESULT (WINAPI *PFN_CREATE_IORING)(u32, IORING_CREATE_FLAGS, u32, u32, HIORING*);
    typedef HRESULT (WINAPI *PFN_BUILD_READ)(HIORING, IORING_HANDLE_REF, IORING_BUFFER_REF, u32, u64, UINT_PTR, u32);
    typedef HRESULT (WINAPI *PFN_SUBMIT_IORING)(HIORING, u32, u32, u32*);
    typedef HRESULT (WINAPI *PFN_CLOSE_IORING)(HIORING);

    static HIORING           g_hIoRing    = NULL;
    static PFN_BUILD_READ    g_pBuildRead = NULL;
    static PFN_SUBMIT_IORING g_pSubmit    = NULL;
    static PFN_CLOSE_IORING  g_pClose     = NULL; // [cite: 5, 2026-03-25]

    static IORING_BUFFER_REF WinBufRef(void* p) { IORING_BUFFER_REF r; r.Address = p; r.Index = 0; r.Padding = 0; return r; }
    static IORING_HANDLE_REF WinHdlRef(void* h) { IORING_HANDLE_REF r; r.Handle = h; r.Index = 0; r.Padding = 0; return r; }

    void CALLBACK ez_win_io_callback(DWORD err, DWORD bytes, LPOVERLAPPED pol) {
        u32 idx = (u32)(uintptr_t)pol->hEvent;
        EZ_IO_SLOT* slot = &g_io_ring[idx];
        slot->m_u_io_ctx.m_st_ctx.m_s32_sys_err = (s32)err;
        EZ_ATOMIC_SET(&slot->m_vu32_status, (err == 0 && bytes == slot->m_u32_length) ? EZ_IO_SUCCESS : EZ_IO_ERROR);
        InterlockedDecrement((volatile long*)&g_pending_io); 
    }
#elif defined(__linux__)
    #include <liburing.h>
    #include <unistd.h>
    static struct io_uring g_ring;
#elif defined(__APPLE__)
    #include <sys/event.h>
    #include <aio.h>
    #include <libkern/OSAtomic.h>
    #include <unistd.h>
    static int g_kq_fd = -1;
#endif

/* [2] 初始化：偵測與物理鎖定 [cite: 5, 2026-03-25] */
EZ_API s32 ez_io_init() {
    if (g_io_final_mode != -1) return EZ_SUCCESS;

    #if defined(_WIN32)
        g_io_ring = (EZ_IO_SLOT*)_aligned_malloc(sizeof(EZ_IO_SLOT) * 64, 4096);
    #else
        if (posix_memalign((void**)&g_io_ring, 4096, sizeof(EZ_IO_SLOT) * 64) != 0) return EZ_ERR_MALLOC;
    #endif
    if (!g_io_ring) return EZ_ERR_MALLOC;
    memset(g_io_ring, 0, sizeof(EZ_IO_SLOT) * 64);

#if defined(_WIN32)
    HMODULE hK = GetModuleHandleW(L"kernel32.dll");
    if (hK) {
        PFN_QUERY_IORING pQ = (PFN_QUERY_IORING)GetProcAddress(hK, "QueryIoRingCapabilities");
        PFN_CREATE_IORING pC = (PFN_CREATE_IORING)GetProcAddress(hK, "CreateIoRing");
        if (pQ && pC) {
            g_pBuildRead = (PFN_BUILD_READ)GetProcAddress(hK, "BuildIoRingReadFile");
            g_pSubmit = (PFN_SUBMIT_IORING)GetProcAddress(hK, "SubmitIoRing");
            g_pClose     = (PFN_CLOSE_IORING)GetProcAddress(hK, "CloseIoRing"); // 補上這行 [cite: 5, 2026-03-25]
            IORING_CREATE_FLAGS f = {0, 0};
            IORING_CAPABILITIES caps;
            if (SUCCEEDED(pQ(&caps)) && SUCCEEDED(pC(IORING_VERSION_3, f, 64, 64, &g_hIoRing))) g_io_final_mode = 0;
        }
    }
#elif defined(__linux__)
    if (io_uring_queue_init(64, &g_ring, 0) == 0) g_io_final_mode = 0;
#elif defined(__APPLE__)
    g_kq_fd = kqueue();
    if (g_kq_fd != -1) g_io_final_mode = 0;
#endif

    if (g_io_final_mode == -1) g_io_final_mode = 1; 
    return EZ_SUCCESS;
}

/* [3] 提交核心 [cite: 5, 2026-03-25] */
static s32 _io_internal_submit(u32 idx, ez_bool is_write) {
    EZ_IO_SLOT* slot = &g_io_ring[idx];
    EZ_ATOMIC_SET(&slot->m_vu32_status, EZ_IO_PENDING);

    if (g_io_final_mode == 0) { 
#if defined(_WIN32)
        if (g_pBuildRead && !is_write) { 
            g_pBuildRead(g_hIoRing, WinHdlRef(slot->m_pfd_h), WinBufRef(slot->m_pbuffer), slot->m_u32_length, slot->m_u64_offset, (UINT_PTR)idx, 0);
            if (SUCCEEDED(g_pSubmit(g_hIoRing, 0, 0, NULL))) { InterlockedIncrement((volatile long*)&g_pending_io); return EZ_SUCCESS; }
        }
#elif defined(__linux__)
        struct io_uring_sqe *sqe = io_uring_get_sqe(&g_ring);
        if (sqe) {
            if (is_write) io_uring_prep_write(sqe, (int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, slot->m_u64_offset);
            else io_uring_prep_read(sqe, (int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, slot->m_u64_offset);
            io_uring_sqe_set_data64(sqe, (u64)idx);
            if (io_uring_submit(&g_ring) >= 0) { __sync_fetch_and_add(&g_pending_io, 1); return EZ_SUCCESS; }
        }
#elif defined(__APPLE__)
        struct aiocb* a = &slot->m_u_io_ctx.m_aio; memset(a, 0, sizeof(struct aiocb));
        a->aio_fildes = (int)(intptr_t)slot->m_pfd_h; a->aio_buf = slot->m_pbuffer; a->aio_nbytes = slot->m_u32_length; a->aio_offset = (off_t)slot->m_u64_offset;
        a->aio_sigevent.sigev_notify = SIGEV_KEVENT; a->aio_sigevent.sigev_notify_kqueue = g_kq_fd; a->aio_sigevent.sigev_value.sival_ptr = (void*)(uintptr_t)idx;
        if ((is_write ? aio_write(a) : aio_read(a)) == 0) { OSAtomicIncrement32((volatile int32_t*)&g_pending_io); return EZ_SUCCESS; }
#endif
    }

#if defined(_WIN32)
    OVERLAPPED* ov = &slot->m_u_io_ctx.m_ov; memset(ov, 0, sizeof(OVERLAPPED));
    ov->Offset = (u32)slot->m_u64_offset; ov->OffsetHigh = (u32)(slot->m_u64_offset >> 32); ov->hEvent = (HANDLE)(uintptr_t)idx;
    if (is_write ? WriteFileEx((HANDLE)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, ov, ez_win_io_callback) 
                 : ReadFileEx((HANDLE)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, ov, ez_win_io_callback)) {
        InterlockedIncrement((volatile long*)&g_pending_io); return EZ_SUCCESS;
    }
#else
    ssize_t r = is_write ? pwrite((int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, (off_t)slot->m_u64_offset)
                         : pread((int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, (off_t)slot->m_u64_offset);
    EZ_ATOMIC_SET(&slot->m_vu32_status, (r == (ssize_t)slot->m_u32_length) ? EZ_IO_SUCCESS : EZ_IO_ERROR);
    return EZ_SUCCESS;
#endif
    return EZ_ERR_IO_SUBMIT;
}

EZ_API s32 ez_io_submit_read(u32 idx) { return _io_internal_submit(idx, ez_false); }
EZ_API s32 ez_io_submit_write(u32 idx) { return _io_internal_submit(idx, ez_true); }

/* [4] 收割輪詢 [cite: 5, 2026-03-25] --- */
EZ_API ez_void ez_io_poll() {
    if (EZ_ATOMIC_GET(&g_pending_io) == 0) return;
#if defined(_WIN32)
    SleepEx(0, TRUE);
#elif defined(__linux__)
    struct io_uring_cqe *cqe; unsigned head; u32 count = 0;
    io_uring_for_each_cqe(&g_ring, head, cqe) {
        u32 idx = (u32)io_uring_cqe_get_data64(cqe);
        EZ_ATOMIC_SET(&g_io_ring[idx].m_vu32_status, cqe->res >= 0 ? EZ_IO_SUCCESS : EZ_IO_ERROR);
        __sync_fetch_and_sub(&g_pending_io, 1); count++;
    }
    if (count > 0) io_uring_cq_advance(&g_ring, count);
#elif defined(__APPLE__)
    struct kevent ev; struct timespec ts = {0, 0};
    if (kevent(g_kq_fd, NULL, 0, &ev, 1, &ts) > 0) {
        u32 idx = (u32)(uintptr_t)ev.udata;
        EZ_ATOMIC_SET(&g_io_ring[idx].m_vu32_status, EZ_IO_SUCCESS);
        OSAtomicDecrement32((volatile int32_t*)&g_pending_io);
    }
#endif
}

/* [2] 資源徹底清理：防範 Windows IoRing 與 Linux uring 內核洩漏 [cite: 5, 2026-03-25] */
EZ_API s32 ez_io_shutdown() { 
    // 1. 屏障同步：確保所有噴射中的 IO 全部降落 [cite: 5, 2026-03-25]
    while (EZ_ATOMIC_GET(&g_pending_io) > 0) { 
        ez_io_poll(); 
    }

    // 2. 關閉底層異步引擎控點
#if defined(_WIN32)
    if (g_hIoRing && g_pClose) g_pClose(g_hIoRing); // 補上 CloseIoRing [cite: 5, 2026-03-25]
#elif defined(__linux__)
    io_uring_queue_exit(&g_ring); // 關閉 io_uring [cite: 5, 2026-03-25]
#elif defined(__APPLE__)
    if (g_kq_fd != -1) close(g_kq_fd);
#endif

    // 3. 釋放 4K 對齊的 Ring 內存 [cite: 5, 2026-03-25]
    if (g_io_ring) { 
        #if defined(_WIN32)
            _aligned_free(g_io_ring); 
        #else
            free(g_io_ring); 
        #endif
        g_io_ring = NULL;
    }
    g_io_final_mode = -1;
    return EZ_SUCCESS; 
}

EZ_API EZ_IO_SLOT* ez_io_get_ring() { return g_io_ring; }

/* 核心橋接：實現 64 個 Slot 輪詢叫號，防止物理覆蓋 [cite: 5, 2026-03-25] */
static s32 _core_bridge(EZ_WORKAREA* wa, u64 off, ez_pvoid buf, u32 len) {
    if (!g_io_ring) return EZ_ERR_IO_INIT;

    // 自動叫號：0~63 循環 [cite: 5, 2026-03-25]
    u32 idx = __sync_fetch_and_add(&g_next_slot, 1) % 64; 

    // 如果 Slot 正在忙，就收割直到空出 [cite: 5, 2026-03-25]
    while (EZ_ATOMIC_GET(&g_io_ring[idx].m_vu32_status) == EZ_IO_PENDING) {
        ez_io_poll(); 
    }

    EZ_IO_SLOT* s = &g_io_ring[idx];
    s->m_pfd_h = wa->io.hFile; s->m_u64_offset = off; s->m_pbuffer = buf; s->m_u32_length = len;
    return ez_io_submit_read(idx);
}

/* 在 ez_engine_io.c 中補上 [cite: 5, 2026-03-25] */
/* [1] 阻塞式安全讀取：解決 dba.c 等同步 API 的提貨需求 [cite: 5, 2026-03-25] */
EZ_API EZ_STATUS io_safe_read(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size) {
    if (!g_io_ring) return EZ_ERR_IO_INIT; [cite: 5, 2026-03-25]

    // 1. 自動叫號 (0~63 循環)，利用原子加法防止多線程碰撞 [cite: 5, 2026-03-25]
    u32 idx = __sync_fetch_and_add(&g_next_slot, 1) % 64; 

    // 2. 物理碰撞等待：若該 Slot 正在忙碌（PENDING），收割直到空出 [cite: 5, 2026-03-25]
    while (EZ_ATOMIC_GET(&g_io_ring[idx].m_vu32_status) == EZ_IO_PENDING) {
        ez_io_poll(); 
    }

    // 3. 裝載物理參數至 64-byte 對齊的 Slot [cite: 5, 2026-03-25]
    EZ_IO_SLOT* s = &g_io_ring[idx];
    s->m_pfd_h = hFile; 
    s->m_u64_offset = offset; 
    s->m_pbuffer = buffer; 
    s->m_u32_length = size;

    // 4. 提交噴射並「阻塞式收割」結果 (實現同步語義) [cite: 5, 2026-03-25]
    EZ_STATUS status = ez_io_submit_read(idx);
    if (status != EZ_SUCCESS) return status;

    while (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_PENDING) {
        ez_io_poll(); 
    }

    // 傳回最終物理狀態 (EZ_SUCCESS 或 EZ_ERR_IO_ERROR) [cite: 5, 2026-03-25]
    return (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_SUCCESS) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
}

EZ_API s32 _ez_ioring_read(EZ_WORKAREA* wa, u64 off, ez_pvoid buf, u32 len) { return _core_bridge(wa, off, buf, len); }
EZ_API s32 _ez_uring_read(EZ_WORKAREA* wa, u64 off, ez_pvoid buf, u32 len)  { return _core_bridge(wa, off, buf, len); }
EZ_API s32 _ez_event_read(EZ_WORKAREA* wa, u64 off, ez_pvoid buf, u32 len)  { return _core_bridge(wa, off, buf, len); }
