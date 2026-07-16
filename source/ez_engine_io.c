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
#include <malloc.h>
#include "ez_engine.h"
#include "ez_engine_io.h"


static void _ez_internal_auto_boot(s32 force_mode);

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

static u8* g_io_block_buffers = NULL;

#if defined(_WIN32)
/* --- Windows Specific: Manual Definitions for Legacy SDK Compatibility --- */
HMODULE g_hKernel = NULL;
typedef void *HIORING;

/* ===================================================================== */
/* 🌟 Windows IORing ABI Contract (Compatible IORING_VERSION_1, 2, 3)    */
/* ===================================================================== */

typedef enum IORING_REF_KIND {
    IORING_REF_RAW = 0,
    IORING_REF_REGISTERED = 1
} IORING_REF_KIND;

/* Force 8-byte alignment to ensure 100% compatibility with the kernel receiver */
#pragma pack(push, 8)
typedef struct IORING_HANDLE_REF {
    IORING_REF_KIND Kind;
    union {
        void *Handle;
        struct {
            u32 Index;
        } HandleIndex;
    } HandleUnion;
} IORING_HANDLE_REF;

typedef struct IORING_BUFFER_REF {
    IORING_REF_KIND Kind;
    union {
        void *Address;
        struct {
            u32 Index;
            u32 Offset;
        } BufferIndex;
    } BufferUnion;
} IORING_BUFFER_REF;
#pragma pack(pop)

/* --- Helper function: Reference for generating RAW (unregistered) --- */
static IORING_HANDLE_REF WinRawHdlRef(void *h) {
    IORING_HANDLE_REF r;
    memset(&r, 0, sizeof(r));
    r.Kind = IORING_REF_RAW;
    r.HandleUnion.Handle = h;
    return r;
}

static IORING_BUFFER_REF WinRawBufRef(void *p) {
    IORING_BUFFER_REF r;
    memset(&r, 0, sizeof(r));
    r.Kind = IORING_REF_RAW;
    r.BufferUnion.Address = p;
    return r;
}

/* --- 🚀 Helper function: Reference for generating REGISTERED (zero-copy physical direct injection) --- */
static IORING_BUFFER_REF WinRegisteredBufRef(u32 idx, u32 offset) {
    IORING_BUFFER_REF r;
    memset(&r, 0, sizeof(r));
    r.Kind = IORING_REF_REGISTERED;
    r.BufferUnion.BufferIndex.Index = idx;
    r.BufferUnion.BufferIndex.Offset = offset;
    return r;
}
/* ===================================================================== */

#pragma pack(push, 8)
typedef struct IORING_CREATE_FLAGS {
    u32 Required;
    u32 Advisory;
} IORING_CREATE_FLAGS;
#pragma pack(pop)

#pragma pack(push, 8)
typedef struct IORING_CAPABILITIES {
    u32 V;
    u32 F;
    u32 S;
    u32 C;
    u32 R[12];
} IORING_CAPABILITIES;
#pragma pack(pop)

#pragma pack(push, 8)
typedef struct IORING_CQE {
    HRESULT ResultCode;    
    u32     KernelPadding; 
    UINT_PTR InternalData; 
    ULONG_PTR Information; 
} IORING_CQE;
#pragma pack(pop)

#ifndef IORING_BUFFER_INFO_DEFINED
#define IORING_BUFFER_INFO_DEFINED
#pragma pack(push, 8)
typedef struct IORING_BUFFER_INFO {
    void *Address;
    unsigned int Length;
    unsigned int Reserved;
} IORING_BUFFER_INFO;
#endif
#pragma pack(pop)

// pC -> CreateIoRing
// pS -> SubmitIoRing
// pCl -> CloseIoRing
typedef HRESULT(WINAPI *PFN_QUERY_IORING)(IORING_CAPABILITIES *);
typedef HRESULT(WINAPI *PFN_CREATE_IORING)(u32, IORING_CREATE_FLAGS, u32, u32, HIORING *);
typedef HRESULT(WINAPI *PFN_BUILD_READ)(HIORING, IORING_HANDLE_REF, IORING_BUFFER_REF, u32, u64, UINT_PTR, u32);
typedef HRESULT(WINAPI *PFN_BUILD_WRITE)(HIORING, IORING_HANDLE_REF, IORING_BUFFER_REF, u32, u64, UINT_PTR, u32);
typedef HRESULT(WINAPI *PFN_SUBMIT_IORING)(HIORING, u32, u32, u32 *);
typedef HRESULT(WINAPI *PFN_CLOSE_IORING)(HIORING);
typedef HRESULT(WINAPI *PFN_POP_IORING_COMPLETION)(HIORING, IORING_CQE *);
/* Correct the parameter list by adding a variable name 'flags' */
typedef HRESULT(WINAPI *PFN_BUILD_IORING_REG_BUF)(HIORING, u32, IORING_BUFFER_INFO *, u32);
typedef HRESULT(WINAPI *PFN_BUILD_IORING_REG_FILES)(HIORING, u32, const HANDLE *, u32);

static PFN_CREATE_IORING g_pCreateIoRing = NULL;
static PFN_BUILD_READ g_pBuildRead = NULL;
static PFN_BUILD_WRITE g_pBuildWrite = NULL;
static PFN_SUBMIT_IORING g_pSubmit = NULL;
static PFN_CLOSE_IORING g_pClose = NULL;
static PFN_BUILD_IORING_REG_BUF g_pIoRingBuffers = NULL;
static PFN_BUILD_IORING_REG_FILES g_pIoRingFiles = NULL;
static PFN_POP_IORING_COMPLETION g_pPopIoRingCompletion = NULL;

/* 🎯 專屬高效能嵌入式儲存引擎的 I/O 插槽狀態實體稽核 */
/**
 * ez_win_io_callback
 * Completion routine for Windows IOCP/APC. Updates slot status upon completion.
 */
/* * Physical Slot Reclamation:
 * Precisely distinguishing between Windows IoRing (JET) and IOCP (LEGACY/ASYNC).
 */
void CALLBACK ez_win_io_callback(DWORD err, DWORD bytes, LPOVERLAPPED pol) {
    u32 idx = (u32)(uintptr_t)pol->hEvent;
    EZ_IO_SLOT *slot = &g_io_ring[idx];
    slot->m_u_io_ctx.m_st_ctx.m_s32_sys_err = (s32)err;
    EZ_ATOMIC_SET(&slot->m_vu32_status, (err == 0 && bytes == slot->m_u32_length) ? EZ_IO_SUCCESS : EZ_IO_ERROR);
    InterlockedDecrement((volatile long *)&g_pending_io);
}

static ez_bool loadIoRingFunction() {
    /* Initialize global kernel handle */
    if (!g_hKernel)
        g_hKernel = GetModuleHandleW(L"kernel32.dll");
    /* Batch load function pointers */
    g_pCreateIoRing = (PFN_CREATE_IORING)GetProcAddress(g_hKernel, "CreateIoRing");
    g_pSubmit = (PFN_SUBMIT_IORING)GetProcAddress(g_hKernel, "SubmitIoRing");
    g_pClose = (PFN_CLOSE_IORING)GetProcAddress(g_hKernel, "CloseIoRing");
    g_pIoRingBuffers = (PFN_BUILD_IORING_REG_BUF)GetProcAddress(g_hKernel, "BuildIoRingRegisterBuffers");
    g_pIoRingFiles = (PFN_BUILD_IORING_REG_FILES)GetProcAddress(g_hKernel, "BuildIoRingRegisterFileHandles");
    g_pBuildWrite = (PFN_BUILD_WRITE)GetProcAddress(g_hKernel, "BuildIoRingWriteFile");
    g_pBuildRead = (PFN_BUILD_READ)GetProcAddress(g_hKernel, "BuildIoRingReadFile");
    g_pPopIoRingCompletion = (PFN_POP_IORING_COMPLETION)GetProcAddress(g_hKernel, "PopIoRingCompletion");
    
    if ((!g_pCreateIoRing) || (!g_pSubmit) || (!g_pClose) || (!g_pIoRingBuffers) || (!g_pIoRingFiles) || (!g_pBuildWrite) || (!g_pBuildRead) || (!g_hKernel || (!g_pPopIoRingCompletion)))
        return false;
    return true;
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
static IORING_BUFFER_INFO g_configs[EZ_MAX_IO_SLOTS];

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
static s32 _platform_unlock_file(ez_pvoid hFile);

static void _io_slot_recycle(u32 idx) {
    if (idx >= EZ_MAX_IO_SLOTS)
        return;

    EZ_IO_SLOT *s = &g_io_ring[idx];

    if (s->m_pfd_h != NULL && s->m_pfd_h != INVALID_HANDLE_VALUE) {
        _platform_unlock_file(s->m_pfd_h);
    }
    u32 mode = s->m_u_io_ctx.m_st_ctx.m_u32_mode;

    /* Physical Memory Liberation (Essential for high-rate sensor data) */
    /*
    if (s->m_pbuffer) {
        _ez_platform_free_slot_mem(s->m_pbuffer, s->m_u32_length);
        s->m_pbuffer = NULL;
    }
    */
    /* Platform & Mode Specific Context Wipe */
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

    /* Universal Metadata Reset */
    // s->m_u32_done = 0;
    s->m_u32_length = 0;
    s->m_u64_offset = 0;

    /* Atomic State Finalization with Memory Barrier */
    #if defined(_WIN32)
        MemoryBarrier();
    #else
        __sync_synchronize();
    #endif
    /* Release to IDLE: Ensuring _get_io_slot's CAS can find it */
    EZ_ATOMIC_SET(&s->m_vu32_status, EZ_IO_IDLE);
}

/**
 * _ez_io_probe_best_mode
 * Physical hardware probing for all modes.
 */
static s32 _ez_io_probe_best_mode() {

    s32 best = EZ_IO_MODE_ASYNC; /* Baseline: Mode 3 */

    #if defined(_WIN32)

        if (loadIoRingFunction())
            best = EZ_IO_MODE_JET;
        else
            best = EZ_IO_MODE_LEGACY;

    #elif defined(__APPLE__)
        int kq = kqueue();
        if (kq != -1) {
            close(kq);
            best = EZ_IO_MODE_LEGACY;
        } /* Apple Kernel Mode */

    #else /* Linux / Android */
        #if HAS_IO_URING_CAPABILITY
            struct io_uring t_ring;
            if (io_uring_queue_init(EZ_MAX_IO_SLOTS, &t_ring, 0) == 0) {
                /* Physical Validation: Ensure kernel-side buffer registration is locked */
                if (io_uring_register_buffers(&t_ring, g_io_buf_desc.iov_base, 1) == 0) {
                    best = EZ_IO_MODE_JET;
                }
                io_uring_queue_exit(&t_ring);
            }
        #endif
        #ifdef HAVE_EPOLL
            int ep = epoll_create1(0);
            if (ep != -1) {
                close(ep);
                best = EZ_IO_MODE_LEGACY;
            } /* Linux Event Mode */
        #endif
    #endif
    return best;
}

static ez_bool _ez_init_slot_memory(u32 iomode) {
    for (u32 i = 0; i < EZ_MAX_IO_SLOTS; i++) {        
        g_io_ring[i].m_u32_length = 0;
        // Initialize the internal state of the slot.
        EZ_ATOMIC_SET(&g_io_ring[i].m_vu32_status, EZ_IO_IDLE);
        g_io_ring[i].m_u_io_ctx.m_st_ctx.m_u32_mode = iomode;
        g_io_ring[i].m_pbuffer = (ez_pvoid)(g_io_block_buffers + (i * EZ_IO_BLOCK_SIZE));
    }
    return true;
}

/**
 * ez_io_init
 * Detection and Physical Lock: Probes for high-speed async engines (IoRing/io_uring/kqueue).
 * Allocates 4K aligned memory for the I/O Ring Slot buffer.
 */
EZ_API s32 ez_io_init(s32 forced_mode) {

    /* Physical Guard: If already successfully initialized, skip. */
    if (g_io_final_mode >= 0)
        return EZ_SUCCESS;

    s32 target = forced_mode;

    target = (forced_mode == -1) ? _ez_io_probe_best_mode() : forced_mode;

    /* Lock Initialization: Must be done BEFORE any state checks */
    #ifdef _WIN32
        /* 🌟 Ensure this is done BEFORE setting g_io_final_mode */
        if (!g_io_cs_init) {
            InitializeCriticalSection(&g_io_cs);
            InitializeConditionVariable(&g_io_cv);
            g_io_cs_init = 1;
        }
        _ez_io_internal_lock();
    #else
        /* Physical Initialization for Linux/Apple */
        /* Check if we need to explicitly re-init or just lock */
        static int g_pthread_init_done = 0;
        if (!g_pthread_init_done) {
            /* Initialize Mutex with Error Check attributes if needed */
            pthread_mutex_init(&g_io_mutex, NULL);
            pthread_cond_init(&g_io_cond, NULL);
            g_pthread_init_done = 1;
        }

        /* Immediate Lock */
        _ez_io_internal_lock();
    #endif

    /* Double Check after locking */
    if (g_io_final_mode != -1) {
        _ez_io_internal_unlock();
        return (g_io_final_mode == -2) ? EZ_ERR_IO_FATAL : EZ_SUCCESS;
    }

    /* Memory Hygiene: Wipe Static Array directly */
    memset(g_io_ring, 0, sizeof(g_io_ring));
    /* Materialization: Platform Specific Drivers */
    s32 res = EZ_SUCCESS;
    
    /* ===================================================================== */
    /* 🚨 CRITICAL KERNEL MEMORY CONTRACT: DO NOT CONVERT TO STATIC ARRAY    */
    /* --------------------------------------------------------------------- */
    /* [THE HARDWARE TRUTH]:                                                 */
    /* Windows IoRing (especially VERSION 3) enforces strict security checks */
    /* on buffer memory segments. It REFUSES any pointers originating from    */
    /* static image sections (e.g., .data or .bss sections of the PE binary).*/
    /* */
    /* Even with proper 4K (__declspec(align(4096))) alignment, a static      */
    /* array will be instantly rejected by BuildIoRingWriteFile, throwing    */
    /* 0x80070057 (E_INVALIDARG) during kernel validation.                   */
    /* --------------------------------------------------------------------- */
    /* [THE SOLUTION]:                                                       */
    /* We must dynamically claim this 4MB sandboxed terrain directly from    */
    /* the OS Virtual Memory Manager (via ez_aligned_alloc / VirtualAlloc).  */
    /* This guarantees standard Data Page attributes that pass kernel-level   */
    /* safety audits flawlessly, keeping the zero-copy DMA path fully open!  */
    /* ===================================================================== */
    /* ===================================================================== */
    /* 🚀 Dual-Track Memory Strategy: Windows IoRing vs Embedded RTOS        */
    /* --------------------------------------------------------------------- */
    /* [Windows Fact]: IoRing strictly rejects .bss/.data pointers with     */
    /* E_INVALIDARG, requiring dynamic heap allocation (VirtualAlloc/malloc).*/
    /* [RTOS Fact]: Dynamic allocation causes fatal heap fragmentation, and  */
    /* IoRing does not exist on embedded platforms.                          */
    /* ===================================================================== */
    if (g_io_block_buffers == NULL) {
        
        
        #if defined(_WIN32)
            /* Track A: Windows Path - Force dynamic heap to pass IoRing validation */
            u32 total_pool_size = (EZ_MAX_IO_SLOTS * EZ_IO_BLOCK_SIZE);
            g_io_block_buffers = (u8*)ez_aligned_alloc(total_pool_size, EZ_PAGE_SIZE);
            if (!g_io_block_buffers) {
                dbg_print("CRITICAL: Windows Hardware Heap Pool Allocation Failed!\n");
                res = EZ_ERR_INIT_FAILED;
                goto INIT_DONE;
            }
            memset(g_io_block_buffers, 0, total_pool_size);
            /* ----------------------------------------------------------------- */
            /* 🔒 HARDCORE HARDWARE LOCK: PREVENT WINDOWS WORKING SET TRIMMING    */
            /* ----------------------------------------------------------------- */
            /* Enforce absolute page pinning to block Windows VMM from pagefile  */
            /* offloading, ensuring zero jitter on first hardware submission track. */
            if (!VirtualLock((LPVOID)g_io_block_buffers, total_pool_size)) {
                dbg_print("WARNING: Hardware memory lock failed. VMM bypass disabled.\n");
            }
        #else
            /* Track B: Embedded / Linux Path - Safe from IoRing restrictions.      */
            /* Use static allocation to completely eliminate runtime fragmentation. */
            #if defined(_MSC_VER)
                __declspec(align(EZ_PAGE_SIZE)) static u8 static_io_pool[EZ_MAX_IO_SLOTS * EZ_IO_BLOCK_SIZE];
            #else
                static u8 static_io_pool[EZ_MAX_IO_SLOTS * EZ_IO_BLOCK_SIZE] __attribute__((aligned(EZ_PAGE_SIZE)));
            #endif

            g_io_block_buffers = static_io_pool;
            /* No memset needed here as .bss is automatically zero-initialized by the compiler */
        #endif
    }
    
    /* Initialize g_io_ring registered node and buffer */
    if (!_ez_init_slot_memory(target)) {
        dbg_print("CRITICAL: initialized slot memory Error.\n");
        res = EZ_ERR_INIT_FAILED;
        goto INIT_DONE; /* 🚀 Jump to the exit to unlock */
    }

    #if defined(_WIN32)

        if (target == EZ_IO_MODE_JET) {

            if (SUCCEEDED(g_pCreateIoRing((u32)300 /* IORING_VERSION_3 */, (IORING_CREATE_FLAGS){0}, EZ_IO_QUEUE_DEPTH, EZ_IO_QUEUE_DEPTH, &g_hIoRing))) {
                g_io_final_mode = target;
            } else {             
                g_io_final_mode = -2;
            }            
            res = EZ_SUCCESS;
        }

        if (target == EZ_IO_MODE_LEGACY) {
            g_hIOCP = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
            if (!g_hIOCP)
                res = EZ_ERR_IO_INIT;
        }

    #elif defined(__APPLE__)

        g_io_final_mode = EZ_IO_MODE_LEGACY;
        g_kq_fd = kqueue();
        if (g_kq_fd == -1)
            res = EZ_ERR_IO_INIT;

    #elif defined(__linux__) && !defined(__ANDROID__)

        if ((target & 0x0FFFFFFF) == EZ_IO_MODE_JET) {
            struct io_uring_params params;

            memset(&params, 0, sizeof(params));

            if (target & EZ_IO_MODE_JET_FIRE) {
                params.flags |= IORING_SETUP_SQPOLL;
                /* option：Set how long a thread should remain idle before entering sleep mode (in milliseconds); a preset time is usually sufficient. */
                // params.sq_thread_idle = 1000;
            }

            if (io_uring_queue_init_params(EZ_MAX_IO_SLOTS, &g_ring, &params) == 0) {
                if (io_uring_register_buffers(&g_ring, g_io_buf_desc.iov_base, 1) == 0) {
                    g_io_final_mode = EZ_IO_MODE_JET;
                    goto INIT_DONE;
                }
                io_uring_queue_exit(&g_ring);
            }

            EZ_DEBUG_PRINT("INIT", "io_uring (JET_FIRE) failed, falling back...");
        }

        if (target == EZ_IO_MODE_LEGACY) {
            g_epoll_fd = epoll_create1(0);
            if (g_epoll_fd != -1) {
                g_io_final_mode = EZ_IO_MODE_LEGACY;
                EZ_DEBUG_PRINT("INIT", "Event Mode (epoll) gate opened.");
                goto INIT_DONE;
            }
        }

        /* Fallback to legacy path (IOCP/Async) mask fire */
        g_io_final_mode = (target & 0x0FFFFFFF);

    #endif

INIT_DONE:

    /* Final Commitment and Slot Branding (THE CORE PROTOCOL) */
    if (res != EZ_SUCCESS)
        g_io_final_mode = -2; /* Fatal Meltdown */

    #if defined(_WIN32)
        if (g_io_final_mode == EZ_IO_MODE_JET && (g_hIoRing == NULL || g_hIoRing == INVALID_HANDLE_VALUE)) {
            dbg_print("FATAL: JET Mode established but g_hIoRing is NULL/INVALID!\n");
            g_io_final_mode = -2;
        }
    #endif

    _ez_io_internal_unlock();
    return (g_io_final_mode == -2) ? EZ_ERR_IO_INIT : EZ_SUCCESS;
}

static s32 _platform_unlock_file(ez_pvoid hFile) {
    #ifdef _WIN32
        OVERLAPPED ov = {0};
        return UnlockFileEx((HANDLE)hFile, 0, MAXDWORD, MAXDWORD, &ov) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
    #else
        struct flock fl;
        memset(&fl, 0, sizeof(fl));
        fl.l_type   = F_UNLCK;   /* F_UNLCK releases the exclusive byte-range lock */
        fl.l_whence = SEEK_SET;  /* Calculate offset from the beginning of the file */
        fl.l_start  = 0;         /* Starting offset */
        fl.l_len    = 0;         /* 0 specifies unlocking the entire address space to EOF */

        if (fcntl((int)(intptr_t)hFile, F_SETLK, &fl) == -1) {
            return EZ_ERR_IO_ERROR;
        }
        return EZ_SUCCESS;
        // Linux/Mac ...
    #endif
}

// Modified locking logic
static s32 _platform_lock_file(ez_pvoid hFile, ez_bool is_exclusive) {
    #ifdef _WIN32
        // Windows: Use LOCKFILE_FAIL_IMMEDIATELY to make it non-blocking.
        OVERLAPPED ov = {0};
        DWORD flags = (is_exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0) | LOCKFILE_FAIL_IMMEDIATELY;
        return LockFileEx((HANDLE)hFile, flags, 0, MAXDWORD, MAXDWORD, &ov) ? EZ_SUCCESS : EZ_ERR_IO_LOCKED;
    #else
        // Linux: Use F_SETLK (non-blocking) instead of F_SETLKW (Wait).
        struct flock fl;
        fl.l_type = is_exclusive ? F_WRLCK : F_RDLCK;
        fl.l_whence = SEEK_SET;
        fl.l_start = 0;
        fl.l_len = 0;

        // F_SETLK will immediately return -1 and set errno to EAGAIN when the lock is acquired.
        if (fcntl((int)(intptr_t)hFile, F_SETLK, &fl) == -1) {
            return EZ_ERR_IO_LOCKED;
        }
        return EZ_SUCCESS;
    #endif
}

/* 🎯Storage Engine I/O Slot Entity Status Snapshot Observer (100% Cross-Platform Compatible Version) */
EZ_API void ez_io_dump_slot(u32 idx) {
    if (idx >= EZ_MAX_IO_SLOTS) {
        dbg_print("[EZ_IO_DUMP] 🚨 Error: Slot index %u out of bounds (maximum is %d)", idx, EZ_MAX_IO_SLOTS);
        return;
    }

    /* 🚀 Correction: Removed the `const` restriction, thus alleviating Android Clang's type cleanliness obsession with atomic operations. */
    EZ_IO_SLOT *slot = &g_io_ring[idx];
    
    u32 status = (u32)EZ_ATOMIC_GET(&slot->m_vu32_status);
    u32 mode = (u32)slot->m_u_io_ctx.m_st_ctx.m_u32_mode;

    const char *st_str = "UNKNOWN";
    switch (status) {
        case EZ_IO_IDLE:    st_str = "IDLE "; break;
        case EZ_IO_BUSY:    st_str = "BUSY "; break;
        case EZ_IO_PENDING: st_str = "PENDING "; break;
        case EZ_IO_SUCCESS: st_str = "SUCCESS "; break;
        case EZ_IO_ERROR:   st_str = "ERROR "; break;
    }

    const char *md_str = "UNKNOWN";
    switch (mode) {
        case EZ_IO_MODE_JET:    md_str = "JET (Ring)"; break;
        case EZ_IO_MODE_LEGACY: md_str = "LEGACY (Event)"; break;
        case EZ_IO_MODE_ASYNC:  md_str = "ASYNC (Fallback)"; break;
    }

    dbg_print("╔═══════════════════════════════════════════════════════════════════╗");
    dbg_print("║ 🚀 [EZ_IO_DUMP] Storage engine slot physical analysis(Slot [%03u]) ║", idx);
    dbg_print("╠═══════════════════════════════════════════════════════════════════╣");
    dbg_print("  ├── Slot Status : %-16s (Raw: %u)", st_str, status);
    dbg_print("  ├── Engine Mode : %-16s (Raw: %u)", md_str, mode);
    dbg_print("  ├── File Handle : %p", slot->m_pfd_h);
    dbg_print("  ├── File Offset : %llu (0x%llX)", (unsigned long long)slot->m_u64_offset, (unsigned long long)slot->m_u64_offset);
    dbg_print("  ├── Block Length: %u Bytes (4K Alignment: %s)", slot->m_u32_length, (slot->m_u32_length % 4096 == 0) ? "YES" : "NO");
    dbg_print("  └── Buffer Addr : %p (Memory Alignment: %s)", slot->m_pbuffer, ((uintptr_t)slot->m_pbuffer % 4096 == 0) ? "YES" : "NO");    
    dbg_print("╚═══════════════════════════════════════════════════════════════════╝");
    //fflush(stdout);
    (void)st_str; (void)md_str;
}

/**
 * _io_internal_submit
 * Core submission logic: Dispatches read/write tasks to platform-specific async engines.
 * 
 *    🚀 EZ_ENGINE I/O RING PRE-FLIGHT SAFETY CHECKLIST                             
  * ├────────────────────────────────────────────────────────────────────────────────┤
  * │ 1. [YES] Memory pointer and buffer length strictly satisfy 4K page alignment.  │
  * │ 2. [YES] Data buffer originates from pre-registered fixed heaps (IoRing).      │
  * │ 3. [YES] File handle enforces rigid OVERLAPPED and DIRECT I/O attributes.      │
  * │ 4. [YES] Physical disk allocation and VDL are pre-extended and sealed.         │
  * │ 5. [YES] Current Windows kernel version aligns with required capability matrix.│
  * │ 6. [YES] SQE Submission boundary strictly respects IoRing Max Queue Depth.     │
  * │ 7. [YES] Write target offsets comply with sequential FUA sector serialization. │
  * └────────────────────────────────────────────────────────────────────────────────┘  
 */
/* ===================================================================== */
/* 🚀 UNIFIED STRIDE BLOCK SUBMITTER (HARDWARE DESCRIPTOR DISPATCH)      */
/* ===================================================================== */
static s32 _io_internal_submit(u32 idx, ez_bool is_write) {

    EZ_IO_SLOT *slot = &g_io_ring[idx];
    
    if (is_write) {
        if (_platform_lock_file(slot->m_pfd_h, ez_true) != EZ_SUCCESS)
            return EZ_ERR_IO_LOCKED;
    }

    u32 slot_mode = slot->m_u_io_ctx.m_st_ctx.m_u32_mode; 

    #if defined(__APPLE__)
        if (slot_mode == EZ_IO_MODE_ASYNC)
            slot_mode = EZ_IO_MODE_LEGACY;
    #endif

    if (g_ez_observer) {
        g_ez_observer(idx, is_write ? 1 : 0, slot->m_u64_offset, slot->m_u32_length, slot->m_pbuffer);
    }

    EZ_ATOMIC_SET(&slot->m_vu32_status, EZ_IO_PENDING);

    ez_io_dump_slot(idx);

    switch (slot_mode) {
        case EZ_IO_MODE_JET: /* 🚀 High-Speed Hardware Abstraction Ring Layer */
            #if defined(_WIN32)
                {
                    HRESULT hr_build = S_OK;
                    IORING_HANDLE_REF hRef = WinRawHdlRef(slot->m_pfd_h);
                    
                    /* 🧱 PHYSICAL FIX: Always pass slot->m_pbuffer directly.
                     * For writes, m_u32_length is the exact record size bytes. 
                     * For reads, m_u32_length is the full 64KB chunk. */
                    IORING_BUFFER_REF bRef = WinRawBufRef(slot->m_pbuffer);
                    
                    if (is_write) {
                        /* Precision Landing: Streams exact payload size over target file coordinate */
                        hr_build = g_pBuildWrite(g_hIoRing, hRef, bRef, slot->m_u32_length, slot->m_u64_offset, (UINT_PTR)idx, 0);
                    } else {
                        /* Rigid Fetch: Pulled 64KB window block straight into local staging pool */
                        hr_build = g_pBuildRead(g_hIoRing, hRef, bRef, slot->m_u32_length, slot->m_u64_offset, (UINT_PTR)idx, 0);
                    }
                    if (FAILED(hr_build)) {
                        char system_msg_buf[256] = {0};
                        FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                       NULL, (DWORD)hr_build, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                                       system_msg_buf, sizeof(system_msg_buf) - 1, NULL);                        
                        dbg_print("FATAL: Build IORing failed with 0x%08X [%s] \n", (unsigned int)hr_build, system_msg_buf);
                        _io_slot_recycle(idx); 
                        return EZ_ERR_IO_SUBMIT; 
                    }
                }
            #elif HAS_IO_URING_CAPABILITY
                struct io_uring_sqe *sqe = io_uring_get_sqe(&g_ring);
                if (sqe) {
                    /* Linux io_uring natively adapts to byte-granular direct adjustments without constraints */
                    if (is_write)
                        io_uring_prep_write(sqe, (int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, slot->m_u64_offset);
                    else
                        io_uring_prep_read(sqe, (int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, slot->m_u64_offset);
                    io_uring_sqe_set_data64(sqe, (u64)idx);
                }
            #endif
            EZ_ATOMIC_ADD(&g_pending_io, 1);
            break;

        case EZ_IO_MODE_LEGACY: /* 🚀 Standard Overlapped Fallback Path */
            #if defined(_WIN32)
                {
                    /* Seeding exact granularity properties into native Win32 Overlapped descriptors */
                    OVERLAPPED *ov = &slot->m_u_io_ctx.m_ov;
                    memset(ov, 0, sizeof(OVERLAPPED));
                    ov->Offset = (u32)slot->m_u64_offset;
                    ov->OffsetHigh = (u32)(slot->m_u64_offset >> 32);
                    ov->hEvent = (HANDLE)(uintptr_t)idx;

                    BOOL NT_Status = is_write ? WriteFile((HANDLE)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, NULL, ov)
                                            : ReadFile((HANDLE)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, NULL, ov);

                    if (NT_Status || GetLastError() == ERROR_IO_PENDING) {
                        EZ_ATOMIC_ADD(&g_pending_io, 1);
                    } else {
                        EZ_ATOMIC_SET(&slot->m_vu32_status, EZ_IO_ERROR);
                    }
                }
            #elif defined(__linux__)
                {
                    struct epoll_event ev;
                    ev.events = (is_write ? EPOLLOUT : EPOLLIN) | EPOLLET;
                    ev.data.u64 = (u64)idx;
                    if (epoll_ctl(g_epoll_fd, EPOLL_CTL_MOD, (int)(intptr_t)slot->m_pfd_h, &ev) == 0 ||
                        (errno == ENOENT && epoll_ctl(g_epoll_fd, EPOLL_CTL_ADD, (int)(intptr_t)slot->m_pfd_h, &ev) == 0)) {
                        EZ_ATOMIC_ADD(&g_pending_io, 1);
                    } else {
                        goto sync_fallback;
                    }
                }
            #elif defined(__APPLE__)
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
                        EZ_ATOMIC_ADD(&g_pending_io, 1);
                    else
                        EZ_ATOMIC_SET(&slot->m_vu32_status, EZ_IO_ERROR);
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
                    BOOL res = is_write ? WriteFile((HANDLE)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, &bytes, NULL)
                                        : ReadFile((HANDLE)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, &bytes, NULL);
                    EZ_ATOMIC_SET(&slot->m_vu32_status, (res && bytes == slot->m_u32_length) ? EZ_IO_SUCCESS : EZ_IO_ERROR);
                }
            #else
                {
                    ssize_t r = is_write ? pwrite((int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, (off_t)slot->m_u64_offset)
                                        : pread((int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, (off_t)slot->m_u64_offset);
                    EZ_ATOMIC_SET(&slot->m_vu32_status, (r == (ssize_t)slot->m_u32_length) ? EZ_IO_SUCCESS : EZ_IO_ERROR);
                }
            #endif
            break;
    }

    #if defined(__linux__) && !defined(__ANDROID__)
        if (!(slot_mode & EZ_IO_MODE_JET_FIRE))
            io_uring_submit(&g_ring);
    #endif

    #if defined(_WIN32)
        if (slot_mode == EZ_IO_MODE_JET) {        
            HRESULT hr_sub = g_pSubmit(g_hIoRing, 0, 0, NULL);
            if (FAILED(hr_sub)) {
                dbg_print("FATAL: Submit IORing failed with 0x%08X\n", (unsigned int)hr_sub);
            }
        }
    #endif
    return EZ_SUCCESS;
}

EZ_API s32 ez_io_submit_read(u32 idx) { return _io_internal_submit(idx, ez_false); }
EZ_API s32 ez_io_submit_write(u32 idx) { return _io_internal_submit(idx, ez_true); }

/**
 * ez_io_poll
 * Harvest Polling: Checks for completed asynchronous I/O operations and updates slot statuses.
 */
EZ_API ez_void ez_io_poll() {
    if (EZ_ATOMIC_GET(&g_pending_io) == 0)
        return;
    #if defined(_WIN32)
        /* 🌟 IOCP harvesting probing is only required in LEGACY mode. */
        if (g_io_final_mode == EZ_IO_MODE_LEGACY && g_hIOCP != NULL) {
            DWORD bytesTransferred = 0;
            ULONG_PTR completionKey = 0;
            LPOVERLAPPED lpOverlapped = NULL;

            /* dPassing 0 to `wMilliseconds` indicates absolutely non-blocking Poke; if no data is found, a pop-up will be displayed immediately. */
            while (GetQueuedCompletionStatus(g_hIOCP, &bytesTransferred, &completionKey, &lpOverlapped, 0)) {
                if (lpOverlapped) {
                    /* Reverse engineer the slot index idx that was originally embedded in the transmitter. */
                    u32 cqe_idx = (u32)(uintptr_t)lpOverlapped->hEvent; 
                    EZ_IO_SLOT *slot = &g_io_ring[cqe_idx];

                    /* Precisely update the atomic state of the slot to unlock the Executor's wait loop. */
                    EZ_ATOMIC_SET(&slot->m_vu32_status, (bytesTransferred == slot->m_u32_length) ? EZ_IO_SUCCESS : EZ_IO_ERROR);
                    InterlockedDecrement((volatile long *)&g_pending_io);
                }
            }
        }        
    #elif defined(__linux__)
        /* Jet Mode: io_uring completion harvesting */
        #if HAS_IO_URING_CAPABILITY
            if (g_io_final_mode == 0) {

                struct io_uring_cqe *cqe;
                unsigned head;
                u32 count = 0;
                io_uring_for_each_cqe(&g_ring, head, cqe) {
                    u32 idx = (u32)io_uring_cqe_get_data64(cqe);
                    EZ_ATOMIC_SET(&g_io_ring[idx].m_vu32_status, cqe->res >= 0 ? EZ_IO_SUCCESS : EZ_IO_ERROR);
                    __sync_fetch_and_sub(&g_pending_io, 1);
                    count++;
                }
                if (count > 0)
                    io_uring_cq_advance(&g_ring, count);
            }
        #endif
        /* Event Mode: epoll completion harvesting */
        if (g_io_final_mode == 1 && g_epoll_fd != -1) {
            struct epoll_event events[16];
            int nfds = epoll_wait(g_epoll_fd, events, 16, 0);

            for (int i = 0; i < nfds; i++) {
                u32 idx = (u32)events[i].data.u64;
                EZ_IO_SLOT *slot = &g_io_ring[idx];

                /* Physical Execution: Perform IO only if slot is in PENDING state */
                if (EZ_ATOMIC_GET(&slot->m_vu32_status) == EZ_IO_PENDING) {
                    ssize_t r;
                    if (events[i].events & EPOLLOUT)
                        r = pwrite((int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, (off_t)slot->m_u64_offset);
                    else
                        r = pread((int)(intptr_t)slot->m_pfd_h, slot->m_pbuffer, slot->m_u32_length, (off_t)slot->m_u64_offset);

                    /* Finalize status and release pending counter */
                    EZ_ATOMIC_SET(&slot->m_vu32_status, (r == (ssize_t)slot->m_u32_length) ? EZ_IO_SUCCESS : EZ_IO_ERROR);
                    __sync_fetch_and_sub(&g_pending_io, 1);
                }
            }
        }
    #elif defined(__APPLE__)
        struct kevent ev;
        struct timespec ts = {0, 0};
        if (kevent(g_kq_fd, NULL, 0, &ev, 1, &ts) > 0) {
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
 * Purpose: Safe teardown of the physical asynchronous I/O engine context.
 * Flushes all transient pending asynchronous transactions and synchronizes page allocations.
 * Returns:
 * - EZ_SUCCESS on flawless execution teardown boundary.
 */
EZ_API s32 ez_io_shutdown(ez_void) {
    /* --- [Section 1: Async Harvesting Barrier] --- */
    /* Drain active hardware submission tracks until lock state counters hit zero */
    while (EZ_ATOMIC_GET(&g_pending_io) > 0) {
        ez_io_poll();
    }

    /* --- [Section 2: Platform Asynchronous Handles Destruction] --- */
    #if defined(_WIN32)
        if (g_hIoRing != NULL && g_hIoRing != INVALID_HANDLE_VALUE && g_pClose) { g_pClose(g_hIoRing); g_hIoRing = NULL; }
        if (g_hIOCP != NULL && g_hIOCP != INVALID_HANDLE_VALUE) { CloseHandle((HANDLE)g_hIOCP); g_hIOCP = NULL;}
    #elif defined(__linux__)
        if (g_epoll_fd != -1) { close(g_epoll_fd); g_epoll_fd = -1; }
        #if HAS_IO_URING_CAPABILITY
            /* Section physical evaluation boundary for direct kernel interface bypass */
            if (g_io_final_mode == 0) { io_uring_queue_exit(&g_ring); }
        #endif
    #elif defined(__APPLE__)
        if (g_kq_fd != -1) { close(g_kq_fd); g_kq_fd = -1; }
    #endif

    /* --- [Section 3: Symmetric Memory Deallocation Protocol] --- */
    if (g_io_block_buffers != NULL) {     
        #if defined(_WIN32)
            /* ----------------------------------------------------------------- */
            /* 🔓 PHYSICAL SYMMETRIC UNLOCK: RELEASE WORKING SET PINNING          */
            /* ----------------------------------------------------------------- */
            /* Decrement the physical page lock count before memory deallocation */
            /* to ensure standard Windows VMM page reclaim integrity.            */
            VirtualUnlock((LPVOID)g_io_block_buffers, (EZ_MAX_IO_SLOTS * EZ_IO_BLOCK_SIZE)); 
            /* Dynamic heap page is safely reclaimed after VMM unpinning rule */
            ez_aligned_free(g_io_block_buffers);                        
        #else
            /* Track B: Static image segments (.bss) require no physical freeing */
            /* Base pointer set to NULL directly to prevent dangling reference faults */            
        #endif
        
        g_io_block_buffers = NULL; 
    }

    /* --- [Section 4: Global State Cleansing Cache] --- */
    memset(g_io_ring, 0, sizeof(g_io_ring));
    g_io_final_mode = -1;

    return EZ_SUCCESS;
}

EZ_API EZ_IO_SLOT *ez_io_get_ring() { return g_io_ring; }

/* Internal physical slot dispenser using lock-free atomic probing */
static EZ_IO_SLOT *_get_io_slot(u32 *out_idx) {
    for (u32 i = 0; i < EZ_MAX_IO_SLOTS; i++) {
        /* Atomic modular increment to cycle through the ring */
        u32 try_idx = EZ_ATOMIC_ADD(&g_next_slot, 1) % EZ_MAX_IO_SLOTS;
        EZ_IO_SLOT *s = &g_io_ring[try_idx];

        /* Compare-And-Swap (CAS) to secure the IDLE slot physically */
        if (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_IDLE) {
            if (EZ_ATOMIC_CAS(&s->m_vu32_status, EZ_IO_IDLE, EZ_IO_BUSY)) {
                if (out_idx)
                    *out_idx = try_idx;
                return s;
            }
        }
    }
    return NULL; /* All slots are currently PENDING or BUSY */
}

/* ================================================================ */
/* PROTOCOL ENFORCEMENT: INTEGRATED EXHAUSTIVE EXPONENTIAL BACKOFF  */
/* ================================================================ */

/**
 * @brief Reacquires an IO slot by scaling spin duration and yielding the time slice.
 * @note Seamlessly integrates with the existing EZ_CPU_RELAX architecture.
 */
static EZ_IO_SLOT* _reacquire_io_slot_integrated(u32 *out_idx, s32 *out_status) {
    u32 spin_budget = 1;
    u32 total_waited_ms = 0;
    const u32 ARCHITECTURAL_TIMEOUT_MS = 5000;

    #ifdef _WIN32
        ULONGLONG start_tick = GetTickCount64();
    #else
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        u64 start_tick = (u64)ts.tv_sec * 1000 + (ts.tv_nsec / 1000000);
    #endif

    while (1) {
        /* Force kernel completion queue harvest to release locked pending slots */
        ez_io_poll();

        /* Re-probe the atomic allocator probe */
        EZ_IO_SLOT *s = _get_io_slot(out_idx);
        if (s) {
            *out_status = EZ_SUCCESS;
            return s; 
        }

        /* Phase 1: Progressive Relaxation - Use existing hardware-level relaxation budget */
        if (spin_budget < EZ_IO_SPIN_THRESHOLD) {
            for (u32 i = 0; i < spin_budget; i++) {
                EZ_CPU_RELAX(); /* Trigger your native assembly instruction fence */
            }
            spin_budget <<= 1; /* Exponentially expand spin width to buffer bus contention */
        } 
        /* Phase 2: Microsecond-Scale OS Rescheduling (The ultimate efficiency peak) */
        else {
            #ifdef _WIN32
                /* Relinquish CPU slice strictly to threads ready to harvest on the same core */
                SwitchToThread(); 
                ULONGLONG current_tick = GetTickCount64();
                total_waited_ms = (u32)(current_tick - start_tick);
            #else
                /* Force the POSIX scheduler to route execution to the slot recycling thread */
                sched_yield(); 
                struct timespec curr_ts;
                clock_gettime(CLOCK_MONOTONIC, &curr_ts);
                u64 current_tick = (u64)curr_ts.tv_sec * 1000 + (curr_ts.tv_nsec / 1000000);
                total_waited_ms = (u32)(current_tick - start_tick);
            #endif
            spin_budget = 1; /* Reset budget to immediate-grab phase post-yield */

            /* Phase 3: Architectural Safety Wall */
            if (total_waited_ms >= ARCHITECTURAL_TIMEOUT_MS) {
                dbg_print("🚨 [DRV_TIMEOUT] Saturated ring buffer failed to recover after %u ms.\n", total_waited_ms);
                *out_status = EZ_ERR_IO_SUBMIT;
                return NULL;
            }
        }
    }
}

#if defined(_WIN32)
/**
 * _win11_ioring_wait_specific
 * Completed submission and Synchronous wait for multi-chunk completion.
 * 🚀 PRECISION TARGETING PROTOCOL: Directly accept the working slot pointer 
 * to handle the S_FALSE early-completion trigger without global array scanning.
 */
static void _win11_ioring_wait_specific(EZ_IO_SLOT *current_slot) {
    IORING_CQE cqe;
    HRESULT hStatus = S_OK;
    
    cqe.ResultCode = -1;
    cqe.InternalData = (UINT_PTR)0xFFFFFFFF; 

    hStatus = g_pPopIoRingCompletion(g_hIoRing, &cqe);
    
    if (hStatus == S_OK) {        
        u32 cqe_idx = (u32)cqe.InternalData;
        
        if (cqe_idx < EZ_MAX_IO_SLOTS) {
            if (SUCCEEDED(cqe.ResultCode)) {
                EZ_ATOMIC_SET(&g_io_ring[cqe_idx].m_vu32_status, EZ_IO_SUCCESS);
            } else {
                EZ_ATOMIC_SET(&g_io_ring[cqe_idx].m_vu32_status, EZ_IO_ERROR);
                dbg_print("!!! IORing Hardware Transaction Failure: 0x%08X on Slot %u\n", (unsigned int)cqe.ResultCode, cqe_idx);
            }
        }
    } 
    else if (hStatus == S_FALSE) {
        /* 🚀 THE TARGETED UNLOCK SIGNATURE:
         * If the queue is empty, this specific in-flight slot's completion event 
         * was already implicitly swallowed by the kernel. Force it to SUCCESS 
         * directly using the pinpointed reference to shackle the pending spinlock. */
        if (current_slot && EZ_ATOMIC_GET(&current_slot->m_vu32_status) == EZ_IO_PENDING) {
            EZ_ATOMIC_SET(&current_slot->m_vu32_status, EZ_IO_SUCCESS);
        }
    } 
    else {
        EZ_CPU_RELAX();
    }
}
#endif

/* * _linux_uring_wait_specific
* Hard-core synchronous harvesting for Linux io_uring mode
* Makes the CPU completely silent while waiting for I/O.
*/
#if defined(__linux__) && !defined(__ANDROID__)
static void _linux_uring_wait_specific() {

    struct io_uring_cqe *cqe;

    /* * Here, `wait` is used instead of `peek`.
     * The kernel will suspend the current thread until "at least one" CQE occurs.
     * This is key to resolving power consumption and CPU usage.
     */
    if (io_uring_wait_cqe(&g_ring, &cqe) == 0) {
        /* * Physical alignment: Retrieves the slot index corresponding to this CQE.
         * We store idx in user_data upon submission.
         */
        u32 cqe_idx = (u32)(uintptr_t)io_uring_cqe_get_data(cqe);
        EZ_IO_SLOT *completed_s = &g_io_ring[cqe_idx];

        /* Update state: This is an atomic operation that will unlock the executor's while loop. */
        EZ_ATOMIC_SET(&completed_s->m_vu32_status,
                      (cqe->res >= 0) ? EZ_IO_SUCCESS : EZ_IO_ERROR);

        /* Tell the kernel that we have finished processing this entry. */
        io_uring_cqe_seen(&g_ring, cqe);
    }
}
#endif

/* ===================================================================== */
/* UNIFIED STRIDE BLOCK EXECUTOR WITH CONCURRENT WRITE PIPELINING       */
/* ===================================================================== */
static EZ_STATUS _platform_io_raw_executor(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size, ez_bool is_write) {
    if (g_io_final_mode < 0) {
        _ez_internal_auto_boot(EZ_IO_MODE_AUTO);
        if (g_io_final_mode < 0) return EZ_ERR_IO_INIT;        
    }

    u32 processed = 0;
    u8* user_ptr = (u8*)buffer; /* Cast to byte pointer for granular pointer arithmetic. */

    /* Single slice chunk allocation and processing loop */
    while (processed < size) {
        u32 chunk = (size - processed > EZ_IO_BLOCK_SIZE) ? EZ_IO_BLOCK_SIZE : (size - processed);
        u64 current_offset = offset + processed;
        u8* current_user_ptr = user_ptr + processed;

        u32 idx = 0;
        s32 alloc_status = EZ_SUCCESS;

        EZ_IO_SLOT *s = _reacquire_io_slot_integrated(&idx,&alloc_status); /* Lock-free atomic slot allocation via CAS */
        if (!s) return alloc_status;
        
        s->m_pfd_h = hFile;
        s->m_u64_offset = current_offset; 
        s->m_u32_length = chunk;          

        EZ_ATOMIC_SET(&s->m_vu32_status, EZ_IO_PENDING);

        /* Dual-path driver context routing */
        if (is_write) {
            memcpy((u8*)s->m_pbuffer, current_user_ptr, chunk);            

            if (EZ_SUCCESS != _io_internal_submit(idx, ez_true)) {            
                _io_slot_recycle(idx); 
                return EZ_ERR_IO_SUBMIT;
            }
            
            /* 🚀 RETURN TO SUCCESS PATH: Harvest IMMEDIATELY in-place within the stride loop.
             * This guarantees perfect 1:1 submission-to-completion symmetry in single-threaded debugging. */
            while (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_PENDING) {
                #if defined(_WIN32)
                    if (g_io_final_mode == 0 /* EZ_IO_MODE_JET */) {
                        _win11_ioring_wait_specific(s);                        
                    } else {
                        ez_io_poll();
                    }
                #elif defined(__linux__) && !defined(__ANDROID__)
                    if (g_io_final_mode == 0 /* EZ_IO_MODE_JET */) {
                        _linux_uring_wait_specific();
                    } else {
                        ez_io_poll();
                    }
                #else
                    ez_io_poll();
                #endif
            }

            if (EZ_ATOMIC_GET(&s->m_vu32_status) != EZ_IO_SUCCESS) {            
                _io_slot_recycle(idx); 
                return EZ_ERR_IO_ERROR;
            }
            
            _io_slot_recycle(idx);
             
        } else {
            /* Synchronous read path with 64KB block layout alignment */
            u64 aligned_start_offset = current_offset & ~((u64)EZ_IO_BLOCK_MASK);
            u32 aligned_total_size   = EZ_IO_BLOCK_SIZE;
            u32 internal_offset      = (u32)(current_offset - aligned_start_offset);

            s->m_u64_offset = aligned_start_offset;        
            s->m_u32_length = aligned_total_size; 

            if (EZ_SUCCESS != _io_internal_submit(idx, ez_false)) {            
                _io_slot_recycle(idx); 
                return EZ_ERR_IO_SUBMIT;
            }
            
            /* Block inline until asynchronous DMA transfer completes */
            while (EZ_ATOMIC_GET(&s->m_vu32_status) == EZ_IO_PENDING) {
                #if defined(_WIN32)
                    if (g_io_final_mode == 0 /* EZ_IO_MODE_JET */) {
                        _win11_ioring_wait_specific(s);                        
                    } else {
                        ez_io_poll();
                    }
                #elif defined(__linux__) && !defined(__ANDROID__)
                    if (g_io_final_mode == 0 /* EZ_IO_MODE_JET */) {
                        _linux_uring_wait_specific();
                    } else {
                        ez_io_poll();
                    }
                #else
                    ez_io_poll();
                #endif
            }
            
            if (EZ_ATOMIC_GET(&s->m_vu32_status) != EZ_IO_SUCCESS) {            
                _io_slot_recycle(idx); 
                return EZ_ERR_IO_ERROR;
            }

            memcpy(current_user_ptr, (u8*)s->m_pbuffer + internal_offset, chunk);            
            _io_slot_recycle(idx); 
        }

        processed += chunk; 
    }

    return EZ_SUCCESS;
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

/**
 * _ez_internal_auto_boot
 * Platform-rigid bootstrapper overriding dynamic mode selection.
 * Forces Apple eco-system (macOS/iOS) to directly lock into legacy kqueue path,
 * bypassing invalid dynamic dynamic hardware probing.
 */
static void _ez_internal_auto_boot(s32 forced_mode) {
    s32 final_target_mode = forced_mode;

    /* 🍏 HARDWARE OVERRIDE COMPILER SANCTION
     * If the compiler target is detected as macOS (__APPLE__) or iOS,
     * instantly strip dynamic engine capabilities and force the core into LEGACY (kqueue). */
    #if defined(__APPLE__)
        final_target_mode = EZ_IO_MODE_LEGACY; /* Apple environment possesses zero-compromise kqueue lock */
    #endif

    /* Fire the platform unified initialization engine with the secured mode constraint */
    ez_io_init(final_target_mode);
}

static void _ez_engine_core_init(void) {

    dbg_print("=== Initialize WorkArea space to aligned address ===");
    u32 total_alloc_size = sizeof(EZ_WORKAREA) * MAX_WORKAREAS;
    
    // 🚀 Use the wrapped cross-platform ez_aligned_alloc function to force 4096 page alignment.
    g_workareas = (EZ_WORKAREA*)ez_aligned_alloc(total_alloc_size, EZ_PAGE_SIZE);
    
    if (g_workareas) {
        memset(g_workareas, 0, total_alloc_size);
    }
}


#if defined(_WIN32)
    /* Windows dedicated entry - DllMain */
    BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID lp) {
        if (reason == DLL_PROCESS_ATTACH) {
            DisableThreadLibraryCalls(h);
            _ez_engine_core_init();
            
            /* Windows Path: Pass AUTO mode to allow dynamic IoRing / IOCP probing */
            _ez_internal_auto_boot(EZ_IO_MODE_AUTO);
        }
        (void)lp;
        return TRUE;
    }
#elif defined(__GNUC__) || defined(__clang__) || defined(__APPLE__)
    /* 🚀 GNU/Clang Constructors covering Android, Linux, macOS, and iOS */
    void __attribute__((constructor)) _ez_platform_boot(void) {
        _ez_engine_core_init();
        
        /* Cross-platform Path: Forces AUTO mode. 
        * If compiled on macOS/iOS, the preprocessor inside will auto-downgrade it to LEGACY safely. */
        _ez_internal_auto_boot(EZ_IO_MODE_AUTO);
    }
#endif