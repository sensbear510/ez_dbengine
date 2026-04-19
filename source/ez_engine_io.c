/* --- [ez_engine_io.c] 物理噴射模式校準 --- */
#ifndef _WIN32
    #ifndef _GNU_SOURCE
        #define _GNU_SOURCE  /* 🌟 必須是第一行，解鎖 posix_memalign 與 pwrite */
    #endif
    #include <signal.h>      /* 🌟 解決 liburing.h 找不到 sigset_t 的紅字 */
    #include <fcntl.h>       /* 🌟 解決 AT_FDCWD 的紅字 */
    #include <unistd.h>      /* 🌟 解決 pread/pwrite 的警告 */
    #include <stdlib.h>      /* 🌟 解決 posix_memalign 的警告 */
#endif

#define EZ_ENGINE_EXPORTS 
#include <stdio.h>
#include <string.h>
#include "ez_engine.h"
#include "ez_engine_io.h"
#include <stdio.h>
#include <string.h>
#include <malloc.h>

/* [1] 物理變數與叫號計數器  */
static s32         g_io_final_mode = -1; 
static EZ_IO_SLOT* g_io_ring       = NULL; 
static vu32        g_pending_io    = 0;
static vu32        g_next_slot     = 0; // 核心修正：自動叫號，避免 Slot 覆蓋 

extern EZ_STATE_OBSERVER g_ez_observer;

/* [1.1] 門神同步物件：給予全域生命 */
#if defined(_WIN32)
    static CRITICAL_SECTION   g_io_cs;
    static CONDITION_VARIABLE g_io_cv;
#else
    static pthread_mutex_t     g_io_mutex = PTHREAD_MUTEX_INITIALIZER;
    static pthread_cond_t      g_io_cond  = PTHREAD_COND_INITIALIZER;
#endif

#if defined(_WIN32)
    /* --- Windows 專屬：手動定義區 (防爆、防舊 SDK)  --- */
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
    static PFN_CLOSE_IORING  g_pClose     = NULL; // 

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

/* [2] 初始化：偵測與物理鎖定  */
EZ_API s32 ez_io_init() {
    if (g_io_final_mode != -1) return EZ_SUCCESS;

    #if defined(_WIN32)
        // 🌟 Windows 必須手動初始化，否則會 Crash
        InitializeCriticalSection(&g_io_cs);
        InitializeConditionVariable(&g_io_cv);
        g_io_ring = (EZ_IO_SLOT*)_aligned_malloc(sizeof(EZ_IO_SLOT) * 64, 4096);
    #else
        if (posix_memalign((void**)&g_io_ring, 4096, sizeof(EZ_IO_SLOT) * 64) != 0) return EZ_ERR_MALLOC;
    #endif
    if (!g_io_ring) return EZ_ERR_MALLOC;
    memset(g_io_ring, 0, sizeof(EZ_IO_SLOT) * 64);
    for(int i=0; i<64; i++) {
        g_io_ring[i].m_vu32_status = EZ_IO_SUCCESS; // 🌟 確保初始狀態不是 PENDING
    }

#if defined(_WIN32)
    HMODULE hK = GetModuleHandleW(L"kernel32.dll");
    if (hK) {
        PFN_QUERY_IORING pQ = (PFN_QUERY_IORING)GetProcAddress(hK, "QueryIoRingCapabilities");
        PFN_CREATE_IORING pC = (PFN_CREATE_IORING)GetProcAddress(hK, "CreateIoRing");
        if (pQ && pC) {
            g_pBuildRead = (PFN_BUILD_READ)GetProcAddress(hK, "BuildIoRingReadFile");
            g_pSubmit = (PFN_SUBMIT_IORING)GetProcAddress(hK, "SubmitIoRing");
            g_pClose     = (PFN_CLOSE_IORING)GetProcAddress(hK, "CloseIoRing"); // 補上這行 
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

/* [3] 提交核心  */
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

/* [4] 收割輪詢  --- */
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

/* [2] 資源徹底清理：防範 Windows IoRing 與 Linux uring 內核洩漏  */
EZ_API s32 ez_io_shutdown() { 
    // 1. 屏障同步：確保所有噴射中的 IO 全部降落 
    while (EZ_ATOMIC_GET(&g_pending_io) > 0) { 
        ez_io_poll(); 
    }

    // 2. 關閉底層異步引擎控點
#if defined(_WIN32)
    if (g_hIoRing && g_pClose) g_pClose(g_hIoRing); // 補上 CloseIoRing 
#elif defined(__linux__)
    io_uring_queue_exit(&g_ring); // 關閉 io_uring 
#elif defined(__APPLE__)
    if (g_kq_fd != -1) close(g_kq_fd);
#endif

    // 3. 釋放 4K 對齊的 Ring 內存 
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

/* 在 ez_engine_io.c 中補上  */
/* [1] 阻塞式安全讀取：解決 dba.c 等同步 API 的提貨需求  */
/* 修正後的 ez_engine_io.c 實作  */
EZ_API EZ_STATUS io_safe_read(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size) {
    u32 idx; // 提前宣告，解決 C2065
    EZ_IO_SLOT* s;
    EZ_STATUS status;

    if (!g_io_ring) return EZ_ERR_IO_INIT;

    /* --- [A] 物理排隊門神 --- */
#ifdef _WIN32
    EnterCriticalSection(&g_io_cs);
#else
    pthread_mutex_lock(&g_io_mutex);
#endif
    // 🌟 核心修正：如果 64 個 Slot 全滿，讓執行緒進入睡眠，而不是死命 poll
    while (EZ_ATOMIC_GET(&g_pending_io) >= 64) {
#ifdef _WIN32
        SleepConditionVariableCS(&g_io_cv, &g_io_cs, INFINITE);
#else
        pthread_cond_wait(&g_io_cond, &g_io_mutex);
#endif
    }

    // 使用跨平台宏替代直接調用 __sync
    idx = EZ_ATOMIC_ADD(&g_next_slot, 1) % 64; 
    s = &g_io_ring[idx];

    // 🌟 物理保險：既然門神說有位子，理論上這裡不應該是 PENDING
    // 如果這裡還是 PENDING，代表 g_pending_io 的計數器與實際 Slot 狀態脫節了
    if (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_PENDING) {
        // 這種情況極少發生，但若發生，幫忙 poll 一下是正直的
        while (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_PENDING) ez_io_poll();
    }

#ifdef _WIN32
    LeaveCriticalSection(&g_io_cs);
#else
    pthread_mutex_unlock(&g_io_mutex);
#endif

    s->m_pfd_h = hFile; 
    s->m_u64_offset = offset; 
    s->m_pbuffer = buffer; 
    s->m_u32_length = size;

    status = ez_io_submit_read(idx);
    if (status != EZ_SUCCESS) return status;

    // 阻塞式收割，確保函數返回時數據已就緒
    while (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_PENDING) {
        ez_io_poll(); 
    }

    // 🌟 [新增通知]：數據已就緒，通知上層
    if (g_ez_observer && EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_SUCCESS) {
        g_ez_observer(idx, EZ_EV_READ_COMPLETE, offset);
    }    

    // 🌟 提貨完成後，喚醒其他正在等待 Slot 的執行緒
#ifdef _WIN32
    WakeConditionVariable(&g_io_cv);
#else
    pthread_cond_signal(&g_io_cond);
#endif

    return (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_SUCCESS) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
}

EZ_API s32 _ez_ioring_read(EZ_WORKAREA* wa, u64 off, ez_pvoid buf, u32 len) { return io_safe_read(wa->io.hFile, off, buf, len); }
EZ_API s32 _ez_uring_read(EZ_WORKAREA* wa, u64 off, ez_pvoid buf, u32 len)  { return io_safe_read(wa->io.hFile, off, buf, len); }
EZ_API s32 _ez_event_read(EZ_WORKAREA* wa, u64 off, ez_pvoid buf, u32 len)  { return io_safe_read(wa->io.hFile, off, buf, len); }