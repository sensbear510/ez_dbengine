#pragma once

#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <ez_debug.h>
#include <ez_utf8.h>

/* --- Platform Headers and Type Definitions --- */
#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #include <windows.h>
    #ifndef IORING_VERSION_1
    #define IORING_VERSION_1 1
    #endif

    #ifndef IORING_VERSION_2
    #define IORING_VERSION_2 2
    #endif

    #ifndef IORING_VERSION_3
    #define IORING_VERSION_3 3
    #endif
    
    /**
     * Windows 64-bit Atomic Operations Mapping
     * Must use Interlocked...64 for 64-bit integers (u64 / uint64_t)
     */
    #define __sync_fetch_and_add(ptr, val) InterlockedExchangeAdd((LONG64 volatile*)(ptr), (LONG64)(val))

/* 32-bit Specific Intrinsics */
    #define EZ_ATOMIC_ADD32(ptr, val) InterlockedExchangeAdd((long volatile*)(ptr), (long)(val))
    #define EZ_ATOMIC_GET32(ptr)      InterlockedCompareExchange((long volatile*)(ptr), 0, 0)
    #define EZ_ATOMIC_SET32(ptr, val) InterlockedExchange((long volatile*)(ptr), (long)(val))
    #define EZ_ATOMIC_CAS32(ptr, old_val, new_val) \
        (InterlockedCompareExchange((volatile LONG*)(ptr), (LONG)(new_val), (LONG)(old_val)) == (LONG)(old_val))

    /* 64-bit Specific Intrinsics */
    #define EZ_ATOMIC_ADD64(ptr, val) InterlockedExchangeAdd64((LONG64 volatile*)(ptr), (LONG64)(val))
    #define EZ_ATOMIC_GET64(ptr)      InterlockedCompareExchange64((LONG64 volatile*)(ptr), 0, 0)
    #define EZ_ATOMIC_SET64(ptr, val) InterlockedExchange64((LONG64 volatile*)(ptr), (LONG64)(val))
    #define EZ_ATOMIC_CAS64(ptr, old_val, new_val) \
        (InterlockedCompareExchange64((LONG64 volatile*)(ptr), (LONG64)(new_val), (LONG64)(old_val)) == (LONG64)(old_val))

    /* Smart Type-Generic Wrapper (Automatically dispatches based on target variable width) */
    #define EZ_ATOMIC_ADD(ptr, val) \
        (sizeof(*(ptr)) == 8 ? EZ_ATOMIC_ADD64(ptr, val) : (u64)EZ_ATOMIC_ADD32(ptr, val))

    #define EZ_ATOMIC_SUB(ptr, val) \
        (sizeof(*(ptr)) == 8 ? EZ_ATOMIC_ADD64(ptr, -(LONG64)(val)) : (u64)EZ_ATOMIC_ADD32(ptr, -(long)(val)))

    #define EZ_ATOMIC_GET(ptr) \
        (sizeof(*(ptr)) == 8 ? EZ_ATOMIC_GET64(ptr) : (u64)EZ_ATOMIC_GET32(ptr))

    #define EZ_ATOMIC_SET(ptr, val) \
        (sizeof(*(ptr)) == 8 ? EZ_ATOMIC_SET64(ptr, val) : (u64)EZ_ATOMIC_SET32(ptr, val))

    #define EZ_ATOMIC_CAS(ptr, old_val, new_val) \
        (sizeof(*(ptr)) == 8 ? EZ_ATOMIC_CAS64(ptr, old_val, new_val) : EZ_ATOMIC_CAS32(ptr, old_val, new_val))

#else
    /**
     * Linux / POSIX Configuration
     * _GNU_SOURCE must be defined before includes to enable advanced IO and string functions.
     */
    #ifndef _GNU_SOURCE
        #define _GNU_SOURCE
    #endif
    #include <string.h>    /* Home of strtok_r and strdup */
    #include <pthread.h>
    #include <fcntl.h>
    #include <sys/types.h>  
    #include <sys/stat.h>
    #include <unistd.h>
    #include <stdarg.h>     /* Required for va_list support on Linux */

    /**
     * POSIX / GCC Atomic Mapping
     * Maps Windows-style handles and atomics to GCC built-ins.
     */
    #define INVALID_HANDLE_VALUE ((ez_pvoid)-1)
    
    #if !defined(__EMSCRIPTEN__) && !defined(ssize_t)
        #define ssize_t long     
    #endif
    
    
    #define EZ_ATOMIC_ADD(ptr, val)  __sync_fetch_and_add(ptr, val)
    #define EZ_ATOMIC_SUB(ptr, val)  __sync_fetch_and_sub(ptr, val)
    #define EZ_ATOMIC_GET(ptr)       __sync_val_compare_and_swap(ptr, 0, 0)
    #define EZ_ATOMIC_SET(ptr, val)  __sync_lock_test_and_set(ptr, val)
    #define EZ_ATOMIC_CAS(ptr, old_val, new_val) __sync_bool_compare_and_swap(ptr, old_val, new_val)        
    #define strtok_s(buf, delim, context) strtok_r(buf, delim, context)
    #define _strdup(s) strdup(s)    
#endif

/* Physical CPU pipeline relax to prevent 100% usage during spin-wait */
#if defined(_MSC_VER)
    #include <intrin.h>
    #define EZ_CPU_RELAX() YieldProcessor() 
#elif defined(__i386__) || defined(__x86_64__)
    #define EZ_CPU_RELAX() __asm__ __volatile__("pause")
#elif defined(__arm__) || defined(__aarch64__)
    #define EZ_CPU_RELAX() __asm__ __volatile__("yield")
#else
    #define EZ_CPU_RELAX() ((void)0)
#endif

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4200) /* Disable zero-length array warnings for flexible members */
#endif

#ifndef EZ_NULL
    #ifdef __cplusplus
        #define EZ_NULL 0
    #else
        #define EZ_NULL ((void *)0)
    #endif
#endif

/** * Standardized Data Types 
 */
typedef uint8_t   u8;    typedef int8_t    s8;
typedef uint16_t  u16;   typedef int16_t   s16;
typedef uint32_t  u32;   typedef int32_t   s32;
typedef uint64_t  u64;   typedef int64_t   s64;
typedef float     f32;   typedef double    f64;
typedef bool      ez_bool;
typedef volatile u32 vu32;
typedef vu32* pvu32;

typedef char           ez_char;    
typedef unsigned char  ez_u8;      
typedef char           ez_utf8;    
typedef void*          ez_pvoid;         
typedef const void*    ez_pcvoid;  
typedef void           ez_void;
typedef char*          ez_pchar;
typedef const char*    ez_pcstr; 

typedef u8* ez_pstr;

#if defined(_WIN32)
    #define FMT_U64 "llu"  
    #define FMT_S64 "lld"
    #define FMT_X64 "llx"  
#else
    #define FMT_U64 "lu"   
    #define FMT_S64 "ld"
    #define FMT_X64 "lx"
#endif

#define ez_true  1
#define ez_false 0

/**
 * Cross-platform Static Assertions
 * Prevents compilation if structure sizes do not match the physical engine blueprint.
 */
#ifdef ez_static_assert
    #undef ez_static_assert
#endif

#if defined(_MSC_VER)
    #define ez_static_assert(expr, msg) static_assert(expr, msg)
#else
    /* GCC/Clang trick: Declares an array with negative length if the expression is false */
    #define ez_static_assert(expr, msg) \
        typedef char ez_p_assert_##__LINE__[(expr) ? 1 : -1]
#endif

/**
 * Compiler Attribute Definitions
 */
#if defined(_MSC_VER)
    #define EZ_UNUSED          
    #define EZ_ATTR_UNUSED     
#elif defined(__GNUC__) || defined(__clang__)
    #define EZ_UNUSED          __attribute__((unused))
    #define EZ_ATTR_UNUSED     __attribute__((unused))
#else
    #define EZ_UNUSED
    #define EZ_ATTR_UNUSED
#endif

// #define EZ_HLS_BOOST  1

/* --- Cross-platform 4K physical memory alignment allocator with stack alignment --- */
#if defined(_WIN32)
    #include <malloc.h>
    #define ez_aligned_alloc(size, align) _aligned_malloc((size), (align))
    #define ez_aligned_free(ptr)          _aligned_free((ptr))
    #define EZ_PAGE_ALIGNED               __declspec(align(4096))
#else
    #include <stdlib.h>
    static inline void* ez_aligned_alloc(size_t size, size_t alignment) {
        void* ptr = NULL;
        if (posix_memalign(&ptr, alignment, size) != 0) return NULL;
        return ptr;
    }
    #define ez_aligned_free(ptr)          free((ptr))
    #define EZ_PAGE_ALIGNED               __attribute__((aligned(4096)))
#endif

/**
 * Memory Alignment (Packing)
 * Ensures strict binary compatibility across different compilers/architectures.
 */
#if defined(_MSC_VER)
    #define EZ_PACKED_START __pragma(pack(push, 1))
    #define EZ_PACKED_END   __pragma(pack(pop))
    #define EZ_ATTR_PACKED  
#else
    #define EZ_PACKED_START _Pragma("pack(push, 1)")
    #define EZ_PACKED_END   _Pragma("pack(pop)")
    #define EZ_ATTR_PACKED  __attribute__((packed))    
#endif

/* 24-Byte BLOB Physical Dual-Rail Pointer (for Type 'B' AI Mega Payloads) */
EZ_PACKED_START
typedef struct {
    u64 blob_offset;       /* Entity Offset within an entity LBA or .ezb file */
    u32 logical_length;    /* Actual data length (for AI model reconstruction) */
    u32 physical_length;   /* Physical alignment length (length fed to io_uring) */
    u32 file_sequence;     /* File number (1 represents _001.ezb, 0 represents Boost Mode LBA passthrough) */
    u32 flags;             /* Control flags (reserved) */
} EZ_ATTR_PACKED EZ_BLOB_PTR;
EZ_PACKED_END   

typedef uintptr_t ez_addr;  /* Numeric representation of memory addresses */

/**
 * Pointer Arithmetic Helper
 * Bypasses packed-member-alignment warnings on GCC by calculating offsets via numeric address.
 */
#if defined(_MSC_VER)
    #define EZ_GET_H_POOL(wa) ((ez_pvoid*)(wa)->_runtime_res)
#else    
    #define EZ_GET_H_POOL(wa) \
        ((ez_pvoid*)((ez_addr)(wa) + offsetof(EZ_WORKAREA, _runtime_res)))    
#endif

/**
 * Handle Validation Macro
 * Verifies the incoming u64 digital fingerprint against the WorkArea's live FDT hash.
 */
#define EZ_VALID_FDT_HANDLE(check_h, wa) \
    ((ez_bool)((check_h) != EZ_INVALID_HASH && \
               (check_h) == _ez_internal_compute_fdt_hash(wa)))

typedef void (*EZ_CAST_FUNC)(char* dest, const void* val, unsigned int len, unsigned int dec);

#define EZ_FILED_NAME_SIZE  52
/**
 * EZ_FIELD_NODE (32 Bytes)
 * Defines the physical metadata for a single database field.
 */
EZ_PACKED_START
typedef struct EZ_ATTR_PACKED {
    ez_char name[EZ_FILED_NAME_SIZE];   /* Field name (UTF-8) */
    u8      type;       /* Data type: 'C','N','D','L','I','M','B' */
    u32     len;        /* Physical length */
    u8      dec;        /* Decimal places */
    u8      storage;    /* 0: Inline, 1: Remote storage */
    u32     offset;     /* Start offset within the 104B data segment */
    u8      zbf_sequence; /* Physical padding to ensure 32B size */
} EZ_ATTR_PACKED EZ_FIELD_NODE;
EZ_PACKED_END

#define EZ_FIELD_NODE_SIZE 64
ez_static_assert(sizeof(EZ_FIELD_NODE) == EZ_FIELD_NODE_SIZE, "NODE_SIZE_MUST_BE_64");

/**
 * EZ_TAG_INFO (128 Bytes)
 * Metadata for Index Tags. Vital for maintaining Page 1 header integrity.
 */
EZ_PACKED_START
typedef struct {
    ez_char tag_name[64];      /* Expanded tag name space */
    
    u32     key_len;           /* Total length of composite key */
    u32     key_type;          /* Indexing algorithm type */
    u64     root_ptr;          /* Pointer to B-Tree root */

    u64     node_count;        /* Total node count in index */
    u32     is_descending;     /* Sorting direction flag */
    u32     h_slot;            /* Target dispatch slot for IO control */

    u32     field_offsets[8];  /* Offsets for up to 8 composite fields */
    u32     field_lens[8];     /* Lengths for up to 8 composite fields */
    u8      field_count;       /* Actual count of fields in index */
    u8      is_unique;         /* 🟢 0: Allow Duplicates, 1: Enforce Unique Key */
    u8      _final_pad[94];     /* Padding for 128B alignment */
} EZ_ATTR_PACKED EZ_TAG_INFO;
EZ_PACKED_END   

#define EZ_TAG_INFO_SIZE 256

ez_static_assert(sizeof(EZ_TAG_INFO) == EZ_TAG_INFO_SIZE, "TAG_INFO_MUST_BE_256_BYTES");

/**
 * Header Physical Space Audit
 */
#define EZ_PAGE_SIZE            4096
#define EZ_IO_BLOCK_SIZE        65536
#define EZ_IO_BLOCK_MASK        (EZ_IO_BLOCK_SIZE - 1)
#define EZ_MAX_RECORD_SIZE      EZ_IO_BLOCK_SIZE
#define EZ_META_SIZE            24      /* Fixed Hidden Header: _hash(8) + _row(8) + _link(8) */

#define EZ_HEADER_BASE_SIZE     40   /* magic(4)+rec(4)+total(8)+ptr(8)+hash(4)+count(4)+flags(4)+pad(4) */
#define EZ_TAG_POOL_SIZE        2048 /* 8 Tags * 256B */
#define EZ_MAX_FDT_NODES        94   /* Field definition limit for 8192B alignment */
#define EZ_FDT_NODE_SIZE        64 
#define EZ_FDT_POOL_SIZE        (EZ_MAX_FDT_NODES * EZ_FDT_NODE_SIZE) // 94X64 =  6016
#define EZ_HASH_KEY_SIZE        8                                    
#define EZ_MAX_TAGS             8
#define EZ_MAX_IO_SLOTS         64
#define EZ_NO_TAGS_MOUNT        -1
#define EZ_H_POOL_SIZE          64

/* ===================================================================== */
/* 🚀 HYBRID SPIN-LOCK CONSTANTS (KERNEL-LEVEL TUNING CONFIGURATION)     */
/* ===================================================================== */
/**
 * Maximum micro-spinning iterations before yielding the CPU time quantum.
 * Aligned with PCIe Gen4/Gen5 NVMe completion queue latencies to digest 
 * overlapping Page 0 writes entirely in user-space without thread context switches.
 */
#define EZ_IO_SPIN_THRESHOLD    100
/** Dynamic IO Macros */
#define EZ_RECORD_SIZE_BY(wa)      ((wa)->rec_size)
#define EZ_FINGERPRINT_SIZE_BY(wa) ((wa)->rec_size - 8)
#define EZ_RECORD_OFFSET(wa, n)    ((u64)(wa)->data_start_ptr + (((u64)(n) - 1) * (u64)(wa)->rec_size))
#define EZ_DATA_SIZE_BY(wa)        (EZ_RECORD_SIZE_BY(wa) - EZ_META_SIZE)

#define EZ_HEADER_FINAL_PAD   (EZ_IO_BLOCK_SIZE - EZ_HEADER_BASE_SIZE - EZ_TAG_POOL_SIZE - EZ_FDT_POOL_SIZE)


/* --- Physical Sector Alignment --- */
/* Universal 4K base for sector-aligned DMA I/O */
#define EZ_IO_SECTOR_SIZE   512
#define EZ_SECTOR_MASK (EZ_IO_SECTOR_SIZE - 1)

#define EZ_ALIGN_BYTE       8

#if defined(_MSC_VER)
    #define EZ_ALIGN8 __declspec(align(8))
    #define EZ_ALIGN512 __declspec(align(512))
#else
    #define EZ_ALIGN8 __attribute__((aligned(8)))
    #define EZ_ALIGN512 __attribute__((aligned(512)))
#endif

/**
 * EZ_HEADER 
 * Physical calibration for Page 0 alignment.
 */
EZ_PACKED_START
typedef EZ_ALIGN8 struct {
    u32 magic;             /* 0x00464245 */
    u32 rec_size;          /* Typically locked at 128 */
    u64 total_records;     
    u64 delete_records;
    f32 pack_threshold;    /* = delete_records / total_records */
    u32 pack_min_garbage;  /* minimize of repack in deleted records count */
    u64 data_start_ptr;    /* Fixed at 4096 */
    u32 schema_hash;       
    u32 field_count;       /* Physical field counter */
    u32 flags;             /* Dirty flags */
    u32 _reserved_align;    
    EZ_TAG_INFO inline_tags[EZ_MAX_TAGS]; /* 8 Index tags (1024B) */
    EZ_FIELD_NODE fdt_pool[EZ_MAX_FDT_NODES]; /* 94 Field nodes (6016B) */
    ez_char dbname[64];    /* ebf name */
} EZ_ATTR_PACKED EZ_HEADER;
EZ_PACKED_END

ez_static_assert(sizeof(EZ_HEADER) % 8 == 0, "EZ_HEADER size must be 8-byte aligned!");


/**
 * Result Set (64-bit Boundary)
 */
EZ_PACKED_START
typedef struct {
    ez_pvoid data_ptr;     /* Memory start (malloced) */
    u32      actual_count; /* Total matched records */
    u32      total_bytes;  /* Total byte size */
    u32      reserved;     /* Alignment padding */
} EZ_ATTR_PACKED EZ_RESULT_SET;
EZ_PACKED_END

/**
 * EZ_WORKAREA (Lightweight Logical Control Workspace)
 * 🚀 Fully optimized to align perfectly on an 8-byte CPU grid under pack(1).
 * Eliminates misaligned memory access penalties for 64-bit pointers and integers.
 */

typedef struct {
    EZ_HEADER header;           /* Offset: 0 | Size: 8104 Bytes (Perfect 8B aligned) */
    
    struct EZ_ATTR_PACKED {
        ez_pvoid  hFile;        /* Offset: 8104 | Size: 8B */
        ez_pvoid  hIndex;       /* Offset: 8112 | Size: 8B */
        ez_pvoid  hRing;        /* Offset: 8120 | Size: 8B (Moved up for alignment) */
        u32       io_mode;      /* Offset: 8128 | Size: 4B */
        u32       _io_pad;      /* Offset: 8132 | Size: 4B (Explicit 8B alignment pad) */
    } io;                       /* Total Size: 32 Bytes (Perfect 8B aligned) */
    
    u64       data_start_ptr;   /* Offset: 8136 | Size: 8B */
    u64       total_recs;       /* Offset: 8144 | Size: 8B */
    u64       current_rec;      /* Offset: 8152 | Size: 8B */
    u32       rec_size;         /* Offset: 8160 | Size: 4B */
    s32       current_order;    /* Offset: 8164 | Size: 4B */
    
    ez_bool   eof;              /* Offset: 8168 | Size: 1B */
    ez_bool   bof;              /* Offset: 8169 | Size: 1B */
    ez_bool   found;            /* Offset: 8170 | Size: 1B */
    u8        _bool_pad[5];     /* Offset: 8171 | Size: 5B (Aligns the next member to 8B boundary) */
    
    u8        _runtime_res[64]; /* Offset: 8176 | Size: 64B */    
    
} EZ_WORKAREA;                  /* sizeof() = 8320 */


/* Rigorous static assertion checking to ensure no alignment regressions */
ez_static_assert(sizeof(EZ_WORKAREA) % 8 == 0, "EZ_WORKAREA must be 8-byte aligned!");

/**
 * EZ_WORKTABLE Slot (32 Bytes)
 * Maps fingerprints to physical WorkArea pointers. Thread-safe for FFI.
 */
EZ_PACKED_START
typedef struct EZ_ATTR_PACKED {
    u64          m_fdthandle;   /* Digital DNA Fingerprint */
    ez_pvoid     m_pwork;       /* Pointer to 8KB WorkArea */
    u32          m_ref_count;   /* Reference counter for FFI safety */
    u32          reserved;      
    u8           padding[8];    /* Cache line pollution prevention */
} EZ_ATTR_PACKED EZ_WORKTABLE;
EZ_PACKED_END

ez_static_assert(sizeof(EZ_WORKTABLE) == 32, "WORKTABLE_MUST_BE_32_BYTES");

typedef int32_t EZ_STATUS;
#define EZ_SUCCESS             0

/** File and Header Errors */
#define EZ_ERR_MAGIC        -100  /* Format mismatch (Not EBF/EDX) */
#define EZ_ERR_VERIFY       -112  /* 16B Hidden Header Hash failure */
#define EZ_ERR_SCHEMA       -113  /* Schema length or definition error */
#define EZ_ERR_NOT_FOUND    -104  /* File or seek target not found */
#define EZ_ERR_PARAM        -106  /* Parameter conversion error */
#define EZ_ERR_INVALID_FIELD -112 /* Parse field name not exists */

/** Memory and Alignment Errors */
#define EZ_ERR_ALIGN        -103  /* 128B or 4K boundary alignment error */
#define EZ_ERR_MALLOC       -107  /* Memory allocation failure */
#define EZ_ERR_INVALID_WA   -101 /* Invalid WorkArea (Not opened) */

/** IO Engine Errors */
#define EZ_ERR_IO_INIT      -105  /* Async engine initialization failed */
#define EZ_ERR_IO_FATAL     -108 
#define EZ_ERR_IO_OPEN      -119
#define EZ_ERR_IO_WRITE     -109
#define EZ_ERR_IO_SUBMIT    -102  /* Slot submission failed */
#define EZ_ERR_IO_ERROR     -110  /* Physical disk IO error */
#define EZ_ERR_IO_PENDING   -111  /* Slot busy/Pending */
#define EZ_ERR_IO_FULL      -114  /* Slot Full */
#define EZ_IO_BUSY          -115  /* I*/
#define EZ_ERR_IO_LOCKED    -116  /* Writing IO block error */
#define EZ_ERR_INIT_FAILED  -117  /* IORing buffer registered failed*/
#define EZ_ERR_INVALID_GEOMETRY -118 /* Critical geometry rollback detected! Write blocked.*/
#define EZ_ERR_INVALID_ORDER -120 /* Invalid index order */
#define EZ_ERR_INVALID_HANDLE  -130 /* Invalided handle */
#define EZ_ERR_NOIOCP_HANDLE   -131   /* Invalid Global IOCP Handle*/
#define EZ_ERR_NOEPOLL_HANDLE  -132   /* Invalid Global IOCP Handle*/
#define EZ_ERR_NOKQUEUE_HANDLE -133   /* Invalid Global IOCP Handle*/

#define EZ_ERR_OUT_OF_RANGE -140 /* table refence count full*/

/**
 * Migration and Recovery Report
 */
EZ_PACKED_START
typedef struct {
    u32 status;           /* 0: Normal, 1: Rolled back, 2: Continued */
    u32 error_code;       
    u64 total_recs;       
    u64 recovered_recs;   
    ez_char message[128]; /* UI message for Flutter integration */
} EZ_ATTR_PACKED EZ_MIGRATE_REPORT;
EZ_PACKED_END

#define EZ_ERR_MIGRATE_FAIL    -114  
#define EZ_ERR_ROLLBACK        -115  

/**
 * Engine Fingerprint Constants
 */
#define EZ_INVALID_HASH     0xFFFFFFFFFFFFFFFFULL 
#define EZ_EMPTY_HASH       0xcbf29ce484222325ULL

/**
 * EZ_RECORD (24B Physical Metadata)
 */
EZ_PACKED_START
typedef struct {
    u64 _hash_key;          /* Physical fingerprint */
    u64 _row_id;            /* Logical ID */
    u64 _timestamp;         /* Deprecated: Row_id is sufficient for uniqueness */
    u8 data[];              /* Flexible payload array */
} EZ_ATTR_PACKED EZ_RECORD;
EZ_PACKED_END

ez_static_assert(sizeof(EZ_RECORD) == EZ_META_SIZE, "META_HEADER_MUST_BE_24_BYTES");
ez_static_assert(offsetof(EZ_RECORD, data) == EZ_META_SIZE, "DATA_PAYLOAD_MUST_START_AT_OFFSET_24");

#define EZ_HEADER_SIZE      sizeof(EZ_HEADER)   
#define EZ_DATA_START_PTR   EZ_HEADER_SIZE 
#define EZ_BATCH_CACHE      8192    /* Vectorized buffer size (2 Pages) */
#define EZ_WORKAREA_SIZE    (EZ_PAGE_SIZE * 2)

ez_static_assert(sizeof(ez_pvoid) == 8, "EZ_ENGINE_REQUIRES_64BIT_ENVIRONMENT");

/**
 * Runtime Runtime Exceptions
 */
typedef enum {
    EZ_ERR_TYPE_MISMATCH  = -30,    
    EZ_ERR_INVALID_DATE   = -31,    
    
    /** Navigation Exceptions */
    EZ_ERR_EOF            = -40, 
    EZ_ERR_BOF            = -41, 
    EZ_ERR_RECNO_OOB      = -42, 

    /** Search & Index Exceptions */
    EZ_ERR_SEEK_NOT_FOUND = -50, 
    EZ_ERR_ORDER_NOT_SET  = -51, 
    EZ_ERR_KEY_MISMATCH   = -52, 

    /** Write & Modification Exceptions */
    EZ_ERR_READ_ONLY      = -60, 
    EZ_ERR_FIELD_NOT_FOUND= -61, 
    EZ_ERR_LOCK_FAILED    = -62, 

    /** System & Resource Exceptions */
    EZ_ERR_IO_JET_FAIL    = -70, 
    EZ_ERR_WORKAREA_FULL  = -71, 
    EZ_ERR_ROW_OVERFLOW   = -80,  
    /* */
    EZ_ERR_KEY_MUTATION_DENIED = -91,  /* It is explicitly stated that changing the KEY field when it is already indexed will prevent the `replace` command from working. */
    EZ_ERR_FDT_TRACK_ALTERED   = -92   /* Explicitly block FDT storage configuration shifts (Inline vs ZBF) */
} EZ_RUNTIME_STATUS;

#define MAX_WORKAREAS    16

// extern EZ_WORKAREA g_workareas[MAX_WORKAREAS]; 
extern EZ_WORKAREA *g_workareas; 
extern u64 _ez_internal_compute_fdt_hash(EZ_WORKAREA* wa);

/**
 * Thread-safe local semantic gatekeeper.
 * Validates entity structural blueprint entirely via thread-local stack variables
 * to eradicate global cross-thread contamination during parallel insertions.
 */
#define EZ_TAKE_GATE_LOCK_SAFE(wa, check_h) \
    do { \
        if (!(wa)) return EZ_ERR_INVALID_WA; \
        if ((wa)->header.magic != 0x00464245) return EZ_ERR_INVALID_WA; \
        if ((u64)(check_h) != _ez_internal_compute_fdt_hash(wa)) { \
            err_log("%s", "Interception: Local Schema Mismatch! Operation denied."); \
            return EZ_ERR_VERIFY; \
        } \
    } while (0)

/**
 * Observational Telemetry Structure
 */
EZ_PACKED_START
typedef struct {
    u64 rec_no;          /* Current record number */
    u64 physical_offset; /* Absolute file address */
    u32 io_mode;         /* Burst mode (kqueue/IORing/epoll) */
    u32 burst_count;     /* Vectorized batch size */
    u64 fdt_hash;        /* Digital DNA fingerprint */
} EZ_ATTR_PACKED EZ_IO_TELEMETRY;
EZ_PACKED_END

/**
 * EZ_IO_MODE
 * * 0-28 Bits: Base Transport Mode 
 * 28-31 Bits: Execution Mechanism 
 */
typedef enum {
    /* Base Modes */
    EZ_IO_MODE_AUTO    = -1,   /* Automatic detection: Never carries a FIRE tag. */
    EZ_IO_MODE_JET     = 0,    /* Physical jetting: Windows IoRing / Linux io_uring */
    EZ_IO_MODE_LEGACY  = 1,    /* Traditional mode: IOCP / epoll / pread / pwrite*/
    EZ_IO_MODE_ASYNC   = 2,    /* Asynchronous mode: POSIX AIO / Thread Pool */

    /* Mechanism Flags - High Nibble */
    /* This is the manual setting switch you mentioned; when the High Bit is 1, it represents the Instant Flag. */
    EZ_IO_MODE_JET_FIRE = 0x10000000 
} EZ_IO_MODE;

/* ===================================================================== */
/*    UNIFIED STRIDE SCALE MACRO (100% PURE ARITHMETIC & ZERO-INCLUDE)   */
/* ===================================================================== */
/*
#define EZ_ALIGN_STRIDE(raw_len) ( \
    ((raw_len) + 24) <= 512 ? 512 : \
    ((raw_len) + 24) > 512 ? (((raw_len) + 24) + 511) & ~511 : \
    ( \
        ((((raw_len) + 24) - 1) | ((((raw_len) + 24) - 1) >> 1)  \
                                | ((((raw_len) + 24) - 1) >> 2)  \
                                | ((((raw_len) + 24) - 1) >> 4)  \
                                | ((((raw_len) + 24) - 1) >> 8)  \
                                | ((((raw_len) + 24) - 1) >> 16)) + 1 \
    ) \
)    

*/
/* ===================================================================== */
/* 🔗 RELATION SUBSYSTEM INTERNAL CONSTANTS & ENUMS                     */
/* ===================================================================== */

#define MAX_RELATION_VIEWS  16  /* Maximum concurrent active relation views */
#define EZ_MAX_REL_EBF      8   /* Maximum bound EBF tables per relation view */
#define EZ_MAX_REL_NODES    64  /* Maximum field projections per relation view */
#define EZ_MAX_REL_LINKS    8   /* Maximum foreign key links per relation view */

typedef enum {
    EZ_RL_JOIN_LEFT  = 0,  /* Left Outer Join: Pad blanks on missing child */
    EZ_RL_JOIN_INNER = 1   /* Inner Join: Skip row if any child seek fails */
} EZ_RL_JOIN_MODE;

/* ===================================================================== */
/* 🔗 RELATION SUBSYSTEM INTERNAL STRUCTURES                            */
/* ===================================================================== */

/**
 * EZ_REL_FIELD_NODE
 * Internal field projection mapping node.
 */
typedef struct {
    u16     ebf_index;                  /* Index of bound EBF table in ebf_handles array */
    ez_char name[EZ_FILED_NAME_SIZE];   /* Original field name (52B) */
    ez_char alias[EZ_FILED_NAME_SIZE];  /* Projected alias name (52B) */
    u16     src_offset;                 /* Direct memory offset within source payload */
    u16     len;                        /* Field byte length */
    u8      type;                       /* Field data type */
    u8      reserved[3];
} EZ_REL_FIELD_NODE;

/**
 * EZ_RELATION_LINK
 * Internal foreign key relation link supporting Single and Composite keys.
 */
typedef struct {
    u16     parent_ebf_index;           /* Parent EBF handle index */
    u16     child_ebf_index;            /* Child EBF handle index */
    u8      fk_field_count;             /* Key field count (1 for Single, 2~8 for Composite) */
    u8      reserved[3];
    u16     parent_fk_offsets[8];       /* Offsets of FK fields in Parent payload */
    u16     parent_fk_lens[8];          /* Byte lengths of FK fields in Parent payload */
    ez_char child_tag_name[48];         /* Target Child EDX index tag name */
} EZ_RELATION_LINK;

/**
 * EZ_REL_HEADER
 * Control metadata for relation table instance.
 */
typedef struct {
    u32     magic;                      /* Magic signature: 0x004C4552 ('REL\0') */
    ez_char name[64];                   /* Logical relation view name */
    u16     ebf_count;                  /* Count of bound EBF tables */
    u16     node_count;                 /* Count of field projection nodes */
    u16     link_count;                 /* Count of relation links */
    u16     total_view_record_len;      /* Calculated output stitched payload byte size */
    EZ_RL_JOIN_MODE join_mode;          /* EZ_RL_JOIN_LEFT or EZ_RL_JOIN_INNER */
} EZ_REL_HEADER;

/**
 * EZ_RELATION_TABLE
 * Runtime execution context for a relation view.
 */
typedef struct {
    EZ_REL_HEADER    header;
    u64              ebf_handles[EZ_MAX_REL_EBF];
    EZ_REL_FIELD_NODE node_list[EZ_MAX_REL_NODES];
    EZ_RELATION_LINK links[EZ_MAX_REL_LINKS];
    volatile u32     is_frozen;         /* Schema lock status after verification */
    void*            lock;              /* Thread synchronization mutex */
} EZ_RELATION_TABLE;

/* ===================================================================== */
/* 🔗 GLOBAL HANDLE MAP ENTRY (PACKED 32-BYTE CACHE LINE ALIGNED)       */
/* ===================================================================== */

EZ_PACKED_START
typedef struct EZ_ATTR_PACKED {
    u64                 h_relation;     /* Digital DNA hash computed from relation header */
    void*               p_rel;          /* Pointer to active EZ_RELATION_TABLE context */
    u32                 ref_count;      /* Atomic reference count */
    u32                 reserved;
    u8                  padding[8];     /* Cache line alignment padding */
} EZ_ATTR_PACKED EZ_RELATION_ENTRY;
EZ_PACKED_END

ez_static_assert(sizeof(EZ_RELATION_ENTRY) == 32, "RELATION_ENTRY_MUST_BE_32_BYTES");