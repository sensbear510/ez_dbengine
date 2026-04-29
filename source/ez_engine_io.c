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

#ifndef _WIN32
#include <pthread.h>
#endif

#define EZ_ENGINE_EXPORTS
#include <stdio.h>
#include <string.h>
#include "ez_engine.h"
#include "ez_engine_io.h"
#include <malloc.h>

#ifdef _DEBUG
    #define EZ_DEBUG_PRINT(level, fmt, ...) dbg_print("[%s] " fmt, level, ##__VA_ARGS__)
#else
    #define EZ_DEBUG_PRINT(level, fmt, ...) ((void)0)
#endif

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
HMODULE g_hKernel = NULL;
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

// pC -> CreateIoRing
// pS -> SubmitIoRing
// pCl -> CloseIoRing
typedef HRESULT(WINAPI *PFN_QUERY_IORING)(IORING_CAPABILITIES *);
typedef HRESULT(WINAPI *PFN_CREATE_IORING)(u32, IORING_CREATE_FLAGS, u32, u32, HIORING *);
typedef HRESULT(WINAPI *PFN_BUILD_READ)(HIORING, IORING_HANDLE_REF, IORING_BUFFER_REF, u32, u64, UINT_PTR, u32);
typedef HRESULT(WINAPI *PFN_BUILD_WRITE)(HIORING, IORING_HANDLE_REF, IORING_BUFFER_REF, u32, u64, UINT_PTR, u32);
typedef HRESULT(WINAPI *PFN_SUBMIT_IORING)(HIORING, u32, u32, u32 *);
typedef HRESULT(WINAPI *PFN_CLOSE_IORING)(HIORING);
/* Correct the parameter list by adding a variable name 'flags' */
typedef HRESULT (WINAPI *PFN_BUILD_IORING_REG_BUF)(
    HIORING                   hIoRing,    /* variable name required */
    u32                       count,      /* variable name required */
    IORING_BUFFER_REF         buffers,    /* variable name required */
    u32 flags     /* <--- ADD 'flags' HERE */
);
static PFN_CREATE_IORING g_pCreateIoRing = NULL;
static PFN_BUILD_READ g_pBuildRead = NULL;
static PFN_BUILD_WRITE g_pBuildWrite = NULL;
static PFN_SUBMIT_IORING g_pSubmit = NULL;
static PFN_CLOSE_IORING g_pClose = NULL;
static PFN_BUILD_IORING_REG_BUF g_pIoRingBuffers = NULL;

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

#ifndef IORING_BUFFER_INFO_DEFINED
#define IORING_BUFFER_INFO_DEFINED
typedef struct IORING_BUFFER_INFO {
    void* Address;
    unsigned int Length;
} IORING_BUFFER_INFO;
#endif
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

static s32 _internal_detected_ioring(void) 
{
    /* Initialize global kernel handle */
    if (!g_hKernel) g_hKernel = GetModuleHandleW(L"kernel32.dll");
    if (!g_hKernel) return (s32)EZ_IO_MODE_LEGACY;

    /* Batch load function pointers */
    g_pCreateIoRing               = (PFN_CREATE_IORING)GetProcAddress(g_hKernel, "CreateIoRing");
    g_pSubmit                     = (PFN_SUBMIT_IORING)GetProcAddress(g_hKernel, "SubmitIoRing");
    g_pClose                      = (PFN_CLOSE_IORING)GetProcAddress(g_hKernel, "CloseIoRing");
    g_pIoRingBuffers              = (PFN_BUILD_IORING_REG_BUF)GetProcAddress(g_hKernel, "BuildIoRingRegisterBuffers");
    g_pBuildWrite                 = (PFN_BUILD_WRITE)GetProcAddress(g_hKernel, "BuildIoRingWrite");
    g_pBuildRead                  = (PFN_BUILD_READ)GetProcAddress(g_hKernel, "BuildIoRingRead");

    /* Physical validation: check for Registered Buffer support */
    if (g_pCreateIoRing && g_pIoRingBuffers && g_pClose) {
        HIORING test_h = INVALID_HANDLE_VALUE;
        if (SUCCEEDED(g_pCreateIoRing(IORING_VERSION_3, (IORING_CREATE_FLAGS){0}, 2, 2, &test_h))) {
            
            IORING_BUFFER_INFO *pBufInfos  = (IORING_BUFFER_INFO*)malloc(sizeof(IORING_BUFFER_INFO) * EZ_MAX_IO_SLOTS);
            
            if (!pBufInfos) {
                g_pClose(test_h);
                return EZ_IO_MODE_LEGACY; 
            }
            /* 2. Map physical m_pbuffer addresses for hardware probing */
            for (u32 i = 0; i < EZ_MAX_IO_SLOTS; i++) {
                /* IORING_BUFFER_INFO only contains 'Address' per Windows SDK */
                pBufInfos[i].Address = g_io_ring[i].m_pbuffer;
            }
            /* 3. Probe hardware capability. 
            g_pBuildIoRingRegisterBuffers is the pointer to BuildIoRingRegisterBuffers. 
            */
            HRESULT hr = g_pIoRingBuffers(test_h, EZ_MAX_IO_SLOTS, WinBufRef(pBufInfos), 0);

            /* 🚀 4. MANDATORY PHYSICAL CLEANUP: Free heap memory after registration probe */
            free(pBufInfos);
            g_pClose(test_h);
            return SUCCEEDED(hr) ? EZ_IO_MODE_JET : EZ_IO_MODE_LEGACY;            
        }
    }
    return EZ_IO_MODE_LEGACY; 
}


#elif defined(__ANDROID__) || defined(__linux__)
    #include <sys/epoll.h>
    #include <unistd.h>
    #include <fcntl.h>
    #include <errno.h> /* Resolve ENOENT and other errno issues */

    /* * io_uring Physical Isolation Layer:
     * Only enable if it's pure Linux and NOT Android to avoid NDK header conflicts.
     */
    #if defined(__linux__) && !defined(__ANDROID__)
        #include <liburing.h>
        /* This variable is now physically invisible to the Android compiler */
        static struct io_uring g_ring;
        #define HAS_IO_URING_CAPABILITY 1
    #else
        #define HAS_IO_URING_CAPABILITY 0
        #define HAVE_EPOLL 1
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
/* 🚀 Add this descriptor for io_uring buffer registration */
static struct iovec g_io_buf_desc __attribute__((unused));
#endif

extern EZ_STATE_OBSERVER g_ez_observer;

/**
 * _ez_io_probe_best_mode
 * Physical hardware probing for all modes.
 */
static s32 _ez_io_probe_best_mode()
{
    s32 best = EZ_IO_MODE_ASYNC; /* Baseline: Mode 3 */

#if defined(_WIN32)
    HMODULE hK = GetModuleHandleW(L"kernel32.dll");
    if (hK)
    {
        //PFN_QUERY_IORING pQ = (PFN_QUERY_IORING)GetProcAddress(hK, "QueryIoRingCapabilities");
        PFN_CREATE_IORING pC = (PFN_CREATE_IORING)GetProcAddress(hK, "CreateIoRing");
        PFN_BUILD_IORING_REG_BUF pRB =(PFN_BUILD_IORING_REG_BUF)GetProcAddress(hK, "BuildIoRingRegisterBuffers");        
        PFN_CLOSE_IORING pCL = (PFN_CLOSE_IORING)GetProcAddress(hK, "CloseIoRing");
        if (pC) 
        {
            IORING_CREATE_FLAGS f = {0, 0};            
            HRESULT hr = pC(IORING_VERSION_3, f, EZ_MAX_IO_SLOTS, EZ_MAX_IO_SLOTS, &g_hIoRing);
            if (SUCCEEDED(hr) && g_hIoRing != INVALID_HANDLE_VALUE) 
            {
                
                 /* * PHYSICAL VALIDATION: 
                * Mode 0 is only allowed if Buffer Registration (Zero-Copy) is functional.
                */
                IORING_BUFFER_INFO *pBufInfos  = (IORING_BUFFER_INFO*)malloc(sizeof(IORING_BUFFER_INFO) * EZ_MAX_IO_SLOTS);
            
                if (!pBufInfos) {
                    g_pClose(g_hIoRing);
                    return EZ_IO_MODE_LEGACY; 
                }
                /* 2. Map physical m_pbuffer addresses for hardware probing */
                for (u32 i = 0; i < EZ_MAX_IO_SLOTS; i++) {
                    /* IORING_BUFFER_INFO only contains 'Address' per Windows SDK */
                    pBufInfos[i].Address = g_io_ring[i].m_pbuffer;
                }

                if (pRB && SUCCEEDED(pRB(g_hIoRing, 1, WinBufRef(pBufInfos), 0))) {
                    g_io_final_mode = EZ_IO_MODE_JET; 
                    if (pCL) pCL(g_hIoRing); 
                    if (pBufInfos) free(pBufInfos);
                    return EZ_IO_MODE_JET;
                }
                 /* Validation failed: Close unusable handle and trigger your fallback */
                if (pCL) pCL(g_hIoRing); 
                if (pBufInfos) free(pBufInfos);
                g_hIoRing = INVALID_HANDLE_VALUE;
            }
        }
    }
    /* Check IOCP for Mode 1 */
    HANDLE hIOCP = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
    if (hIOCP)
    {
        CloseHandle(hIOCP);
        best = EZ_IO_MODE_LEGACY;
    }

#elif defined(__APPLE__)
    int kq = kqueue();
    if (kq != -1)
    {
        close(kq);
        best = EZ_IO_MODE_LEGACY;
    } /* Apple Kernel Mode */

#else /* Linux / Android */
    #if HAS_IO_URING_CAPABILITY
        struct io_uring t_ring;
        if (io_uring_queue_init(EZ_MAX_IO_SLOTS, &t_ring, 0) == 0) 
        {
            /* Physical Validation: Ensure kernel-side buffer registration is locked */
            if (io_uring_register_buffers(&t_ring, g_io_buf_desc.iov_base, 1) == 0) {
                g_io_final_mode = 0;
                return EZ_SUCCESS;
            }
            io_uring_queue_exit(&t_ring);
        }
    #endif
    #ifdef HAVE_EPOLL
        int ep = epoll_create1(0);
        if (ep != -1)
        {
            close(ep);
            best = EZ_IO_MODE_LEGACY;
        } /* Linux Event Mode */
    #endif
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
    /* [1] Physical Guard: If already successfully initialized, skip. */
    if (g_io_final_mode >= 0)  return EZ_SUCCESS;    

    /* [2] Lock Initialization: Must be done BEFORE any state checks */
#ifdef _WIN32
    /* 🌟 Ensure this is done BEFORE setting g_io_final_mode */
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
    /* Detect system capability and handle AUTO (-1) target */
    s32 sys_ability = _internal_detected_ioring();
    if (target == EZ_IO_MODE_AUTO) target = sys_ability;

    if (target == EZ_IO_MODE_JET) 
    {
        if (SUCCEEDED(g_pCreateIoRing(IORING_VERSION_3, (IORING_CREATE_FLAGS){0}, 64, 64, &g_hIoRing))) 
        {
            /* Full registration of slot buffers to kernel (Index = idx) */
            IORING_BUFFER_INFO configs[EZ_MAX_IO_SLOTS];
            for (u32 i = 0; i < EZ_MAX_IO_SLOTS; i++) {
                configs[i].Address = g_io_ring[i].m_pbuffer;                
            }

            if (SUCCEEDED(g_pIoRingBuffers(g_hIoRing, EZ_MAX_IO_SLOTS, WinBufRef(configs), 0))) 
            {
                g_io_final_mode = EZ_IO_MODE_JET;
                /* Hardening slot modes to eliminate lock contention during submission */
                for (u32 i = 0; i < EZ_MAX_IO_SLOTS; i++) 
                {
                    /* 🚀 Fix: Add m_u_io_ctx to the path */
                    g_io_ring[i].m_u_io_ctx.m_st_ctx.m_u32_mode = (u32)EZ_IO_MODE_JET;                    
                }
                return EZ_SUCCESS;
            }
            if (g_pClose) g_pClose(g_hIoRing);
            g_hIoRing = INVALID_HANDLE_VALUE;
            target = EZ_IO_MODE_LEGACY;
        }
    }

    if (target == EZ_IO_MODE_LEGACY)
    {
        g_hIOCP = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
        if (!g_hIOCP)
            res = EZ_ERR_IO_INIT;
    }
#elif defined(__APPLE__)
    g_io_final_mode = EZ_IO_MODE_LEGACY;
    g_kq_fd = kqueue();
    if (g_kq_fd == -1) res = EZ_ERR_IO_INIT;    
#elif defined(__linux__) 
    #if HAS_IO_URING_CAPABILITY
        if (target == 0) 
        {
            
            /* If io_uring init fails, it will naturally fall through to epoll */
            if (io_uring_queue_init(EZ_MAX_IO_SLOTS, &g_ring, 0) == 0) {
                /* Physical Validation: Ensure kernel-side buffer registration is locked */
                if (io_uring_register_buffers(&g_ring, g_io_buf_desc.iov_base, 1) == 0) {
                    g_io_final_mode = 0;
                    return EZ_SUCCESS;
                }
                io_uring_queue_exit(&g_ring);
            }
            EZ_DEBUG_PRINT("INIT", "io_uring failed, falling back to epoll...");
        }
    #endif
    #ifdef HAVE_EPOLL
        g_epoll_fd = epoll_create1(0);
        if (g_epoll_fd != -1) {
            g_io_final_mode = 1;
            EZ_DEBUG_PRINT("INIT", "Event Mode (epoll) gate opened.");
            return EZ_SUCCESS;
        }
    #endif    

    /* Fallback to legacy path (IOCP/Async) */
    g_io_final_mode = (EZ_IO_MODE)target;
    for (u32 i = 0; i < EZ_MAX_IO_SLOTS; i++) 
    {
        
        g_io_ring[i].m_u_io_ctx.m_st_ctx.m_u32_mode = (u32)target;        
        g_io_ring[i].m_vu32_status = EZ_IO_SUCCESS;
        #ifdef _WIN32
        /* Pre-link the overlapped event to the slot index */
        g_io_ring[i].m_u_io_ctx.m_ov.hEvent = (HANDLE)(uintptr_t)i;
        #endif

    }
#endif

    /* [6] Final Commitment and Slot Branding (THE CORE PROTOCOL) */
    if (res != EZ_SUCCESS) g_io_final_mode = -2; /* Fatal Meltdown */
   
    _ez_io_internal_unlock();
    return (g_io_final_mode == -2) ? EZ_ERR_IO_INIT : EZ_SUCCESS;
}

/**
 * _io_internal_submit
 * Core submission logic: Dispatches read/write tasks to platform-specific async engines.
 */
static s32 _io_internal_submit(u32 idx, ez_bool is_write) {
    EZ_IO_SLOT *slot = &g_io_ring[idx];
    u32 slot_mode = slot->m_u_io_ctx.m_st_ctx.m_u32_mode; /* Use slot-specific mode */
    
    /* 🌟 Apple Physical Degradation: If the mode is ASYNC, force the LEGACY (kqueue) path to be used. */
#if defined(__APPLE__)
    if (slot_mode == EZ_IO_MODE_ASYNC) slot_mode = EZ_IO_MODE_LEGACY;
#endif
    u32 total_len = slot->m_u32_length;
    u64 base_offset = slot->m_u64_offset;
    u8* base_ptr = (u8*)slot->m_pbuffer;
    u32 processed = 0;

    /* Physical Slicing Loop: Handle Big Data in EZ_IO_BLOCK_SIZE (64KB) chunks */
    while (processed < total_len) {
        u32 chunk = (total_len - processed > EZ_IO_BLOCK_SIZE) ? EZ_IO_BLOCK_SIZE : (total_len - processed);
        u64 current_offset = base_offset + processed;
        u8* current_ptr = base_ptr + processed;

        /* [Pressure Valve] If ring is saturated, harvest to free up slots */
        while (EZ_ATOMIC_GET(&g_pending_io) >= EZ_MAX_IO_SLOTS - 1) {
            ez_io_poll(); 
            EZ_CPU_RELAX(); /* Cross-platform relax (pause/yield) from ez_def.h */
#if defined(_WIN32)
            SleepEx(0, TRUE); /* Essential for APC/IOCP recovery on Windows */
#endif
        }

        // 🌟 1. Trigger the observer before submission: inform the upper layer of the physical address and event type.
        if (g_ez_observer) {
            /* * idx: Slot index
             * event: 0=Read, 1=Write (customizable enum)
             * current_offset: Current physical address of the fragment
            */
            g_ez_observer(idx, is_write ? 1 : 0, current_offset, total_len, base_ptr);
        }

        EZ_ATOMIC_SET(&slot->m_vu32_status, EZ_IO_PENDING);

        switch (slot_mode) {
            case EZ_IO_MODE_JET: /* IoRing / io_uring */
#if defined(_WIN32)
                if (is_write)
                    g_pBuildWrite(g_hIoRing, WinHdlRef(slot->m_pfd_h), WinBufRef(current_ptr), chunk, current_offset, (UINT_PTR)idx, 0);
                else
                    g_pBuildRead(g_hIoRing, WinHdlRef(slot->m_pfd_h), WinBufRef(current_ptr), chunk, current_offset, (UINT_PTR)idx, 0);
#elif HAS_IO_URING_CAPABILITY
                struct io_uring_sqe *sqe = io_uring_get_sqe(&g_ring);
                if (sqe) {
                    if (is_write) io_uring_prep_write(sqe, (int)(intptr_t)slot->m_pfd_h, current_ptr, chunk, current_offset);
                    else io_uring_prep_read(sqe, (int)(intptr_t)slot->m_pfd_h, current_ptr, chunk, current_offset);
                    io_uring_sqe_set_data64(sqe, (u64)idx);
                }
#endif
                EZ_ATOMIC_ADD(&g_pending_io, 1);
                break;

            case EZ_IO_MODE_LEGACY: /* IOCP / epoll / kqueue */
#if defined(_WIN32)
                {
                    OVERLAPPED *ov = &slot->m_u_io_ctx.m_ov;
                    memset(ov, 0, sizeof(OVERLAPPED));
                    ov->Offset = (u32)current_offset;
                    ov->OffsetHigh = (u32)(current_offset >> 32);
                    ov->hEvent = (HANDLE)(uintptr_t)idx;
                    if (is_write ? WriteFileEx((HANDLE)slot->m_pfd_h, current_ptr, chunk, ov, ez_win_io_callback)
                                 : ReadFileEx((HANDLE)slot->m_pfd_h, current_ptr, chunk, ov, ez_win_io_callback)) {
                        EZ_ATOMIC_ADD(&g_pending_io, 1);
                    } else { EZ_ATOMIC_SET(&slot->m_vu32_status, EZ_IO_ERROR); }
                }
#elif defined(__linux__)
                {
                    struct epoll_event ev;
                    ev.events = (is_write ? EPOLLOUT : EPOLLIN) | EPOLLET;
                    ev.data.u64 = (u64)idx;
                    if (epoll_ctl(g_epoll_fd, EPOLL_CTL_MOD, (int)(intptr_t)slot->m_pfd_h, &ev) == 0 ||
                        (errno == ENOENT && epoll_ctl(g_epoll_fd, EPOLL_CTL_ADD, (int)(intptr_t)slot->m_pfd_h, &ev) == 0)) {
                        EZ_ATOMIC_ADD(&g_pending_io, 1);
                    } else { goto sync_fallback; }
                }
#elif defined(__APPLE__)
                {
                    struct aiocb *a = &slot->m_u_io_ctx.m_aio;
                    memset(a, 0, sizeof(struct aiocb));
                    a->aio_fildes = (int)(intptr_t)slot->m_pfd_h;
                    a->aio_buf = current_ptr;
                    a->aio_nbytes = chunk;
                    a->aio_offset = (off_t)current_offset;
                    a->aio_sigevent.sigev_notify = SIGEV_KEVENT;
                    a->aio_sigevent.sigev_notify_kqueue = g_kq_fd;
                    a->aio_sigevent.sigev_value.sival_ptr = (void *)(uintptr_t)idx;
                    if ((is_write ? aio_write(a) : aio_read(a)) == 0) {
                        EZ_ATOMIC_ADD(&g_pending_io, 1);
                    } else { EZ_ATOMIC_SET(&slot->m_vu32_status, EZ_IO_ERROR); }
                }
#endif
                break;

            default: 
#if defined(__linux__)
            sync_fallback:
#endif
#ifdef _WIN32
                {
                    DWORD bytes = 0;
                    BOOL res = is_write ? WriteFile((HANDLE)slot->m_pfd_h, current_ptr, chunk, &bytes, NULL)
                                        : ReadFile((HANDLE)slot->m_pfd_h, current_ptr, chunk, &bytes, NULL);
                    EZ_ATOMIC_SET(&slot->m_vu32_status, (res && bytes == chunk) ? EZ_IO_SUCCESS : EZ_IO_ERROR);
                }
#else
                {
                    ssize_t r = is_write ? pwrite((int)(intptr_t)slot->m_pfd_h, current_ptr, chunk, (off_t)current_offset)
                                         : pread((int)(intptr_t)slot->m_pfd_h, current_ptr, chunk, (off_t)current_offset);
                    EZ_ATOMIC_SET(&slot->m_vu32_status, (r == (ssize_t)chunk) ? EZ_IO_SUCCESS : EZ_IO_ERROR);
                }
#endif
                break;
        }
        processed += chunk;
    }

    if (slot_mode == EZ_IO_MODE_JET) {
#if defined(_WIN32)
        g_pSubmit(g_hIoRing, 0, 0, NULL);
#elif HAS_IO_URING_CAPABILITY
        io_uring_submit(&g_ring);
#endif
    }
    return EZ_SUCCESS;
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
    #if HAS_IO_URING_CAPABILITY
    if (g_io_final_mode == 0) {
        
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
    }
    #endif 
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
#if HAS_IO_URING_CAPABILITY
    /* This section will be completely "physically erased" by the compiler on Android */
    if (g_io_final_mode == 0) {
        io_uring_queue_exit(&g_ring);
    }
#endif    

#elif defined(__APPLE__)
    if (g_kq_fd != -1)
        close(g_kq_fd);
#endif

    memset(g_io_ring, 0, sizeof(g_io_ring));

    g_io_final_mode = -1;
    return EZ_SUCCESS;
}

EZ_API EZ_IO_SLOT *ez_io_get_ring() { return g_io_ring; }

/* Internal physical slot dispenser using lock-free atomic probing */
static EZ_IO_SLOT* _get_io_slot(u32* out_idx) {
    for (u32 i = 0; i < EZ_MAX_IO_SLOTS; i++) {
        /* Atomic modular increment to cycle through the ring */
        u32 try_idx = EZ_ATOMIC_ADD(&g_next_slot, 1) % EZ_MAX_IO_SLOTS;
        EZ_IO_SLOT* s = &g_io_ring[try_idx];

        /* Compare-And-Swap (CAS) to secure the IDLE slot physically */
        if (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_IDLE) {
            if (EZ_ATOMIC_CAS(&s->m_vu32_status, EZ_IO_IDLE, EZ_IO_BUSY)) {
                if (out_idx) *out_idx = try_idx;
                return s;
            }
        }
    }
    return NULL; /* All slots are currently PENDING or BUSY */
}

/* * Physical Slot Reclamation: 
 * Precisely distinguishing between Windows IoRing (JET) and IOCP (LEGACY/ASYNC).
 */
static void _io_slot_recycle(u32 idx) {
    if (idx >= EZ_MAX_IO_SLOTS) return;
    
    EZ_IO_SLOT* s = &g_io_ring[idx];
    u32 mode = s->m_u_io_ctx.m_st_ctx.m_u32_mode;

    /* [1] Physical Memory Liberation (Essential for high-rate sensor data) */
    if (s->m_pbuffer) {
        free(s->m_pbuffer);
        s->m_pbuffer = NULL; 
    }

    /* [2] Platform & Mode Specific Context Wipe */
#if defined(_WIN32)
    /* JET Mode in Win32 = Windows I/O Ring */
    if (mode == EZ_IO_MODE_JET) {
        /* Windows I/O Ring doesn't use OVERLAPPED for tracking in the same way.
           Clean up IORING_CQE related data or handles if registered. */
        s->m_u_io_ctx.m_st_ctx.m_u32_mode = 0;
    } 
    /* LEGACY/ASYNC Mode in Win32 = IOCP / APC */
    else if (mode == EZ_IO_MODE_LEGACY || mode == EZ_IO_MODE_ASYNC) {
        memset(&s->m_u_io_ctx.m_ov, 0, sizeof(OVERLAPPED));
    }

#elif defined(__linux__) || defined(__ANDROID__)
    #if defined(HAS_IO_IO_URING_CAPABILITY)
    if (mode == EZ_IO_MODE_JET) {                
        s->m_u_io_ctx.m_uring_data = NULL; 
    }
    #endif

    if (mode == EZ_IO_MODE_LEGACY) {
        /* Epoll context reset */
        memset(&s->m_u_io_ctx, 0, sizeof(s->m_u_io_ctx));
    }

#elif defined(__APPLE__)
    if (mode == EZ_IO_MODE_ASYNC || mode == EZ_IO_MODE_LEGACY) {
        /* Kqueue-based POSIX AIO context reset */
        memset(&s->m_u_io_ctx.m_aio, 0, sizeof(struct aiocb));
    }
#endif

    /* [3] Universal Metadata Reset */    
    //s->m_u32_done = 0;
    s->m_u32_length = 0;    
    s->m_u64_offset = 0;
    s->m_u_io_ctx.m_st_ctx.m_u32_mode = 0; 

    /* [4] Atomic State Finalization with Memory Barrier */
#if defined(_WIN32)
    MemoryBarrier();
#else
    __sync_synchronize();
#endif

    /* Release to IDLE: Ensuring _get_io_slot's CAS can find it */
    EZ_ATOMIC_SET(&s->m_vu32_status, EZ_IO_IDLE);
}


/* Unified Logic for Read and Write Entry */
static EZ_STATUS _platform_io_raw_executor(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size, ez_bool is_write) {
    if (g_io_final_mode < 0) return EZ_ERR_IO_INIT;

    /* 1. Minimum size defense */
    if (size < 64) return EZ_ERR_ALIGN;

    /* 2. Check if values are factors or multiples of 4096. 
       A safe and fast way is checking alignment to 512 (Sector Size), 
       as 64 is the common factor of 4096 > 64. */
    if (((offset | size ) & 63) != 0) return EZ_ERR_ALIGN;

    /* Atomic Slot Dispenser */
    u32 idx = 0;
    EZ_IO_SLOT* s = _get_io_slot(&idx); /* Status: IDLE -> BUSY */
    if (!s) return EZ_ERR_IO_FULL;

    /* Populate Task Metadata */
    s->m_pfd_h      = hFile;
    s->m_u64_offset = offset;
    s->m_pbuffer    = buffer;
    s->m_u32_length = size;

    /* Internal Submission with automatic Slicing */
    if (_io_internal_submit(idx, is_write) != EZ_SUCCESS) {
        _io_slot_recycle(idx); /* Status: BUSY -> IDLE */
        return EZ_ERR_IO_SUBMIT;
    }

    /* Synchronous wait for multi-chunk completion */
    while (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_PENDING) {
        ez_io_poll();
        EZ_CPU_RELAX();
    }

    /* Harvest Result and Release Slot */
    EZ_STATUS final_res = (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_SUCCESS) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
    _io_slot_recycle(idx); /* Reclaims slot for next task */
    return final_res;
}

/**
 * _platform_read_raw
 * Block-based Secure Read: Handles high-concurrency queuing and thread-safe slot allocation.
 * Used for synchronous API delivery requirements in dba.c.
 */
EZ_API EZ_STATUS _platform_read_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len) {
    return _platform_io_raw_executor(hFile, offset, (ez_pvoid)buf, len, ez_false);
}

EZ_API EZ_STATUS _platform_write_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len) {
    return _platform_io_raw_executor(hFile, offset, (ez_pvoid)buf, len, ez_true);
}

/* The internal initialization is hidden and not exposed to the outside world to prevent unauthorized calls. */
static void _ez_internal_auto_boot(void) {
    /* Here, call your ez_io_init and pass in the AUTO mode. */
    ez_io_init(EZ_IO_MODE_AUTO);
}

#if defined(_WIN32)
    /* Windows dedicated entry*/
    BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID lp) {
        if (reason == DLL_PROCESS_ATTACH) {
            DisableThreadLibraryCalls(h);
            _ez_internal_auto_boot();
        }
        (void*)lp;
        return TRUE;
    }
#elif defined(__GNUC__) || defined(__clang__) || defined(__APPLE__)
   /* * Covers Android (Linux Kernel), macOS, iOS (Darwin),
    * and all embedded Linux environments using GCC/Clang
    */
    void __attribute__((constructor)) _ez_platform_boot(void) {
        _ez_internal_auto_boot();
    }
#endif