/* --- [ez_engine_io.c] Physical Jet Mode Calibration --- */
#ifndef _WIN32
#ifndef _GNU_SOURCE
/* 🌟 Must be the first line to unlock posix_memalign and pwrite/pread */
#define _GNU_SOURCE
#endif
#include <signal.h> /* Resolves sigset_t requirements for liburing.h */
#include <fcntl.h>  /* Resolves AT_FDCWD definitions */
#include <unistd.h> /* Resolves pread/pwrite warnings */
#include <stdlib.h> /* Resolves posix_memalign warnings */
#endif

#define EZ_ENGINE_EXPORTS
#include <stdio.h>
#include <string.h>
#include "ez_engine.h"
#include "ez_engine_io.h"
#include <malloc.h>

/* --- Global Mode Branding --- */
s32 g_io_final_mode = -1;
/* --- Multi-threaded Slot Dispenser --- */
static vu32 g_pending_io = 0; /* Active IO counter */
static vu32 g_next_slot = 0;  /* Atomic slot dispenser */
/* --- The Physical IO Ring (Protocol 1 & 5) --- */
/* Aligned to 64 bytes for hardware cache-line performance */
EZ_ALIGN64 EZ_IO_SLOT g_io_ring[EZ_MAX_IO_SLOTS];

#if defined(_WIN32)
/* --- Windows Specific: Manual Definitions for Legacy SDK Compatibility --- */
typedef void *HIORING;
#define IORING_VERSION_3 3
typedef struct IORING_CREATE_FLAGS
{
    u32 Required;
    u32 Advisory;
} IORING_CREATE_FLAGS;
typedef struct IORING_CAPABILITIES
{
    u32 V;
    u32 F;
    u32 S;
    u32 C;
    u32 R[12];
} IORING_CAPABILITIES;
typedef struct IORING_BUFFER_REF
{
    void *Address;
    u32 Index;
    u32 Padding;
} IORING_BUFFER_REF;
typedef struct IORING_HANDLE_REF
{
    void *Handle;
    u32 Index;
    u32 Padding;
} IORING_HANDLE_REF;

typedef HRESULT(WINAPI *PFN_QUERY_IORING)(IORING_CAPABILITIES *);
typedef HRESULT(WINAPI *PFN_CREATE_IORING)(u32, IORING_CREATE_FLAGS, u32, u32, HIORING *);
typedef HRESULT(WINAPI *PFN_BUILD_READ)(HIORING, IORING_HANDLE_REF, IORING_BUFFER_REF, u32, u64, UINT_PTR, u32);
typedef HRESULT(WINAPI *PFN_BUILD_WRITE)(HIORING, IORING_HANDLE_REF, IORING_BUFFER_REF, u32, u64, UINT_PTR, u32);
typedef HRESULT(WINAPI *PFN_SUBMIT_IORING)(HIORING, u32, u32, u32 *);
typedef HRESULT(WINAPI *PFN_CLOSE_IORING)(HIORING);

static PFN_CREATE_IORING g_pCreateIoRing = NULL;
static PFN_BUILD_READ g_pBuildRead = NULL;
static PFN_BUILD_WRITE g_pBuildWrite = NULL;
static PFN_SUBMIT_IORING g_pSubmit = NULL;
static PFN_CLOSE_IORING g_pClose = NULL;

static IORING_BUFFER_REF WinBufRef(void *p)
{
    IORING_BUFFER_REF r;
    r.Address = p;
    r.Index = 0;
    r.Padding = 0;
    return r;
}
static IORING_HANDLE_REF WinHdlRef(void *h)
{
    IORING_HANDLE_REF r;
    r.Handle = h;
    r.Index = 0;
    r.Padding = 0;
    return r;
}

/**
 * ez_win_io_callback
 * Completion routine for Windows IOCP/APC. Updates slot status upon completion.
 */

void CALLBACK ez_win_io_callback(DWORD err, DWORD bytes, LPOVERLAPPED pol)
{
    u32 idx = (u32)(uintptr_t)pol->hEvent;
    EZ_IO_SLOT *slot = &g_io_ring[idx];
    slot->m_u_io_ctx.m_st_ctx.m_s32_sys_err = (s32)err;
    EZ_ATOMIC_SET(&slot->m_vu32_status, (err == 0 && bytes == slot->m_u32_length) ? EZ_IO_SUCCESS : EZ_IO_ERROR);
    InterlockedDecrement((volatile long *)&g_pending_io);
}

#elif defined(__ANDROID__) || defined(__linux__)
#include <sys/epoll.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h> /* 🌟 解決 error.log 中的 ENOENT 報錯  */
#if !defined(__ANDROID__)

#include <liburing.h>
#include <unistd.h>
static struct io_uring g_ring;
#endif

#elif defined(__APPLE__)
#include <sys/event.h>
#include <aio.h>
#include <libkern/OSAtomic.h>
#include <unistd.h>
static int g_kq_fd = -1;
#endif

#ifdef _WIN32
#define _ez_io_internal_lock() EnterCriticalSection(&g_io_cs)
#define _ez_io_internal_unlock() LeaveCriticalSection(&g_io_cs)
#else
#define _ez_io_internal_lock() pthread_mutex_lock(&g_io_mutex)
#define _ez_io_internal_unlock() pthread_mutex_unlock(&g_io_mutex)
#endif

/* --- Multi-Modal Physical Handles --- */
#if defined(_WIN32)
static HIORING g_hIoRing = NULL; /* For Mode 0: Windows IORing */
static HANDLE g_hIOCP = NULL;    /* For Mode 1: Windows IOCP */
static CRITICAL_SECTION g_io_cs; /* Triple-path sync: Win */
static CONDITION_VARIABLE g_io_cv;
static s32 g_io_cs_init = 0;
#elif defined(__APPLE__)
static s32 g_kq_fd = -1; /* For Mode 1/4: Apple kqueue */
static pthread_mutex_t g_io_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_io_cond = PTHREAD_COND_INITIALIZER;
#else
static s32 g_epoll_fd = -1;           /* For Mode 1: Linux epoll */
/* static struct io_uring g_uring; */ /* For Mode 0: Linux io_uring */
static pthread_mutex_t g_io_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_io_cond = PTHREAD_COND_INITIALIZER;
#endif

extern EZ_STATE_OBSERVER g_ez_observer;

/**
 * _ez_io_probe_best_mode
 * Physical hardware probing for all modes.
 */
static s32 _ez_io_probe_best_mode()
{
    s32 best = 3; /* Baseline: Mode 3 */

#if defined(_WIN32)
    HMODULE hK = GetModuleHandleW(L"kernel32.dll");
    if (hK)
    {
        PFN_QUERY_IORING pQ = (PFN_QUERY_IORING)GetProcAddress(hK, "QueryIoRingCapabilities");
        PFN_CREATE_IORING pC = (PFN_CREATE_IORING)GetProcAddress(hK, "CreateIoRing");
        if (pQ && pC)
        {
            IORING_CAPABILITIES caps;
            if (SUCCEEDED(pQ(&caps)))
                return 0; /* Win 11+ Jet Mode */
        }
    }
    /* Check IOCP for Mode 1 */
    HANDLE hIOCP = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
    if (hIOCP)
    {
        CloseHandle(hIOCP);
        best = 1;
    }

#elif defined(__APPLE__)
    int kq = kqueue();
    if (kq != -1)
    {
        close(kq);
        best = 4;
    } /* Apple Kernel Mode */

#else /* Linux / Android */
    struct io_uring t_ring;
    if (io_uring_queue_init(8, &t_ring, 0) == 0)
    {
        io_uring_queue_exit(&t_ring);
        return 0; /* Linux Jet Mode */
    }
    int ep = epoll_create1(0);
    if (ep != -1)
    {
        close(ep);
        best = 1;
    } /* Linux Event Mode */
#endif
    return best;
}

/**
 * ez_io_init
 * Detection and Physical Lock: Probes for high-speed async engines (IoRing/io_uring/kqueue).
 * Allocates 4K aligned memory for the I/O Ring Slot buffer.
 */
EZ_API s32 ez_io_init(s32 forced_mode)
{
    /* [1] Physical Guard: Initial check */
    if (g_io_final_mode == -2)
        return EZ_ERR_IO_FATAL;
    if (g_io_final_mode != -1)
        return EZ_SUCCESS;

    /* [2] Lock Initialization: Must be done BEFORE any state checks */
#ifdef _WIN32
    if (!g_io_cs_init)
    {
        InitializeCriticalSection(&g_io_cs);
        InitializeConditionVariable(&g_io_cv);
        g_io_cs_init = 1;
    }
    _ez_io_internal_lock();
#else
    /* [1] Physical Initialization for Linux/Apple */
    /* Check if we need to explicitly re-init or just lock */
    static int g_pthread_init_done = 0;
    if (!g_pthread_init_done)
    {
        /* Initialize Mutex with Error Check attributes if needed */
        pthread_mutex_init(&g_io_mutex, NULL);
        pthread_cond_init(&g_io_cond, NULL);
        g_pthread_init_done = 1;
    }

    /* [2] Immediate Lock */
    _ez_io_internal_lock();
#endif

    /* Double Check after locking */
    if (g_io_final_mode != -1)
    {
        _ez_io_internal_unlock();
        return (g_io_final_mode == -2) ? EZ_ERR_IO_FATAL : EZ_SUCCESS;
    }

    /* [3] Memory Hygiene: Wipe Static Array directly */
    memset(g_io_ring, 0, sizeof(g_io_ring));

    /* [4] Strategy Decision */
    s32 detected = _ez_io_probe_best_mode();
    s32 target = (forced_mode == -1) ? detected : forced_mode;

    /* [5] Materialization: Platform Specific Drivers */
    s32 res = EZ_SUCCESS;

#if defined(_WIN32)
    if (target == 0)
    {
        HMODULE hK = GetModuleHandleW(L"kernel32.dll");
        PFN_CREATE_IORING pC = (PFN_CREATE_IORING)GetProcAddress(hK, "CreateIoRing");
        IORING_CREATE_FLAGS f = {0, 0};
        if (!pC || FAILED(pC(IORING_VERSION_3, f, 64, 64, &g_hIoRing)))
        {
            res = EZ_ERR_IO_INIT;
        }
        else
        {
            g_pBuildRead = (PFN_BUILD_READ)GetProcAddress(hK, "BuildIoRingReadFile");
            g_pBuildWrite = (PFN_BUILD_WRITE)GetProcAddress(hK, "BuildIoRingWriteFile");
            g_pSubmit = (PFN_SUBMIT_IORING)GetProcAddress(hK, "SubmitIoRing");
            g_pClose = (PFN_CLOSE_IORING)GetProcAddress(hK, "CloseIoRing");
        }
    }
    else if (target == 1)
    {
        g_hIOCP = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
        if (!g_hIOCP)
            res = EZ_ERR_IO_INIT;
    }
#elif defined(__APPLE__)
    if (target == 4 || target == 1)
    {
        g_kq_fd = kqueue();
        if (g_kq_fd == -1)
            res = EZ_ERR_IO_INIT;
    }
#else /* Linux / Android */
    if (target == 0)
    {
#if defined(HAVE_IO_URING)
        if (io_uring_queue_init(64, &g_ring, 0) != 0)
            res = EZ_ERR_IO_INIT;
#else
        res = EZ_ERR_IO_UNSUPPORTED;
#endif
    }
    else if (target == 1)
    {
        /* Materializing epoll for Linux Mode 1 */
        g_epoll_fd = epoll_create1(0);
        if (g_epoll_fd == -1)
            res = EZ_ERR_IO_INIT;
    }
#endif

    /* [6] Final Commitment and Slot Branding (THE CORE PROTOCOL) */
    if (res != EZ_SUCCESS)
    {
        g_io_final_mode = -2; /* Fatal Meltdown */
    }
    else
    {
        g_io_final_mode = target;
        /* Brand every slot so the dispatcher knows exactly which path to take */
        for (int i = 0; i < EZ_MAX_IO_SLOTS; i++)
        {
            g_io_ring[i].m_u_io_ctx.m_st_ctx.m_u32_mode = (u32)g_io_final_mode;
            g_io_ring[i].m_vu32_status = EZ_IO_SUCCESS;
#ifdef _WIN32
            /* Pre-link the overlapped event to the slot index */
            g_io_ring[i].m_u_io_ctx.m_ov.hEvent = (HANDLE)(uintptr_t)i;
#endif
        }
    }

    _ez_io_internal_unlock();
    return (g_io_final_mode == -2) ? EZ_ERR_IO_INIT : EZ_SUCCESS;
}

/**
 * _io_internal_submit
 * Core submission logic: Dispatches read/write tasks to platform-specific async engines.
 */
static s32 _io_internal_submit(u32 idx, ez_bool is_write)
{
    EZ_IO_SLOT *slot = &g_io_ring[idx];
    EZ_ATOMIC_SET(&slot->m_vu32_status, EZ_IO_PENDING);

    /* --- [Protocol 5: Isolated Dispatching] --- */
    switch (g_io_final_mode)
    {
    case 0: /* Jet Mode: Windows IoRing / Linux io_uring */
#if defined(_WIN32)
        if (g_pBuildRead)
        {
            if (is_write)
                g_pBuildWrite(g_hIoRing, WinHdlRef(slot->m_pfd_h), WinBufRef(slot->m_pbuffer), slot->m_u32_length, slot->m_u64_offset, (UINT_PTR)idx, 0);
            else
                g_pBuildRead(g_hIoRing, WinHdlRef(slot->m_pfd_h), WinBufRef(slot->m_pbuffer), slot->m_u32_length, slot->m_u64_offset, (UINT_PTR)idx, 0);
            if (SUCCEEDED(g_pSubmit(g_hIoRing, 0, 0, NULL)))
            {
                InterlockedIncrement((volatile long *)&g_pending_io);
                return EZ_SUCCESS;
            }
        }
#elif defined(HAVE_IO_URING)
        struct io_uring_sqe *sqe = io_uring_get_sqe(&g_ring);
        if (sqe)
        {
            if (is_write)
                io_uring_prep_write(sqe, (int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, slot->m_u64_offset);
            else
                io_uring_prep_read(sqe, (int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, slot->m_u64_offset);
            io_uring_sqe_set_data64(sqe, (u64)idx);
            if (io_uring_submit(&g_ring) >= 0)
            {
                __sync_fetch_and_add(&g_pending_io, 1);
                return EZ_SUCCESS;
            }
        }
#endif
        break;

    case 1: /* Event Mode: Windows IOCP / Linux epoll */
#if defined(_WIN32)
    {
        OVERLAPPED *ov = &slot->m_u_io_ctx.m_ov;
        memset(ov, 0, sizeof(OVERLAPPED));
        ov->Offset = (u32)slot->m_u64_offset;
        ov->OffsetHigh = (u32)(slot->m_u64_offset >> 32);
        ov->hEvent = (HANDLE)(uintptr_t)idx;
        if (is_write ? WriteFileEx((HANDLE)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, ov, ez_win_io_callback)
                     : ReadFileEx((HANDLE)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, ov, ez_win_io_callback))
        {
            InterlockedIncrement((volatile long *)&g_pending_io);
            return EZ_SUCCESS;
        }
    }
#elif defined(__linux__)
    {
        struct epoll_event ev;
        ev.events = (is_write ? EPOLLOUT : EPOLLIN) | EPOLLET;
        ev.data.u64 = (u64)idx;

        /* Attempt asynchronous submission via epoll registration */
        if (epoll_ctl(g_epoll_fd, EPOLL_CTL_MOD, (int)(intptr_t)slot->m_pfd_h, &ev) == 0 ||
            (errno == ENOENT && epoll_ctl(g_epoll_fd, EPOLL_CTL_ADD, (int)(intptr_t)slot->m_pfd_h, &ev) == 0))
        {

            __sync_fetch_and_add(&g_pending_io, 1);
            return EZ_SUCCESS;
        }

        /* Physical Fallback: Execute synchronous IO if epoll submission fails */
        /* Prevents status desync and resource hanging */
        ssize_t r = is_write ? pwrite((int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, (off_t)slot->m_u64_offset) : pread((int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, (off_t)slot->m_u64_offset);

        EZ_ATOMIC_SET(&slot->m_vu32_status, (r == (ssize_t)slot->m_u32_length) ? EZ_IO_SUCCESS : EZ_IO_ERROR);
        return EZ_SUCCESS;
    }
#endif
    break;

    case 4: /* Kernel Mode: Apple kqueue */
#if defined(__APPLE__)
    {
        struct aiocb *a = &slot->m_u_io_ctx.m_aio;
        memset(a, 0, sizeof(struct aiocb));
        a->aio_fildes = (int)(intptr_t)slot->m_pfd_h;
        a->aio_buf = slot->m_pbuffer;
        a->aio_nbytes = slot->m_u32_length;
        a->aio_offset = (off_t)slot->m_u64_offset;
        a->aio_sigevent.sigev_notify = SIGEV_KEVENT;
        a->aio_sigevent.sigev_notify_kqueue = g_kq_fd;
        a->aio_sigevent.sigev_value.sival_ptr = (void *)(uintptr_t)idx;
        if ((is_write ? aio_write(a) : aio_read(a)) == 0)
        {
            OSAtomicIncrement32((volatile int32_t *)&g_pending_io);
            return EZ_SUCCESS;
        }
    }
#endif
    break;
    }

    /* --- [Fallback: Synchronous / Mode 3] --- */
#ifndef _WIN32
    ssize_t r = is_write ? pwrite((int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, (off_t)slot->m_u64_offset)
                         : pread((int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, (off_t)slot->m_u64_offset);
    EZ_ATOMIC_SET(&slot->m_vu32_status, (r == (ssize_t)slot->m_u32_length) ? EZ_IO_SUCCESS : EZ_IO_ERROR);
    return EZ_SUCCESS;
#endif

    return EZ_ERR_IO_SUBMIT;
}

EZ_API s32 ez_io_submit_read(u32 idx) { return _io_internal_submit(idx, ez_false); }
EZ_API s32 ez_io_submit_write(u32 idx) { return _io_internal_submit(idx, ez_true); }

/**
 * ez_io_poll
 * Harvest Polling: Checks for completed asynchronous I/O operations and updates slot statuses.
 */
EZ_API ez_void ez_io_poll()
{
    if (EZ_ATOMIC_GET(&g_pending_io) == 0)
        return;
#if defined(_WIN32)
    SleepEx(0, TRUE);
#elif defined(__linux__)
    /* [1] Jet Mode: io_uring completion harvesting */
    struct io_uring_cqe *cqe;
    unsigned head;
    u32 count = 0;
    io_uring_for_each_cqe(&g_ring, head, cqe)
    {
        u32 idx = (u32)io_uring_cqe_get_data64(cqe);
        EZ_ATOMIC_SET(&g_io_ring[idx].m_vu32_status, cqe->res >= 0 ? EZ_IO_SUCCESS : EZ_IO_ERROR);
        __sync_fetch_and_sub(&g_pending_io, 1);
        count++;
    }
    if (count > 0)
        io_uring_cq_advance(&g_ring, count);

    /* [2] Event Mode: epoll completion harvesting */
    if (g_io_final_mode == 1 && g_epoll_fd != -1)
    {
        struct epoll_event events[16];
        int nfds = epoll_wait(g_epoll_fd, events, 16, 0);

        for (int i = 0; i < nfds; i++)
        {
            u32 idx = (u32)events[i].data.u64;
            EZ_IO_SLOT *slot = &g_io_ring[idx];

            /* Physical Execution: Perform IO only if slot is in PENDING state */
            if (EZ_ATOMIC_GET(&slot->m_vu32_status) == EZ_IO_PENDING)
            {
                ssize_t r;
                if (events[i].events & EPOLLOUT)
                {
                    r = pwrite((int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, (off_t)slot->m_u64_offset);
                }
                else
                {
                    r = pread((int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, (off_t)slot->m_u64_offset);
                }

                /* Finalize status and release pending counter */
                EZ_ATOMIC_SET(&slot->m_vu32_status, (r == (ssize_t)slot->m_u32_length) ? EZ_IO_SUCCESS : EZ_IO_ERROR);
                __sync_fetch_and_sub(&g_pending_io, 1);
            }
        }
    }
#elif defined(__APPLE__)
    struct kevent ev;
    struct timespec ts = {0, 0};
    if (kevent(g_kq_fd, NULL, 0, &ev, 1, &ts) > 0)
    {
        u32 idx = (u32)(uintptr_t)ev.udata;

        /* 🌟 Physical Requirement: Obtain result and release kernel AIO resource */
        aio_return(&g_io_ring[idx].m_u_io_ctx.m_aio);

        EZ_ATOMIC_SET(&g_io_ring[idx].m_vu32_status, EZ_IO_SUCCESS);
        OSAtomicDecrement32((volatile int32_t *)&g_pending_io);
    }
#endif
}

/**
 * ez_io_shutdown
 * Resource Cleanup: Ensures all pending I/O tasks are finalized and releases engine handles.
 * Prevents kernel leaks for IoRing and io_uring.
 */
EZ_API s32 ez_io_shutdown()
{
    while (EZ_ATOMIC_GET(&g_pending_io) > 0)
    {
        ez_io_poll();
    }

#if defined(_WIN32)
    if (g_hIoRing && g_pClose)
        g_pClose(g_hIoRing);
#elif defined(__linux__)
    if (g_epoll_fd != -1)
    {
        close(g_epoll_fd);
        g_epoll_fd = -1;
    }
    io_uring_queue_exit(&g_ring);
#elif defined(__APPLE__)
    if (g_kq_fd != -1)
        close(g_kq_fd);
#endif

    memset(g_io_ring, 0, sizeof(g_io_ring));

    g_io_final_mode = -1;
    return EZ_SUCCESS;
}

EZ_API EZ_IO_SLOT *ez_io_get_ring() { return g_io_ring; }

/**
 * io_safe_read
 * Block-based Secure Read: Handles high-concurrency queuing and thread-safe slot allocation.
 * Used for synchronous API delivery requirements in dba.c.
 */
EZ_API EZ_STATUS io_safe_read(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size)
{
    /* [1] 門禁熔斷：使用你的宏邏輯進行統一檢查 */
    if (g_io_final_mode < 0)
        return EZ_ERR_IO_INIT;

    _ez_io_internal_lock();
    u32 poll_attempts = 0;

    /* [2] 極限處理：Slot 滿了就讓 CPU 去處理 poll，直到清出空位 */
    while (EZ_ATOMIC_GET(&g_pending_io) >= 64)
    {
        if (poll_attempts++ > 1000)
        {
            _ez_io_internal_unlock();
            return EZ_ERR_IO_PENDING; /* 超過極限嘗試，回傳 PENDING 讓業務層重試 */
        }
        _ez_io_internal_unlock();
        ez_io_poll(); /* 主動消化 */
        _ez_io_internal_lock();
    }

    u32 idx = EZ_ATOMIC_ADD(&g_next_slot, 1) % 64;
    EZ_IO_SLOT *s = &g_io_ring[idx];
    while (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_PENDING)
        ez_io_poll();
    _ez_io_internal_unlock();

    s->m_pfd_h = hFile;
    s->m_u64_offset = offset;
    s->m_pbuffer = buffer;
    s->m_u32_length = size;
    if (_io_internal_submit(idx, ez_false) != EZ_SUCCESS)
        return EZ_ERR_IO_SUBMIT;

    while (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_PENDING)
        ez_io_poll();
    return (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_SUCCESS) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
}

/* Internal Wrappers for Mode-Specific Reads */
EZ_API s32 _ez_ioring_read(EZ_WORKAREA *wa, u64 off, ez_pvoid buf, u32 len) { return io_safe_read(wa->io.hFile, off, buf, len); }
EZ_API s32 _ez_uring_read(EZ_WORKAREA *wa, u64 off, ez_pvoid buf, u32 len) { return io_safe_read(wa->io.hFile, off, buf, len); }
EZ_API s32 _ez_event_read(EZ_WORKAREA *wa, u64 off, ez_pvoid buf, u32 len) { return io_safe_read(wa->io.hFile, off, buf, len); }

/**
 * _platform_write_raw
 * Primary physical write dispatcher. Triggers FFI observers on completion.
 */
EZ_API s32 _platform_write_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len)
{
    /* [1] PHYSICAL DEFENSE: Initialization Guard */
    if (g_io_final_mode < 0)
        return EZ_ERR_IO_INIT;

    /* [2] CIRCUIT BREAKER: Extreme Flow Control
       Replaces the '1000 attempts' logic. Forces the thread to drain the ring
       when EZ_MAX_IO_SLOTS is reached, ensuring zero task loss. */
    while (EZ_ATOMIC_GET(&g_pending_io) >= EZ_MAX_IO_SLOTS)
    {
        ez_io_poll();
    }

    /* [3] ATOMIC SLOT ALLOCATION */
    u32 idx = EZ_ATOMIC_ADD(&g_next_slot, 1) % EZ_MAX_IO_SLOTS;
    EZ_IO_SLOT *s = &g_io_ring[idx];

    /* [4] SLOT REUSE GUARD: Wait until hardware releases this specific slot */
    while (EZ_ATOMIC_GET(&s->m_vu32_status) != EZ_IO_IDLE)
    {
        ez_io_poll();
    }

    /* [5] MULTI-MODE DISPATCH: Based on Slot's intrinsic iomode */
    u32 slot_mode = s->m_u_io_ctx.m_st_ctx.m_u32_mode;

    /* --- Mode 0: Jet Mode (Linux io_uring) --- */
#ifndef _WIN32
    if (slot_mode == 0)
    {
        struct io_uring_sqe *sqe = io_uring_get_sqe(&g_ring);
        if (!sqe)
        {
            ez_io_poll(); // Force a poll to reclaim SQE space
            sqe = io_uring_get_sqe(&g_ring);
        }

        if (sqe)
        {
            // Update Slot Meta
            s->m_pfd_h = hFile;
            s->m_u64_offset = offset;
            s->m_pbuffer = (ez_pvoid)buf;
            s->m_u32_length = len;
            EZ_ATOMIC_SET(&s->m_vu32_status, EZ_IO_PENDING);

            // Physical SQE Binding
            io_uring_prep_write(sqe, (int)(long)hFile, buf, len, offset);
            io_uring_sqe_set_data(sqe, s); // Bind Slot pointer to SQE user_data

            EZ_ATOMIC_ADD(&g_pending_io, 1);
            io_uring_submit(&g_ring);
            return EZ_SUCCESS;
        }
        return EZ_ERR_IO_JET_FAIL;
    }
#endif

    /* --- Mode 1: Event Mode (Windows IOCP / Overlapped) --- */
#ifdef _WIN32
    if (slot_mode == 1)
    {
        // Setup Overlapped Structure with physical offsets
        memset(&s->m_u_io_ctx.m_ov, 0, sizeof(OVERLAPPED));
        s->m_u_io_ctx.m_ov.Offset = (DWORD)(offset & 0xFFFFFFFF);
        s->m_u_io_ctx.m_ov.OffsetHigh = (DWORD)(offset >> 32);

        s->m_pfd_h = hFile;
        s->m_u64_offset = offset;
        s->m_u32_length = len;
        EZ_ATOMIC_SET(&s->m_vu32_status, EZ_IO_PENDING);

        EZ_ATOMIC_ADD(&g_pending_io, 1);

        if (!WriteFile((HANDLE)hFile, buf, len, NULL, &s->m_u_io_ctx.m_ov))
        {
            if (GetLastError() != ERROR_IO_PENDING)
            {
                EZ_ATOMIC_SUB(&g_pending_io, 1);
                EZ_ATOMIC_SET(&s->m_vu32_status, EZ_IO_ERROR);
                return EZ_ERR_IO_WRITE;
            }
        }
        return EZ_SUCCESS;
    }
#endif

    /* --- Default: Synchronous Fallback (POSIX pwrite / Win32 WriteFile) --- */
#ifdef _WIN32
    DWORD written;
    if (!WriteFile((HANDLE)hFile, buf, len, &written, NULL))
        return EZ_ERR_IO_WRITE;
#else
    if (pwrite((int)(long)hFile, buf, len, offset) < 0)
        return EZ_ERR_IO_WRITE;
#endif

    return EZ_SUCCESS;
}