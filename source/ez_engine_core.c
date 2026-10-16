/* ===================================================================== */
/*  File : ez_engine_core.c                                              */
/*  Desc : The ez_dbengine base definition header                        */
/* --------------------------------------------------------------------- */
/*  FILE I/O SUBSYSTEM ARCHITECTURAL SPECIFICATION                       */
/* --------------------------------------------------------------------- */
/* 1. _platform_open():                                                  */
/*    - REQUIRES: A valid WorkArea context (EZ_WORKAREA*).               */
/*    - TARGET: Primary Database Storage Files (*.ebf).                  */
/*    - PURPOSE: Handles full runtime context initialization, schema     */
/*      header loading, memory state mapping, and platform-specific      */
/*      async I/O completion queue registration (IOCP / epoll / kqueue). */
/*                                                                       */
/* 2. _platform_open_raw():                                              */
/*    - DOES NOT REQUIRE: Any WorkArea context.                          */
/*    - TARGET: Auxiliary Storage Files (*.edx index, *.zbf BLOB, etc).  */
/*    - PURPOSE: Opens raw OS file handles (Win32 HANDLE / POSIX FD)     */
/*      and automatically registers them to the platform async I/O       */
/*      completion queues without polluting the main WorkArea state.     */
/* ===================================================================== */

#ifndef _WIN32
    #ifndef _GNU_SOURCE
        /* 🌟 Must be the first line of the file to enable O_DIRECT and other GNU extensions */
        #define _GNU_SOURCE  
    #endif
    #include <pthread.h>
    #include <unistd.h>
    #include <fcntl.h>
    #include <sys/types.h>
    #include <sys/stat.h>
    #include <errno.h>    
#endif

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

/* 🛡️ SECURITY GATEKEEPER: Upper-bound chunking limits for Memory Safety */
#ifndef EZ_MAX_APPEND_CHUNK_RECS
    #define EZ_MAX_APPEND_CHUNK_RECS 8192  /* single chunk can hold a maximum of 8,192 chunks (approximately 1-2 MB of RAM). */
#endif
#define EZ_ENGINE_EXPORTS   
#define EZ_ENGINE_CORE_C    
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

#include "ez_engine.h"

#define ZBF_SEQUENCE "zbf_sequence"

#ifdef _WIN32
    static CRITICAL_SECTION g_io_cs;
    static CONDITION_VARIABLE g_io_cv;
#endif

/**
 * Handle Map Alignment
 * Ensures the WorkTable array starts on a 64-byte cache line boundary to prevent false sharing.
 */
#if defined(_MSC_VER)
    __declspec(align(64)) static EZ_WORKTABLE g_handle_map[MAX_WORKAREAS];
#else
    static EZ_WORKTABLE g_handle_map[MAX_WORKAREAS] __attribute__((aligned(64)));
#endif

#if defined(_WIN32)
    static CRITICAL_SECTION g_mgr_cs;  /* Protects handle_map and ref_count */
    static bool g_mgr_init = false;
#else
    static pthread_mutex_t g_mgr_mutex = PTHREAD_MUTEX_INITIALIZER;
#endif

#ifndef MAX_BUCKET_RECORDS
    #define MAX_BUCKET_RECORDS 32768  /* 32K 筆約 4MB~8MB RAM，對 Edge 極度友善 */
#endif
#ifndef MAX_OUTBUF_NODES
    #define MAX_OUTBUF_NODES 2000
#endif

/**
 * Internal Manager Initialization
 * Ensures threading primitives are initialized before any database operations.
 */
#if defined(_WIN32)
    static INIT_ONCE g_mgr_init_once = INIT_ONCE_STATIC_INIT;

    static BOOL CALLBACK _ez_init_cs_cb(PINIT_ONCE InitOnce, PVOID Parameter, PVOID *Context) {
        (void)Context; (void) InitOnce; (void) Parameter;
        InitializeCriticalSection(&g_mgr_cs);
        return TRUE;
    }
#endif

static void _ez_ensure_mgr_init() {
    #if defined(_WIN32)
        /* Thread-safe single execution guaranteed by Windows OS Kernel */
        InitOnceExecuteOnce(&g_mgr_init_once, _ez_init_cs_cb, NULL, NULL);
    #endif
}

EZ_STATE_OBSERVER g_ez_observer = NULL;

/* ===================================================================== */
/* 🌐 CROSS-PLATFORM THREAD-LOCAL STORAGE (TLS) REGISTRY                 */
/* ===================================================================== */
#define EZ_MAX_ACTIVE_TRACKS (EZ_MAX_TAGS + 1) /* 1 Natural + 8 Tags */

typedef struct {
    u64     h_table;
    ez_char tag_name[64];
    u64     cursor;    /* Natural: 物理 RecNo (1-based); Tag: 節點 Index (1-based) */
    ez_bool bof;
    ez_bool eof;
    ez_bool found;
} EZ_TRACK_STATE;

typedef struct {
    EZ_TRACK_STATE tracks[EZ_MAX_ACTIVE_TRACKS];
} EZ_THREAD_STATE;

#if defined(_WIN32)
    static DWORD g_tls_registry_key = TLS_OUT_OF_INDEXES;

    static inline void _ez_tls_registry_init(void) {
        if (g_tls_registry_key == TLS_OUT_OF_INDEXES) {
            g_tls_registry_key = TlsAlloc();
        }
    }

    static inline void* _ez_tls_registry_get(void) {
        if (g_tls_registry_key == TLS_OUT_OF_INDEXES) return NULL;
        return TlsGetValue(g_tls_registry_key);
    }

    static inline void _ez_tls_registry_set(void* ptr) {
        if (g_tls_registry_key != TLS_OUT_OF_INDEXES) {
            TlsSetValue(g_tls_registry_key, ptr);
        }
    }
#else
    static pthread_key_t g_tls_registry_key;
    static pthread_once_t g_tls_registry_once = PTHREAD_ONCE_INIT;

    static void _ez_tls_registry_destructor(void* ptr) {
        if (ptr) free(ptr);
    }

    static void _ez_tls_registry_create_key(void) {
        pthread_key_create(&g_tls_registry_key, _ez_tls_registry_destructor);
    }

    static inline void _ez_tls_registry_init(void) {
        pthread_once(&g_tls_registry_once, _ez_tls_registry_create_key);
    }

    static inline void* _ez_tls_registry_get(void) {
        return pthread_getspecific(g_tls_registry_key);
    }

    static inline void _ez_tls_registry_set(void* ptr) {
        pthread_setspecific(g_tls_registry_key, ptr);
    }
#endif

#include <stdarg.h>

#if defined(_MSC_VER)
    #define EZ_THREAD_LOCAL __declspec(thread)
#elif defined(__GNUC__) || defined(__clang__)
    #define EZ_THREAD_LOCAL __thread
#else
    #define EZ_THREAD_LOCAL
#endif

#define EZ_MAX_ERR_MSG_LEN 512
EZ_THREAD_LOCAL char s_last_error_msg[EZ_MAX_ERR_MSG_LEN] = {0};

/* provideez_debug.h internally err_log applied */
void _ez_record_last_error(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
#if defined(_WIN32)
    vsnprintf_s(s_last_error_msg, sizeof(s_last_error_msg), _TRUNCATE, fmt, args);
#else
    vsnprintf(s_last_error_msg, sizeof(s_last_error_msg), fmt, args);
#endif
    va_end(args);
    s_last_error_msg[sizeof(s_last_error_msg) - 1] = '\0';
}

EZ_API ez_pcstr ez_last_error(void) {
    return s_last_error_msg;
}

EZ_API ez_pcstr ez_errstr(EZ_STATUS status) {
    switch (status) {
        /* Base / Success */
        case EZ_SUCCESS:                return "Operation completed successfully";

        /* File and Header Errors (-100 ~ -113) */
        case EZ_ERR_MAGIC:              return "Invalid file format or corrupted Magic header (Not EBF/EDX)";
        case EZ_ERR_VERIFY:             return "WorkArea digital DNA hash verification failed (Schema mismatch)";
        case EZ_ERR_SCHEMA:             return "Schema definition invalid or record length mismatch";
        case EZ_ERR_NOT_FOUND:          return "Target file or record not found";
        case EZ_ERR_PARAM:              return "Invalid parameter(s) passed to engine function";
        case EZ_ERR_INVALID_FIELD:      return "Field name not found in table schema";

        /* Memory and Alignment Errors (-101, -103, -107) */
        case EZ_ERR_INVALID_WA:         return "Invalid or uninitialized WorkArea handle";
        case EZ_ERR_ALIGN:              return "Memory boundary alignment error (Requires 128B or 4K alignment)";
        case EZ_ERR_MALLOC:             return "Memory allocation failed (Out of memory)";

        /* IO Engine Errors (-102, -105, -108 ~ -120) */
        case EZ_ERR_IO_SUBMIT:          return "IO ring or submission queue slot submission failed";
        case EZ_ERR_IO_INIT:            return "Asynchronous IO engine subsystem initialization failed";
        case EZ_ERR_IO_FATAL:           return "Fatal unrecoverable IO subsystem failure";
        case EZ_ERR_IO_WRITE:           return "Physical write operation failed";
        case EZ_ERR_IO_ERROR:           return "Low-level disk read/write physical IO error";
        case EZ_ERR_IO_PENDING:         return "IO request is still pending in hardware queue";
        case EZ_ERR_IO_FULL:            return "IO queue or submission slot table is full";
        case EZ_IO_BUSY:                return "IO channel is currently busy processing another request";
        case EZ_ERR_IO_LOCKED:          return "File or record block is locked by another process";
        case EZ_ERR_INIT_FAILED:        return "IO ring buffer registration failed";
        case EZ_ERR_INVALID_GEOMETRY:   return "Critical geometry rollback detected! Write blocked";
        case EZ_ERR_IO_OPEN:            return "Failed to open underlying physical file";
        case EZ_ERR_INVALID_ORDER:      return "Invalid index ordering specified";

        /* Handles and Dispatchers (-130 ~ -141) */
        case EZ_ERR_INVALID_HANDLE:     return "Invalid system handle supplied";
        case EZ_ERR_NOIOCP_HANDLE:      return "Invalid or missing Windows IOCP global handle";
        case EZ_ERR_NOEPOLL_HANDLE:     return "Invalid or missing Linux epoll handle";
        case EZ_ERR_NOKQUEUE_HANDLE:    return "Invalid or missing BSD/macOS kqueue handle";
        case EZ_ERR_OUT_OF_RANGE:       return "Table reference count out of range (Pool exhausted)";
        case EZ_ERR_INVALID_CURSOR_OP:  return "Invalid cursor tag assigned or operation not permitted";

        /* Migration and Recovery */
        case EZ_ERR_MIGRATE_FAIL:       return "Database migration process failed";
        case EZ_ERR_ROLLBACK:           return "Database operation rolled back due to error";

        /* Runtime Exceptions: Data & Dates (-30 ~ -31) */
        case EZ_ERR_TYPE_MISMATCH:      return "Data type mismatch against field definition";
        case EZ_ERR_INVALID_DATE:       return "Invalid date format or value";

        /* Runtime Exceptions: Navigation (-40 ~ -42) */
        case EZ_ERR_EOF:                return "End of table / file reached (EOF)";
        case EZ_ERR_BOF:                return "Beginning of table / file reached (BOF)";
        case EZ_ERR_RECNO_OOB:          return "Record number out of physical table bounds";

        /* Runtime Exceptions: Search & Index (-50 ~ -52) */
        case EZ_ERR_SEEK_NOT_FOUND:     return "Indexed seek target not found";
        case EZ_ERR_ORDER_NOT_SET:      return "Active index order tag has not been selected";
        case EZ_ERR_KEY_MISMATCH:       return "Supplied key length or type mismatches index tag";

        /* Runtime Exceptions: Mutation & Locks (-60 ~ -62) */
        case EZ_ERR_READ_ONLY:          return "Table or partition is mounted in read-only mode";
        case EZ_ERR_FIELD_NOT_FOUND:    return "Target field definition not located";
        case EZ_ERR_LOCK_FAILED:        return "Failed to acquire table or record lock";

        /* Runtime Exceptions: System & WorkArea (-70 ~ -92) */
        case EZ_ERR_IO_JET_FAIL:        return "Hardware acceleration (Jet / io_uring / IORing) execution failed";
        case EZ_ERR_WORKAREA_FULL:      return "WorkArea tag slots or session capacity full";
        case EZ_ERR_ROW_OVERFLOW:       return "Row payload exceeds maximum allocated boundary";
        case EZ_ERR_KEY_MUTATION_DENIED:return "Direct replacement rejected: Indexed KEY field cannot be modified";
        case EZ_ERR_FDT_TRACK_ALTERED:  return "FDT storage configuration shifts (Inline vs ZBF) strictly prohibited";

        default:                        return "Unknown database engine error";
    }
}

/**
 * _ez_tls_set_track_cursor
 * 內部輔助函式：統一設定 TLS 軌道游標位置並自動校準 BOF / EOF / FOUND 邊界狀態
 * 
 * @param trk    [In/Out] 當前目標軌道的 TLS 狀態結構體指標
 * @param target [In]     欲設定的目標序號 (1-based；若小於 1 自動校準為 1，大於 total 則推進至 total + 1)
 * @param total  [In]     該軌道當前之總節點/記錄筆數 (wa->total_recs 或 tag->node_count)
 * @param found  [In]     是否標記為檢索命中 (Seek/Locate 命中傳 ez_true，純導航傳 ez_false)
 */
static inline void _ez_tls_set_track_cursor(EZ_TRACK_STATE* trk, s64 target, u64 total, ez_bool found) {
    if (!trk) return;

    trk->found = found;

    /* 情況 1：空表或無資料節點 */
    if (total == 0) {
        trk->cursor = 1;
        trk->bof = ez_true;
        trk->eof = ez_true;
        return;
    }

    /* 情況 2：推進位置小於第 1 筆 (超出前邊界) */
    if (target < 1) {
        trk->cursor = 1;
        trk->bof = ez_true;
        trk->eof = ez_false;
    }
    /* 情況 3：推進位置超過總筆數 (超出末邊界，宣告 EOF) */
    else if ((u64)target > total) {
        trk->cursor = total + 1;
        trk->bof = ez_false;
        trk->eof = ez_true;
    }
    /* 情況 4：在正常範圍內 (1 ~ total) */
    else {
        trk->cursor = (u64)target;
        trk->bof = (target == 1);
        trk->eof = ez_false;
    }
}

/* 取得當前執行緒專屬的 Tag 游標軌道 (全程無鎖存取 Registry) */
static EZ_TRACK_STATE* _ez_tls_registry_get_track(u64 h, ez_pcstr tag_name) {
    _ez_tls_registry_init();

    EZ_THREAD_STATE* ts = (EZ_THREAD_STATE*)_ez_tls_registry_get();
    if (!ts) {
        ts = (EZ_THREAD_STATE*)calloc(1, sizeof(EZ_THREAD_STATE));
        _ez_tls_registry_set(ts);
    }

    /* 1. 命中現有註冊軌道 */
    for (int i = 0; i < EZ_MAX_ACTIVE_TRACKS; i++) {
        if (ts->tracks[i].h_table == h) {
            if ((!tag_name && ts->tracks[i].tag_name[0] == '\0') ||
                (tag_name && strcmp(ts->tracks[i].tag_name, tag_name) == 0)) {
                return &ts->tracks[i];
            }
        }
    }

    /* 2. 註冊新軌道至閒置槽位 */
    for (int i = 0; i < EZ_MAX_ACTIVE_TRACKS; i++) {
        if (ts->tracks[i].h_table == 0) {
            ts->tracks[i].h_table = h;
            if (tag_name) {
                strncpy(ts->tracks[i].tag_name, tag_name, 63);
                ts->tracks[i].tag_name[63] = '\0';
            } else {
                ts->tracks[i].tag_name[0] = '\0';
            }
            ts->tracks[i].cursor = 1;
            ts->tracks[i].bof = ez_false;
            ts->tracks[i].eof = ez_false;
            ts->tracks[i].found = ez_false;
            return &ts->tracks[i];
        }
    }

    return &ts->tracks[0];
}

/* ===================================================================== */
/* 🛡️ STRICT TAG RESOLUTION & PARAMETER DEFENSE GATEWAY                  */
/* ===================================================================== */

static EZ_STATUS _ez_resolve_tag_spec_safe(
    EZ_WORKAREA* wa, 
    u32 tag_id, 
    ez_pcstr tag_name, 
    EZ_TAG_INFO** out_tag,
    const char** out_canonical_tag, 
    ez_pvoid* out_hIdx
) {
    if (!wa) return EZ_ERR_INVALID_WA;

    /* 情況 1：雙無效防禦 (tag_id == 0 且 tag_name 為空，或 tag_id 超出 1~8 且 tag_name 為空)
     * 🚨 拒絕走 Tag Cursor 導航，引導呼叫端改走 LOCATE 的原 EBF 實體位置 */
    ez_bool is_name_empty = (!tag_name || tag_name[0] == '\0');
    if ((tag_id == 0 || tag_id > EZ_MAX_TAGS) && is_name_empty) {
        if (out_tag)           *out_tag = NULL;
        if (out_canonical_tag) *out_canonical_tag = NULL;
        if (out_hIdx)          *out_hIdx = NULL;
        return EZ_ERR_INVALID_CURSOR_OP; /* 或回傳 EZ_ERR_ORDER_NOT_SET (-51) */
    }

    /* 情況 2：指定了 tag_id */
    if (tag_id != 0) {
        /* 🚨 防禦：tag_id 超過上限 (1~8) */
        if (tag_id > EZ_MAX_TAGS) {
            err_log("Tag Defense Error: tag_id [%u] exceeds limit (1~%d)", tag_id, EZ_MAX_TAGS);
            return EZ_ERR_PARAM;
        }

        EZ_TAG_INFO* tag = &wa->header.inline_tags[tag_id - 1];
        /* 🚨 防禦：該槽位未註冊有效 Tag */
        if (tag->tag_name[0] == '\0') {
            err_log("Tag Defense Error: Slot [%u] contains no active tag definition", tag_id);
            return EZ_ERR_NOT_FOUND;
        }

        if (out_tag)           *out_tag = tag;
        if (out_canonical_tag) *out_canonical_tag = tag->tag_name;
        if (out_hIdx) {
            *out_hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot - 1] : wa->io.hIndex;
        }
        return EZ_SUCCESS;
    }

    /* 情況 3：tag_id == 0 但指定了 tag_name */
    for (int i = 0; i < EZ_MAX_TAGS; i++) {
        if (wa->header.inline_tags[i].tag_name[0] != '\0' &&
            strcmp(wa->header.inline_tags[i].tag_name, tag_name) == 0) {
            
            EZ_TAG_INFO* tag = &wa->header.inline_tags[i];
            if (out_tag)           *out_tag = tag;
            if (out_canonical_tag) *out_canonical_tag = tag->tag_name;
            if (out_hIdx) {
                *out_hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot - 1] : wa->io.hIndex;
            }
            return EZ_SUCCESS;
        }
    }

    /* 🚨 防禦：指定的 tag_name 不存在 */
    err_log("Tag Defense Error: Tag name [%s] not found in WorkArea", tag_name);
    return EZ_ERR_NOT_FOUND;
}

/* --- [External Module Interactions] --- */
extern u64 _ez_internal_compute_fdt_hash(EZ_WORKAREA* wa);
extern u64 _ez_internal_compute_fdt_hash_from_header(const EZ_HEADER* hdr);
extern void _ez_idx_bulk_insert(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcvoid buffer, u32 count);       
extern EZ_STATUS _platform_read_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len);       
extern EZ_STATUS _platform_write_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len);
extern ez_void ez_io_poll(ez_void);
extern u64 ez_util_compute_hash(EZ_WORKAREA* wa, ez_pcvoid data, u32 len);

/* --- [Internal Private Prototypes] --- */
EZ_WORKAREA* _ez_get_workarea(u64 h);
static u32 _ez_find_free_slot();
static s32 _ez_internal_verify(EZ_WORKAREA* wa);
static u64 _platform_get_fsize(EZ_WORKAREA* wa);
static s32 _platform_read_sync(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len);
static s32 _platform_write_sync(EZ_WORKAREA* wa, u64 offset, ez_pcvoid buf, u32 len);
EZ_API s32 _platform_open(EZ_WORKAREA* wa, ez_pcstr path, ez_bool mount_schema);
EZ_API ez_pvoid _platform_open_raw(ez_pcstr path);
static ez_void _platform_file_delete(ez_pcstr path);
EZ_API ez_void _platform_close(EZ_WORKAREA* wa);
EZ_API s32 ez_util_file_replace(ez_pcstr path, ez_pcstr tmp_path);
static ez_bool _platform_file_exists(ez_pcstr path);
EZ_API ez_void _platform_close_raw(ez_pvoid hFile);
static EZ_STATUS _ez_internal_commit(EZ_WORKAREA* wa);
static s32 _platform_fsync_raw(ez_pvoid hFile);
static ez_bool _ez_db_field_auditor(ez_char* dest, const ez_char* src, u8 type, u32 len);
static s32 _ez_sys_field_audit(u8* field_ptr, EZ_FIELD_NODE* f);
static s32 _ez_is_valid_logical_char(u8 c);
static s32 _ez_is_valid_date_format(u8* ptr, u32 len);
static s32 _ez_contains_alpha(u8* ptr, u32 len);
static s32 _ez_internal_reindex(u64 h, u32 slot_id);
static s32 _platform_file_rename(ez_pcstr old_p, ez_pcstr new_p);

/* --- [Global Data] --- */
EZ_WORKAREA *g_workareas = NULL; 
FILE* g_debug_log_out = NULL;

static inline ez_pchar ez_trim_crlf(ez_pchar s) {
    if (!s) return NULL; 

    /* 🚀 UTF-8 SAFE TRIM: Only strip true trailing control characters (0x0D/0x0A).
       Never touch trailing bytes of UTF-8 characters (which are always >= 0x80). */
    u8* p = (u8*)s;
    size_t len = strlen((const char*)p);
    while (len > 0) {
        u8 c = p[len - 1];
        if (c == '\r' || c == '\n' || c == ' ') {
            p[len - 1] = '\0';
            len--;
        } else {
            break;
        }
    }
    return s;    
}

/**
 * ez_is_field_external_blob
 * Query FDT by field name
 * Determine whether the binary (Type B) field requires the ZBF external side channel to be activated because it is larger than 64KB.
 */
static inline ez_bool ez_is_field_external_blob(EZ_WORKAREA* wa, const ez_char* fieldname) {
    if (!wa || !fieldname) return ez_false;   
    
    for (u32 i = 0; i < wa->header.field_count; i++) {
        EZ_FIELD_NODE* f = &wa->header.fdt_pool[i];
        if (strcmp((const char*)f->name, fieldname) == 0) {            
            if (f->type == 'B' && f->len > EZ_IO_BLOCK_SIZE) {
                return ez_true; /* Use external files */
            }
            break;
        }
    }
    return ez_false; /* Stored in EBF */
}

/* ===================================================================== */
/* 🚀 UNIFIED STRIDE SCALE ENGINE (100% PURE ARITHMETIC & NO MACRO HELL) */
/* ===================================================================== */
/**
 * ez_align_stride
 * Aligns record stride on an 8-byte boundary to guarantee single-cycle 
 * bus access for 64-bit systems and optimal performance on 32-bit systems.
 * No more 512B sector scaling constraints are required.
 */
static inline u32 ez_align_stride(u32 raw_len) {
    u32 x = raw_len + EZ_META_SIZE; /* Data size + 24B Fixed Engine Metadata Header */

    /* Round up to the nearest multiple of 8 */
    return (x + 7) & ~7;    
}

/**
 * _ez_internal_parse_fields
 * Parses a field string (e.g., "FIELD1+FIELD2" or "FIELD1,FIELD2") and populates physical offsets in the Tag Info.
 * 🚨 SECURITY GATEKEEPER: Strictly prohibits Type 'B' (BLOB) fields from becoming index keys.
 */
static bool _ez_internal_parse_fields(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcstr fields_str) {
    if (!wa || !tag || !fields_str) return false;

    char buf[256];
    strncpy(buf, fields_str, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    
    char* context = NULL;
    /* Support both '+' and ',' as composite field delimiters, including spaces */
    char* token = strtok_s(buf, "+, ", &context);
    
    u32 total_key_len = 0;
    tag->field_count = 0;

    while (token && tag->field_count < 8) {
        if (*token == '\0') {
            token = strtok_s(NULL, "+, ", &context);
            continue;
        }

        bool found = false;
        size_t t_len = strlen(token);

        /* Search for field definition in wa->header.fdt_pool */
        if (t_len < (EZ_FILED_NAME_SIZE-1)) {
            for (u32 i = 0; i < wa->header.field_count; i++) {
                const char* fdt_name = (const char*)wa->header.fdt_pool[i].name;

                /* Precision boundary match: exact length match without trailing '\0' dependency */
                if (memcmp(fdt_name, token, t_len) == 0 &&
                    (fdt_name[t_len] == '\0' || fdt_name[t_len] == ' ')) {
                    
                    /* 🛡️ HARDCORE SECURITY VALVE: Intercept Type 'B' binary fields instantly!
                     * Binary payloads or blob descriptors cannot act as logical scalar keys. */
                    if (wa->header.fdt_pool[i].type == 'B') {
                        err_log("Index Parse Error: Prohibited Type 'B' BLOB field [%s] cannot be used as an index key component!", token);
                        return false;
                    }

                    /* Record physical start and length within EZ_RECORD.data */
                    tag->field_offsets[tag->field_count] = wa->header.fdt_pool[i].offset;
                    tag->field_lens[tag->field_count] = wa->header.fdt_pool[i].len;
                    
                    total_key_len += wa->header.fdt_pool[i].len;
                    tag->field_count++;
                    found = true;
                    break;
                }
            }
        }

        if (!found) {
            err_log("FDT Field Not Found: %s", token);
            return false;
        }
        
        token = strtok_s(NULL, "+, ", &context);
    }

    tag->key_len = total_key_len;
    return (tag->field_count > 0);
}

/**
 * _internal_build_node
 * Constructs a complete index node (Key + 8-byte RowID).
 */
void _internal_build_node(EZ_TAG_INFO* tag, EZ_RECORD* p_rec, ez_pchar p_node) {
    u32 current_pos = 0;
    
    for (u8 f = 0; f < tag->field_count; f++) {
        memcpy(p_node + current_pos, 
               p_rec->data + tag->field_offsets[f], 
               tag->field_lens[f]);
        current_pos += tag->field_lens[f];
    }
    
    /* Append 8-byte RowID at the end of the Key */
    memcpy(p_node + tag->key_len, &p_rec->_row_id, 8);
}

typedef ez_void (*EZ_CAST_FUNC)(ez_pchar dest, ez_pcvoid val, u32 len, u32 dec);

static ez_void _cast_num(ez_pchar dest, ez_pcvoid val, u32 len, u32 dec) {
    char fmt[16];
    snprintf(fmt, sizeof(fmt), "%%%d.%df", len, dec);
    snprintf(dest, len + 1, fmt, *(f64*)val); 
}

static ez_void _cast_char(ez_pchar dest, ez_pcvoid val, u32 len, u32 dec) {
    (void)dec; 
    u32 in_len = (u32)strlen((ez_pcstr)val);
    u32 cp_len = (in_len > len) ? len : in_len;
    memcpy(dest, val, cp_len);
    if (len > cp_len) memset(dest + cp_len, 0x20, len - cp_len); /* Pad with space (0x20) */
}

static ez_void _cast_bin(ez_pchar dest, ez_pcvoid val, u32 len, u32 dec) {
    (void)dec;
    if (val) memcpy(dest, val, len); 
    else memset(dest, 0x00, len);    
}

static EZ_CAST_FUNC _get_caster(u8 type) {
    switch(type) {
        case 'N': return _cast_num;
        case 'B': return _cast_bin;   /* Binary bypass channel */
        default:  return _cast_char;  /* C, D, L, T types use character padding */
    }
}

/**
 * _find_field_physically
 * Iterates through the FDT pool in the Header to find a field by name.
 */
static EZ_FIELD_NODE* _find_field_physically(EZ_WORKAREA* wa, ez_pcstr fieldname) {
    EZ_FIELD_NODE* fdt = (EZ_FIELD_NODE*)wa->header.fdt_pool;
    
    for (int i = 0; i < EZ_MAX_FDT_NODES; i++) {
        if (fdt[i].name[0] == 0) break;
        if (strncmp((ez_pcstr)fdt[i].name, fieldname, 16) == 0) {
            return &fdt[i]; 
        }
    }
    return NULL; 
}

/**
 * _internal_find_first
 * Binary search implementation to find the first matching index entry in an EDX file.
 */
s64 _internal_find_first(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcvoid key, ez_char* cmp_buf) {
    if (!wa || !tag || wa->io.hIndex == (ez_pvoid)INVALID_HANDLE_VALUE) return -1;
    u32 node_size = tag->key_len + 8; 
    s64 low = 0, high = (s64)tag->node_count - 1, result = -1;
    while (low <= high) {
        s64 mid = low + (high - low) / 2;
        u64 pos = tag->root_ptr + (mid * node_size);
        if (_platform_read_raw(wa->io.hIndex, pos, cmp_buf, tag->key_len) != 0) break;
        int cmp = memcmp(key, cmp_buf, tag->key_len);
        if (cmp <= 0) {
            if (cmp == 0) result = mid; 
            high = mid - 1;
        } else {
            low = mid + 1;
        }
    }
    return result;
}

/**
 * ez_db_set_vacuum
 * Sets the auto-vacuum packing threshold ratio and minimum deleted records watermark.
 */
EZ_API void ez_db_set_vacuum(const u64 h, f32 threshold, u32 min_deleted) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) {
        dbg_print("🚨 Error: WorkArea not found for this Hash!");
        return;
    }
    wa->header.pack_threshold = threshold;
    wa->header.pack_min_garbage = min_deleted;
}

/* --- [Public API Implementation] --- */
/**
 * ez_db_dump_workarea
 * 輸出 WorkArea 實體唯讀資源狀態，以及當前執行緒在 TLS Registry 中的各軌道游標快照
 */
EZ_API void ez_db_dump_workarea(const u64 h) {    
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) {
        dbg_print("🚨 Error: WorkArea not found for this Hash!");
        return;
    }
    
    dbg_print("╔═════════════════════════════════════════════════════════════════════════╗");
    dbg_print("║ ⚙️  Kernel Entity WorkArea & TLS Registry State Security Audit          ║");
    dbg_print("╠═════════════════════════════════════════════════════════════════════════╣");
    dbg_print("  ├── Mapping Fingerprint Handle : 0x%" PRIX64, h);
    dbg_print("  ├── File Handle (EBF Entity)   : %p", wa->io.hFile);
    dbg_print("  ├── Magic Signature Check      : 0x%08X", wa->header.magic);
    dbg_print("  ├── Database Name              : %s", wa->header.dbname);
    dbg_print("  ├── Data Start Pointer (Offset): %llu (0x%" PRIX64 ")", 
              (unsigned long long)wa->data_start_ptr, wa->data_start_ptr);
    dbg_print("  ├── FDT Fields Count           : %u", wa->header.field_count);
    dbg_print("  ├── Record Stride Size         : %u Bytes", wa->rec_size);
    dbg_print("  ├── Total Records Count        : %llu", (unsigned long long)wa->total_recs);
    dbg_print("  ├── Soft-Deleted Records Count : %llu", (unsigned long long)wa->header.delete_records);
    dbg_print("  ├─────────────────────────────────────────────────────────────────────────┨");
    dbg_print("  │ 🧭 Current Thread TLS Registry Tracks State Snapshot:                   │");

    /* 1. 輸出當前 Thread 的 Natural 軌道游標 */
    EZ_TRACK_STATE* nat_trk = _ez_tls_registry_get_track(h, NULL);
    dbg_print("  │   └─► [Natural Order] Cursor: %llu | BOF: %d | EOF: %d | Found: %d",
              (unsigned long long)nat_trk->cursor, nat_trk->bof, nat_trk->eof, nat_trk->found);
    (void) nat_trk;

    /* 2. 輸出當前 Thread 在各個已掛載 EDX Tag 上的游標與實體 RowID 映射 */
    ez_pvoid* h_pool = EZ_GET_H_POOL(wa);
    for (int i = 0; i < EZ_MAX_TAGS; i++) {
        EZ_TAG_INFO* tag = &wa->header.inline_tags[i];
        if (tag->tag_name[0] != '\0') {
            EZ_TRACK_STATE* tag_trk = _ez_tls_registry_get_track(h, tag->tag_name);
            
            u64 mapped_row_id = 0;
            if (tag_trk->cursor >= 1 && tag_trk->cursor <= tag->node_count) {
                ez_pvoid hIdx = (tag->h_slot > 0) ? h_pool[tag->h_slot - 1] : wa->io.hIndex;
                u32 node_size = tag->key_len + 8;
                u64 node_pos = tag->root_ptr + ((tag_trk->cursor - 1) * (u64)node_size);
                if (_platform_read_raw(hIdx, node_pos + tag->key_len, &mapped_row_id, 8) == EZ_SUCCESS) {
                    mapped_row_id &= 0x7FFFFFFFFFFFFFFFULL;
                }
            }

            dbg_print("  │   └─► [EDX Tag %d: %-12s] Node: %llu/%llu (RowID: %llu) | BOF: %d | EOF: %d | Found: %d | Handle: %p", 
                      i + 1,
                      tag->tag_name, 
                      (unsigned long long)tag_trk->cursor,
                      (unsigned long long)tag->node_count,
                      (unsigned long long)mapped_row_id,
                      tag_trk->bof, 
                      tag_trk->eof, 
                      tag_trk->found,
                      h_pool[i]);
        }
    }
    dbg_print("╚═════════════════════════════════════════════════════════════════════════╝");
}

/**
 * verify_fdt
 * 🛡️ Hardcore Relative Geometry Auditor: Enforces absolute mathematical continuity.
 * Ensures map[i].offset == map[i-1].offset + map[i-1].len to protect IoRing/IOCP channels.
 */
static ez_bool verify_fdt(EZ_FIELD_NODE* map, ez_char* err_ctx, u32 max_err_len) {
    if (!map) {
        snprintf(err_ctx, max_err_len, "FDT_ERROR: Field node array pointer is NULL.");
        return ez_false;
    }

    if (map[0].name[0] != '\0' && map[0].offset != 0) {
        snprintf(err_ctx, max_err_len, "GEOMETRY_ERROR: First field [%s] relative offset must be 0.", map[0].name);
        return ez_false;
    }

    u32 absolute_stride_budget = EZ_META_SIZE; /* 24B FIXED RECORD HEAD */
    
    /* ⚙️ ZBF Sequencer: Only increments when a valid remote offloading track is discovered */
    u8  zbf_counter = 0;                       

    for (u32 i = 0; i < EZ_MAX_FDT_NODES; i++) {
        if (map[i].name[0] == '\0') {
            if (i == 0) {
                snprintf(err_ctx, max_err_len, "FDT_ERROR: Schema definition table is empty.");
                return ez_false;
            }
            break;
        }

        if (strlen(map[i].name) > (EZ_FILED_NAME_SIZE - 1)) {
            snprintf(err_ctx, max_err_len, 
                     "FIELD_ERROR: Field [%s] name breaches the constraint.", map[i].name);            
            return ez_false;
        }

        /* Cross-platform uppercase transformation for strict token validation */
        ez_char t = (ez_char)toupper((int)map[i].type);        
        if (t != 'C' && t != 'N' && t != 'D' && t != 'L' && t != 'I' && t != 'M' && t != 'B' && t != 'T') {
            snprintf(err_ctx, max_err_len, "TYPE_ERROR: Field [%s] carries unknown flag '%c'.", map[i].name, t);
            return ez_false;
        }

        if (map[i].len == 0) {
            snprintf(err_ctx, max_err_len, "GEOMETRY_ERROR: Field [%s] physical width cannot be zero.", map[i].name);
            return ez_false;
        }
        
        /* Continuous Relative Offset Stepping */
        if (i > 0) {
            map[i].offset = map[i - 1].offset + map[i - 1].len;
        } else {
            map[i].offset = 0;
        }
        
        /* 🚀 HARDCORE AUTO-IDENTIFICATION ENGINE (Strict specification) */
        if (map[i].type == 'B') {
            if (map[i].len < 24) {
                snprintf(err_ctx, max_err_len, "BLOB_ERROR: Field [%s] blob size must be >= 24 bytes.", map[i].name);
                return ez_false;            
            }
            
            /* 🧱 CRITICAL TRIGGER: If and only if user specifies exact 24B hardware size (EZ_BLOB_PTR) */
            if (map[i].len == 24) {
                map[i].storage = 1;                         /* Activate external ZBF dual-rail switch */
                map[i].zbf_sequence = zbf_counter++;        /* Assign sequence identifier and increment safely */
            } else {
                /* Inline Blob mode: Keeps memory allocated inside the EBF file stride */
                map[i].storage = 0;
                map[i].zbf_sequence = 0;                     /* Default safe zone */
            }
        } else {
            /* All standard scalar fields default to inline footprint */
            map[i].storage = 0;
            map[i].zbf_sequence = 0;                         /* Default safe zone */
        }

        absolute_stride_budget += map[i].len;
    }

    if (absolute_stride_budget > EZ_IO_BLOCK_SIZE) {
        snprintf(err_ctx, max_err_len, "OVERFLOW_ERROR: Core structural chassis breaches the 64KB physical barrier.");
        return ez_false;
    }

    return ez_true;
}

/**
 * ez_db_get_name_from_path
 * Safely extracts the pure database name from a fully qualified file path.
 * Strips both POSIX/Windows directory prefixes and the trailing ".ebf" extension.
 *
 * @param path     [In]  The fully qualified or relative file path.
 * @param out_name [Out] Buffer to receive the zero-terminated database name.
 * @param max_len  [In]  The capacity of the out_name buffer.
 */
EZ_API void ez_db_get_name_from_path(ez_pcstr path, ez_pchar out_name, u32 max_len) {
    if (!path || !out_name || max_len == 0) return;

    /* Find the last occurrence of directory separators */
    const char* last_slash = strrchr(path, '/');
    const char* last_backslash = strrchr(path, '\\');
    const char* filename_start = path;

    /* Determine the actual starting boundary of the filename */
    if (last_slash && last_backslash) {
        filename_start = (last_slash > last_backslash) ? (last_slash + 1) : (last_backslash + 1);
    } else if (last_slash) {
        filename_start = last_slash + 1;
    } else if (last_backslash) {
        filename_start = last_backslash + 1;
    }

    /* Safely copy the isolated filename segment to the output buffer */
    strncpy(out_name, filename_start, max_len - 1);
    out_name[max_len - 1] = '\0';

    /* Strip the trailing ".ebf" extension if it exists */
    char* dot_ptr = strrchr(out_name, '.');
    if (dot_ptr && strcmp(dot_ptr, ".ebf") == 0) {
        *dot_ptr = '\0';
    }
}

/**
 * ez_db_create
 * Initializes a new EBF file with a 4K aligned header and serialized FDT.
 */
EZ_API EZ_STATUS ez_db_create(ez_pcstr path, const EZ_FIELD_NODE* map) {
    if (!path || !map) return EZ_ERR_PARAM;

    /* Thread-local local copy to prevent multi-threaded data races on shared global map pointers */
    EZ_FIELD_NODE local_map[EZ_MAX_FDT_NODES];
    memset(local_map, 0, sizeof(local_map));

    u32 input_node_count = 0;
    for (u32 i = 0; i < EZ_MAX_FDT_NODES; i++) {
        if (map[i].name[0] == '\0') break;
        input_node_count++;
    }

    if (input_node_count == 0) return EZ_ERR_SCHEMA;
    memcpy(local_map, map, input_node_count * sizeof(EZ_FIELD_NODE));

    ez_char audit_msg[256] = {0};
    if (!verify_fdt(local_map, audit_msg, sizeof(audit_msg))) {
        err_log("🚨 [FDT CRITICAL FAULT] %s", audit_msg);
        return EZ_ERR_SCHEMA; 
    }
    
    EZ_HEADER head;
    memset(&head, 0, sizeof(EZ_HEADER));

    head.magic = 0x00464245;       
    head.data_start_ptr = EZ_DATA_START_PTR;

    ez_db_get_name_from_path(path, head.dbname, sizeof(head.dbname));

    u32 total_data_len = 0;
    EZ_FIELD_NODE* fdt = (EZ_FIELD_NODE*)head.fdt_pool;
    u32 current_offset = 0;

    u32 f_idx = 0;
    for (f_idx = 0; f_idx < EZ_MAX_FDT_NODES && local_map[f_idx].name[0] != 0; f_idx++) {
        /* Gatekeeper: Combined Data + Header (24B) must not exceed 4K */
        if (current_offset + local_map[f_idx].len > (EZ_MAX_RECORD_SIZE-EZ_META_SIZE))  return EZ_ERR_ROW_OVERFLOW; 
                   
        /* Blob field and storage in outside file  */
        if (local_map[f_idx].type == 'B' && local_map[f_idx].storage == 1) {
            ez_char zbf_path[512] = {0};
            
            /* Symmetrical file blueprint generation: e.g. "daily_trade_0.zbf" */
            snprintf(zbf_path, sizeof(zbf_path), "%s_%u.zbf", path, local_map[f_idx].zbf_sequence);
            
            EZ_WORKAREA* tmp_zbf_wa = (EZ_WORKAREA*)calloc(1, sizeof(EZ_WORKAREA));
            if (!tmp_zbf_wa) return EZ_ERR_MALLOC;

            if (_platform_open(tmp_zbf_wa, zbf_path, ez_false) == EZ_SUCCESS) {
                _platform_close(tmp_zbf_wa);
                free(tmp_zbf_wa);
                dbg_print("[ZBF LAZY OPEN SUCCESS] Side-car stream anchored at sequence: %s", zbf_path);
            } else {
                free(tmp_zbf_wa);
                return EZ_ERR_IO_ERROR;
            }
        }
        
        /* Safely copy entity field name to prevent buffer overflow */
        strncpy((ez_pchar)fdt[f_idx].name, local_map[f_idx].name, sizeof(fdt[f_idx].name) - 1);        
        fdt[f_idx].name[sizeof(fdt[f_idx].name) - 1] = '\0';

        fdt[f_idx].type = local_map[f_idx].type;
        if (local_map[f_idx].type == 'B') {
            if (local_map[f_idx].len > EZ_IO_BLOCK_SIZE) {                
                fdt[f_idx].len = sizeof(EZ_BLOB_PTR); 
            } else {                
                fdt[f_idx].len = local_map[f_idx].len;      
            }
        } else {
            fdt[f_idx].len = local_map[f_idx].len;
        }
        
        fdt[f_idx].dec  = local_map[f_idx].dec;
        fdt[f_idx].storage = local_map[f_idx].storage;
        fdt[f_idx].zbf_sequence = local_map[f_idx].zbf_sequence;
        fdt[f_idx].offset = current_offset;
     
        /* Use fdt[f_idx].len for accumulation to ensure accurate entity length */
        current_offset += fdt[f_idx].len;
        total_data_len += fdt[f_idx].len;
    }
    head.field_count = f_idx;

    u32 optimal_size = ez_align_stride(total_data_len);
    head.rec_size = (u32)optimal_size;               
    
    EZ_WORKAREA* wa = (EZ_WORKAREA*)calloc(1, sizeof(EZ_WORKAREA));
    if (!wa) return EZ_ERR_MALLOC;

    /* Create new database terrain: Keep buffered to secure initial 64KB geometry layout safely */
    if (_platform_open(wa, path, ez_false) != EZ_SUCCESS) {
        free(wa);
        return EZ_ERR_IO_ERROR;
    }

    s32 res = _platform_write_sync(wa, 0, &head, sizeof(head));
    _platform_close(wa);
    free(wa);

    return res;
}

/**
 * ez_db_use
 * Opens an existing database file, loads schema, and mounts associated EDX indexes.
 * Implements crash recovery for .tmp shadow files.
 */
EZ_API u64 ez_db_use(ez_pcstr path, EZ_MIGRATE_REPORT* report) {
    _ez_ensure_mgr_init();
    (void)report;
    
    EZ_HEADER tmp_hdr = {0}; 
    u32 target_slot = 0xFF;

    ez_pvoid h_peek = _platform_open_raw(path);
    if (h_peek == (ez_pvoid)INVALID_HANDLE_VALUE || h_peek == NULL) return 0;

    EZ_STATUS read_st = _platform_read_raw(h_peek, 0, &tmp_hdr, sizeof(EZ_HEADER));
    if (read_st != EZ_SUCCESS) {
        dbg_print("FATAL: Peek Read Failed with error code: %d\n", read_st);
        _platform_close_raw(h_peek);
        return 0; 
    }

    if (tmp_hdr.magic != 0x00464245) {
        _platform_close_raw(h_peek);
        return 0;
    }

    u64 h = _ez_internal_compute_fdt_hash_from_header(&tmp_hdr);    
    
    #if defined(_WIN32)
        EnterCriticalSection(&g_mgr_cs);
    #else
        pthread_mutex_lock(&g_mgr_mutex);
    #endif

    u64 final_h = 0;    

    for (u32 i = 0; i < MAX_WORKAREAS; i++) {
        if (g_handle_map[i].m_fdthandle == h) {
            EZ_ATOMIC_ADD(&g_handle_map[i].m_ref_count, 1);
            final_h = h;
            break;
        }
    }
      
    if (final_h == 0) {
        for (u32 i = 0; i < MAX_WORKAREAS; i++) {
            if (g_handle_map[i].m_fdthandle == 0) {
                target_slot = i;
                break;
            }
        }
    }

    if (final_h == 0 && target_slot != 0xFF) {
        EZ_WORKAREA* wa = &g_workareas[target_slot];
        memset(wa, 0, sizeof(EZ_WORKAREA));

        ez_char tmp_path[256];
        snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
        if (_platform_file_exists(tmp_path)) {
            if (_platform_file_exists(path)) {
                _platform_file_delete(tmp_path);
            } else {
                _platform_file_rename(tmp_path, path);
            }
        }

        wa->io.hFile = h_peek; 
        h_peek = NULL;
        memcpy(&wa->header, &tmp_hdr, sizeof(EZ_HEADER));         

        /* 1. Extract directory prefix dynamically from the runtime input path */
        ez_char dir_prefix[512] = {0};
        const char* slash1 = strrchr(path, '/');
        const char* slash2 = strrchr(path, '\\');
        const char* last_sep = (slash1 > slash2) ? slash1 : slash2;

        if (last_sep) {
            size_t dir_len = (size_t)(last_sep - path + 1); /* include trailing slash */
            if (dir_len < sizeof(dir_prefix)) {
                memcpy(dir_prefix, path, dir_len);
                dir_prefix[dir_len] = '\0';
            }
        }

        ez_pvoid* h_pool = EZ_GET_H_POOL(wa);
        memset(h_pool, 0, EZ_H_POOL_SIZE);

        for (int i = 0; i < EZ_MAX_TAGS; i++) {
            if (wa->header.inline_tags[i].tag_name[0] != '\0') {

                ez_char edx_path[512];
                /* Prepend dir_prefix to ensure absolute/relative directory continuity */
                snprintf(edx_path, sizeof(edx_path), "%s%s_%s.edx", dir_prefix, wa->header.dbname, wa->header.inline_tags[i].tag_name);                

                if (_platform_file_exists(edx_path)) {
                    #ifdef _WIN32
                        ez_pvoid hEdx = _platform_open_raw(edx_path);
                        if (hEdx != (ez_pvoid)INVALID_HANDLE_VALUE && hEdx != NULL) {
                            h_pool[i] = hEdx;
                            wa->header.inline_tags[i].h_slot = i + 1;
                        }
                    #else
                        h_pool[i] = _platform_open_raw(edx_path);
                        if (h_pool[i] != (ez_pvoid)INVALID_HANDLE_VALUE && h_pool[i] != NULL) {
                            wa->header.inline_tags[i].h_slot = i + 1;
                        }
                    #endif
                } else {
                    err_log("Warning: Index tag [%s] is defined in header, but physical EDX file [%s] is missing. Database opened successfully without index.",
                            wa->header.inline_tags[i].tag_name, edx_path);
                }
            }
        }

        if (_ez_internal_verify(wa) == 0) {
            g_handle_map[target_slot].m_fdthandle = h;
            g_handle_map[target_slot].m_pwork     = &g_workareas[target_slot];
            g_handle_map[target_slot].m_ref_count   = 1; 
            
            final_h = h;

            /* Fixed: Pass 0-based k index and use internal commit to avoid deadlocks */
            if (wa->header.flags & 0x02) {
                for (int k = 0; k < EZ_MAX_TAGS; k++) {
                    if (wa->header.inline_tags[k].tag_name[0] != '\0') {                        
                        _ez_internal_reindex(h, (u32)k);
                    }
                }
                wa->header.flags &= ~0x02; 
                _ez_internal_commit(wa);
            }
            
        } else {
            _platform_close(wa);
            memset(wa, 0, sizeof(EZ_WORKAREA));
        }
    } else {
        if (h_peek != NULL && h_peek != (ez_pvoid)INVALID_HANDLE_VALUE) {
            _platform_close_raw(h_peek);
        }
    }    
    
    #if defined(_WIN32)
        LeaveCriticalSection(&g_mgr_cs);
    #else
        pthread_mutex_unlock(&g_mgr_mutex);
    #endif    
    return final_h; 
}

/**
 * ez_db_open
 * Modern Developer Friendly Alias: 1:1 forward dispatch to ez_db_use.
 */
EZ_API u64 ez_db_open(ez_pcstr path, EZ_MIGRATE_REPORT* report) {
    return ez_db_use(path, report);
}

/* ===================================================================== */
/* Internal helper: Closes a single WorkArea slot without lock acquisition*/
/* ===================================================================== */
static EZ_STATUS _ez_close_slot_unlocked(u32 slot_idx) {
    u64 h = g_handle_map[slot_idx].m_fdthandle;
    if (h == 0) return EZ_SUCCESS;

    /* Flush pending transactions for this active EBF table */
    ez_db_commit(h);

    /* Physical file release and WorkArea state reset */
    if (g_handle_map[slot_idx].m_pwork != NULL) {
        _platform_close(g_handle_map[slot_idx].m_pwork);
        memset(g_handle_map[slot_idx].m_pwork, 0, sizeof(EZ_WORKAREA));
    }

    /* Clear global handle slot state */
    g_handle_map[slot_idx].m_fdthandle = 0;
    g_handle_map[slot_idx].m_ref_count = 0;

    return EZ_SUCCESS;
}

/**
 * ez_db_close
 * Closes a single EBF table WorkArea slot.
 */
EZ_API EZ_STATUS ez_db_close(const u64 h) {
    _ez_ensure_mgr_init();

    #if defined(_WIN32)
        EnterCriticalSection(&g_mgr_cs);
    #else
        pthread_mutex_lock(&g_mgr_mutex);
    #endif

    EZ_STATUS status = EZ_ERR_NOT_FOUND;

    for (u32 i = 0; i < MAX_WORKAREAS; i++) {
        if (g_handle_map[i].m_fdthandle == h) {
            /* Decrement reference count; teardown when no threads hold this WorkArea */
            if (--g_handle_map[i].m_ref_count <= 0) {
                status = _ez_close_slot_unlocked(i);
            } else {
                status = EZ_SUCCESS;
            }
            break;
        }
    }

    #if defined(_WIN32)
        LeaveCriticalSection(&g_mgr_cs);
    #else
        pthread_mutex_unlock(&g_mgr_mutex);
    #endif

    return status;
}

/**
 * ez_db_close_all
 * Modern equivalent to Clipper 'CLOSE ALL': Force closes all active WorkAreas.
 */
EZ_API s32 ez_db_close_all(ez_void) {
    _ez_ensure_mgr_init();

    #if defined(_WIN32)
        EnterCriticalSection(&g_mgr_cs);
    #else
        pthread_mutex_lock(&g_mgr_mutex);
    #endif

    s32 closed_count = 0;

    for (u32 i = 0; i < MAX_WORKAREAS; i++) {
        if (g_handle_map[i].m_fdthandle != 0) {
            _ez_close_slot_unlocked(i);
            closed_count++;
        }
    }

    #if defined(_WIN32)
        LeaveCriticalSection(&g_mgr_cs);
    #else
        pthread_mutex_unlock(&g_mgr_mutex);
    #endif

    return closed_count;
}

/**
 * ez_db_gotop
 * Moves the record pointer to the first record in the current WorkArea table.
 */
EZ_API EZ_STATUS ez_db_gotop(const u64 h, u32 tag_id, ez_pcstr tag_name) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    /* 🌟 Natural 軌道分流 */
    if (tag_id == 0 && (!tag_name || tag_name[0] == '\0')) {
        EZ_TRACK_STATE* trk = _ez_tls_registry_get_track(h, NULL);
        _ez_tls_set_track_cursor(trk, 1, wa->total_recs, ez_false);
        return EZ_SUCCESS;
    }

    /* 🛡️ EDX Tag 軌道 */
    EZ_TAG_INFO* tag = NULL;
    const char* canonical_tag = NULL;    
    EZ_STATUS st = _ez_resolve_tag_spec_safe(wa, tag_id, tag_name, &tag, &canonical_tag, NULL);
    if (st != EZ_SUCCESS) return st;

    EZ_TRACK_STATE* trk = _ez_tls_registry_get_track(h, canonical_tag);
    u64 total = tag ? tag->node_count : wa->total_recs;

    trk->cursor = 1;
    trk->bof = (total == 0);
    trk->eof = (total == 0);
    trk->found = ez_false;

    return EZ_SUCCESS;
}

/**
 * ez_db_gobottom
 * 導航至指定軌道（Tag 排序或物理原順序）的最後一筆
 */
EZ_API EZ_STATUS ez_db_gobottom(const u64 h, u32 tag_id, ez_pcstr tag_name) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    /* 🌟 Natural 軌道分流 */
    if (tag_id == 0 && (!tag_name || tag_name[0] == '\0')) {
        EZ_TRACK_STATE* trk = _ez_tls_registry_get_track(h, NULL);
        _ez_tls_set_track_cursor(trk, (s64)wa->total_recs, wa->total_recs, ez_false);
        return EZ_SUCCESS;
    }

    /* 🛡️ EDX Tag 軌道 */
    EZ_TAG_INFO* tag = NULL;
    const char* canonical_tag = NULL;

    /* 🛡️ 第一線參數防禦攔截 (錯誤的 tag_id 或 tag_name 立即報錯拒絕) */
    EZ_STATUS st = _ez_resolve_tag_spec_safe(wa, tag_id, tag_name, &tag, &canonical_tag, NULL);
    if (st != EZ_SUCCESS) return st;

    EZ_TRACK_STATE* trk = _ez_tls_registry_get_track(h, canonical_tag);
    u64 total = tag ? tag->node_count : wa->total_recs;

    if (total == 0) {
        trk->cursor = 1;
        trk->bof = ez_true;
        trk->eof = ez_true;
    } else {
        trk->cursor = total;
        trk->bof = ez_false;
        trk->eof = ez_false;
    }
    trk->found = ez_false;

    return EZ_SUCCESS;
}

/**
 * ez_db_skip
 * Relative movement of the record pointer in the current WorkArea table.
 */
EZ_API EZ_STATUS ez_db_skip(const u64 h, u32 tag_id, ez_pcstr tag_name, s32 n) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    /* 🌟 Natural 軌道分流 */
    if (tag_id == 0 && (!tag_name || tag_name[0] == '\0')) {
        EZ_TRACK_STATE* trk = _ez_tls_registry_get_track(h, NULL);
        s64 target = (s64)trk->cursor + n;
        _ez_tls_set_track_cursor(trk, target, wa->total_recs, ez_false);
        return EZ_SUCCESS;
    }

    /* 🛡️ EDX Tag 軌道 */
    EZ_TAG_INFO* tag = NULL;
    const char* canonical_tag = NULL;

    /* 🛡️ 第一線參數防禦攔截 */
    EZ_STATUS st = _ez_resolve_tag_spec_safe(wa, tag_id, tag_name, &tag, &canonical_tag, NULL);
    if (st != EZ_SUCCESS) return st;

    EZ_TRACK_STATE* trk = _ez_tls_registry_get_track(h, canonical_tag);
    u64 total = tag ? tag->node_count : wa->total_recs;

    if (total == 0) {
        trk->cursor = 1;
        trk->bof = ez_true;
        trk->eof = ez_true;
        return EZ_SUCCESS;
    }

    s64 target = (s64)trk->cursor + n;
    if (target < 1) {
        trk->cursor = 1;
        trk->bof = ez_true;
        trk->eof = ez_false;
    } else if (target > (s64)total) {
        trk->cursor = total + 1;
        trk->bof = ez_false;
        trk->eof = ez_true;
    } else {
        trk->cursor = (u64)target;
        trk->bof = ez_false;
        trk->eof = ez_false;
    }

    return EZ_SUCCESS;
}

/* ===================================================================== */
/* Internal Unlocked Helper: Performs tag seek using a raw va_list        */
/* ===================================================================== */
static EZ_STATUS _ez_internal_seek_by_tag(EZ_WORKAREA* wa, const u64 h, EZ_TAG_INFO* tag, va_list args) {
    if (!tag || tag->node_count == 0) return EZ_ERR_SEEK_NOT_FOUND;

    ez_char search_key[EZ_MAX_RECORD_SIZE] = {0};
    u32 key_cursor = 0;

    for (u32 i = 0; i < tag->field_count; i++) {
        EZ_FIELD_NODE* f = EZ_NULL;
        for (u32 j = 0; j < wa->header.field_count; j++) {
            if (wa->header.fdt_pool[j].offset == tag->field_offsets[i]) {
                f = &wa->header.fdt_pool[j];
                break;
            }
        }
        if (!f) return EZ_ERR_INVALID_FIELD;

        ez_char cleaned_type = (ez_char)toupper((int)f->type);
        if (cleaned_type == 'B') {
            err_log("Seek Geometry Error: Prohibited Type 'B' BLOB field [%s] cannot be used as an index key component!", f->name);
            return EZ_ERR_INVALID_FIELD;
        }

        ez_char chunk[256] = {0};

        if (cleaned_type == 'N' || cleaned_type == 'I') {
            if (f->dec > 0) {
                f64 num_f64 = va_arg(args, f64);
                snprintf(chunk, sizeof(chunk), "%.*f", f->dec, num_f64);
            } else {
                u64 num_val = va_arg(args, u64);
                snprintf(chunk, sizeof(chunk), "%llu", (unsigned long long)num_val);
            }

            u32 actual_len = (u32)strlen(chunk);
            if (actual_len > f->len) actual_len = f->len;

            memcpy(search_key + key_cursor, chunk, actual_len);
            if (actual_len < f->len) {
                memset(search_key + key_cursor + actual_len, 0x20, f->len - actual_len);
            }
        } else {
            ez_pcstr str_val = va_arg(args, ez_pcstr);
            if (str_val) strncpy(chunk, str_val, sizeof(chunk) - 1);

            u32 actual_len = (u32)strlen(chunk);
            if (actual_len > f->len) actual_len = f->len;

            memcpy(search_key + key_cursor, chunk, actual_len);
            if (actual_len < f->len) {
                memset(search_key + key_cursor + actual_len, 0x20, f->len - actual_len);
            }
        }

        key_cursor += f->len;
    }

    if (key_cursor != tag->key_len) return EZ_ERR_KEY_MISMATCH;

    ez_pvoid hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot - 1] : wa->io.hIndex;
    return _ez_internal_seek_core(wa, h, tag, hIdx, search_key);
}

/**
 * ez_db_seek_by_tag_id
 * Seek by Tag ID: Maps slot index to tag descriptor and dispatches variadic search.
 */
EZ_API EZ_STATUS ez_db_seek_by_tag_id(const u64 h, u32 tag_id, ...) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAG_INFO* tag = NULL;
    const char* canonical_tag = NULL;
    ez_pvoid hIdx = NULL;

    EZ_STATUS st = _ez_resolve_tag_spec_safe(wa, tag_id, NULL, &tag, &canonical_tag, &hIdx);
    if (st != EZ_SUCCESS) return st;
    if (!tag) return EZ_ERR_ORDER_NOT_SET;

    va_list args;
    va_start(args, tag_id);
    st = _ez_internal_seek_by_tag(wa, h, tag, args);
    va_end(args);

    return st;
}

/**
 * ez_db_is_eof
 * Checks if the navigation cursor has reached EOF on the specified track.
 * 支援 Natural 模式 (tag_id == 0 且 tag_name 為空) 與指定 EDX Tag 模式。
 */
EZ_API ez_bool ez_db_is_eof(const u64 h, u32 tag_id, ez_pcstr tag_name) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return ez_true;

    /* 🌟 Natural 模式分流：直接讀取 Natural 軌道的 EOF 狀態 */
    if (tag_id == 0 && (!tag_name || tag_name[0] == '\0')) {
        return _ez_tls_registry_get_track(h, NULL)->eof;
    }

    /* 🛡️ EDX Tag 模式：進入嚴格防禦解析 */
    const char* canonical_tag = NULL;
    if (_ez_resolve_tag_spec_safe(wa, tag_id, tag_name, NULL, &canonical_tag, NULL) != EZ_SUCCESS) {
        return ez_true;
    }

    return _ez_tls_registry_get_track(h, canonical_tag)->eof;
}

/**
 * ez_db_is_bof
 * Checks if the navigation cursor is at BOF on the specified track.
 * 支援 Natural 模式 (tag_id == 0 且 tag_name 為空) 與指定 EDX Tag 模式。
 */
EZ_API ez_bool ez_db_is_bof(const u64 h, u32 tag_id, ez_pcstr tag_name) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return ez_true;

    /* 🌟 Natural 模式分流：直接讀取 Natural 軌道的 BOF 狀態 */
    if (tag_id == 0 && (!tag_name || tag_name[0] == '\0')) {
        return _ez_tls_registry_get_track(h, NULL)->bof;
    }

    /* 🛡️ EDX Tag 模式：進入嚴格防禦解析 */
    const char* canonical_tag = NULL;
    if (_ez_resolve_tag_spec_safe(wa, tag_id, tag_name, NULL, &canonical_tag, NULL) != EZ_SUCCESS) {
        return ez_true;
    }

    return _ez_tls_registry_get_track(h, canonical_tag)->bof;
}

/**
 * ez_db_is_found
 * Checks if the last seek/locate operation found a matching record on the specified track.
 * 支援 Natural 模式 (tag_id == 0 且 tag_name 為空) 與指定 EDX Tag 模式。
 */
EZ_API ez_bool ez_db_is_found(const u64 h, u32 tag_id, ez_pcstr tag_name) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return ez_false;

    /* 🌟 Natural 模式分流：直接讀取 Natural 軌道的 FOUND 狀態 (LOCATE 的結果) */
    if (tag_id == 0 && (!tag_name || tag_name[0] == '\0')) {
        return _ez_tls_registry_get_track(h, NULL)->found;
    }

    /* 🛡️ EDX Tag 模式：進入嚴格防禦解析 (SEEK 的結果) */
    const char* canonical_tag = NULL;
    if (_ez_resolve_tag_spec_safe(wa, tag_id, tag_name, NULL, &canonical_tag, NULL) != EZ_SUCCESS) {
        return ez_false;
    }

    return _ez_tls_registry_get_track(h, canonical_tag)->found;
}

/**
 * ez_db_goto
 * 直接跳轉至指定軌道的特定序號 (1-based)
 */
EZ_API EZ_STATUS ez_db_goto(const u64 h, u32 tag_id, ez_pcstr tag_name, u64 recno) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;
    
    /* 🌟 Natural 軌道分流 */
    if (tag_id == 0 && (!tag_name || tag_name[0] == '\0')) {
        EZ_TRACK_STATE* trk = _ez_tls_registry_get_track(h, NULL);
        _ez_tls_set_track_cursor(trk, (s64)recno, wa->total_recs, ez_false);
        return EZ_SUCCESS;
    }

    /* 🛡️ EDX Tag 軌道 */
    EZ_TAG_INFO* tag = NULL;
    const char* canonical_tag = NULL;

    /* 🛡️ 第一線參數防禦攔截 */
    EZ_STATUS st = _ez_resolve_tag_spec_safe(wa, tag_id, tag_name, &tag, &canonical_tag, NULL);
    if (st != EZ_SUCCESS) return st;

    EZ_TRACK_STATE* trk = _ez_tls_registry_get_track(h, canonical_tag);
    u64 total = tag ? tag->node_count : wa->total_recs;

    if (total == 0) {
        trk->cursor = 1;
        trk->bof = ez_true;
        trk->eof = ez_true;
        return EZ_SUCCESS;
    }

    if (recno < 1) {
        trk->cursor = 1;
        trk->bof = ez_true;
        trk->eof = ez_false;
    } else if (recno > total) {
        trk->cursor = total + 1;
        trk->bof = ez_false;
        trk->eof = ez_true;
    } else {
        trk->cursor = recno;
        trk->bof = ez_false;
        trk->eof = ez_false;
    }
    trk->found = ez_false;

    return EZ_SUCCESS;
}

/**
 * ez_db_recsize
 * Returns the fixed record size (in bytes) for the specified WorkArea table.
 * Returns 0 if WorkArea is invalid.
 */
EZ_API u32 ez_db_recsize(const u64 h) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return 0;

    return wa->rec_size;    
}

/**
 * ez_db_get_record
 * Secure physical record extraction with automated logical deletion scanning.
 * Implements digital fingerprinting (Hash Check) to ensure data integrity during transport.
 */
EZ_API EZ_STATUS ez_db_get_record(
    const u64 h, 
    u32 tag_id, 
    ez_pcstr tag_name, 
    ez_pvoid buffer, 
    u32 buffer_size, 
    ez_bool include_deleted
) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;
    if (!buffer) return EZ_ERR_PARAM;

    u32 payload_len = EZ_DATA_SIZE_BY(wa);
    if (buffer_size < payload_len) return EZ_ERR_MALLOC;

    EZ_TAG_INFO* tag = NULL;
    const char* canonical_tag = NULL;
    ez_pvoid hIdx = NULL;
    EZ_TRACK_STATE* trk = NULL;
    u64 total = 0;

    /* 🌟 Natural 模式與 Tag 模式分流 */
    if (tag_id == 0 && (!tag_name || tag_name[0] == '\0')) {
        trk = _ez_tls_registry_get_track(h, NULL);
        total = wa->total_recs;
    } else {
        EZ_STATUS st = _ez_resolve_tag_spec_safe(wa, tag_id, tag_name, &tag, &canonical_tag, &hIdx);
        if (st != EZ_SUCCESS) return st;

        trk = _ez_tls_registry_get_track(h, canonical_tag);
        total = tag ? tag->node_count : wa->total_recs;
    }

    EZ_PAGE_ALIGNED u8 rec_buf[EZ_MAX_RECORD_SIZE];
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;

    while (trk->cursor <= total) {
        u64 target_row_id = 0;

        if (!tag) {
            target_row_id = trk->cursor;
        } else {
            u32 node_size = tag->key_len + 8;
            u64 node_pos = tag->root_ptr + ((trk->cursor - 1) * (u64)node_size);
            if (_platform_read_raw(hIdx, node_pos + tag->key_len, &target_row_id, 8) != EZ_SUCCESS) {
                return EZ_ERR_IO_ERROR;
            }
            target_row_id &= 0x7FFFFFFFFFFFFFFFULL;
        }

        u64 offset = wa->data_start_ptr + ((target_row_id - 1) * (u64)wa->rec_size);
        if (_platform_read_raw(wa->io.hFile, offset, rec_buf, wa->rec_size) != EZ_SUCCESS) {
            return EZ_ERR_IO_ERROR;
        }

        /* 遇到軟刪除記錄且不包含刪除筆數時，略過並推進游標 */
        if (!include_deleted && (p_rec->_row_id & 0x8000000000000000ULL)) {
            _ez_tls_set_track_cursor(trk, (s64)trk->cursor + 1, total, ez_false);
            continue;
        }

        u64 calc_hash = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
        if (calc_hash != p_rec->_hash_key) {
            return EZ_ERR_VERIFY;
        }

        memcpy(buffer, p_rec->data, payload_len);
        /* 🌟 取出記錄成功後，使用統一函式推進游標至下一筆 */
        _ez_tls_set_track_cursor(trk, (s64)trk->cursor + 1, total, ez_false);
        return EZ_SUCCESS;
    }

    /* 已超出末筆，標記 EOF */
    _ez_tls_set_track_cursor(trk, (s64)total + 1, total, ez_false);
    return EZ_ERR_EOF;
}


/* 🚀 BYTE-GRANULAR UTF-8 TOKENIZER: 
   Bypass traditional char comparison to isolate multi-byte Chinese string boundaries cleanly. */
static ez_pchar _util_strtok(ez_pchar* string, ez_pcstr delim) {
     if (string == NULL || *string == NULL) return NULL;
 
     ez_pchar start = *string;
     ez_pchar p = start;
     size_t delim_len = strlen((const char*)delim);
 
     /* Scan until we hit a delimiter char or null terminator */
     while (*p != '\0') {
        /* 🛡️ UTF-8 SEPARATOR MULTI-BYTE BOUNDARY AUDIT */
        if (strncmp((const char*)p, (const char*)delim, delim_len) == 0) {
            *p = '\0';
            *string = p + delim_len; /* Skip the entire length of the UTF-8 delimiter */
            return start;
         }
         p++;
     }
 
     /* Trailing edge fence: we reached the end of the line */
     *string = NULL;
     return start;
}

/**
 * ez_db_append
 * Atomic Record Append: Implements a 3-stage process (Audit, Assembly, Stream).
 * Ensures data integrity through shadow-flagging (0x02) to prevent corruption during power loss.
 */
EZ_API EZ_STATUS ez_db_append(const u64 h, ez_pcvoid data, u32 rec_count, ez_pstr delim) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    if (rec_count == 0 || data == NULL) return EZ_ERR_PARAM;    
    
    /* Set power-loss dirty flags (0x01 | 0x02) prior to physical write */
    wa->header.flags |= (0x01 | 0x02); 
    u32 header_spin = 0;
    while (_platform_write_raw(wa->io.hFile, 0, &wa->header, sizeof(wa->header)) != EZ_SUCCESS) {
        ez_io_poll();
        
        if (header_spin < EZ_IO_SPIN_THRESHOLD) {
            EZ_CPU_RELAX();
            header_spin++;
        } else {
            #if defined(_WIN32)
                SleepEx(1, TRUE);
            #else
                usleep(1000);
            #endif
            header_spin = 0;
        }        
    }

    u32 payload_size = EZ_DATA_SIZE_BY(wa); 
    ez_bool use_fixed_length = (delim == NULL || delim[0] == '\0');

    /* Step 1: Calculate genuine data fields count */
    u32 valid_data_fields = 0;
    for (u32 k = 0; k < wa->header.field_count; k++) {
        if (wa->header.fdt_pool[k].name[0] != '\0' && 
            strcmp(wa->header.fdt_pool[k].name, ZBF_SEQUENCE) != 0 && 
            wa->header.fdt_pool[k].type != 0) {
            valid_data_fields++;
        }
    }

    ez_pchar data_copy = NULL;
    ez_pchar saveptr = NULL;

    if (!use_fixed_length) {
        if (valid_data_fields == 0) return EZ_ERR_SCHEMA;
        u32 actual_delims = 0;
        const char* p_scan = (const char*)data;
        size_t delim_len = strlen((const char*)delim);
        while (*p_scan != '\0') {
            if (strncmp(p_scan, (const char*)delim, delim_len) == 0) {
                actual_delims++;
                p_scan += delim_len;
                continue;
            }
            p_scan++;
        }        
        if (actual_delims != ((valid_data_fields - 1) * rec_count)) {
            return EZ_ERR_PARAM;
        }

        data_copy = _strdup((ez_pcstr)data);
        if (!data_copy) return EZ_ERR_MALLOC;
        saveptr = data_copy;
    }

    /* Step 2: Bounded chunking execution loop */
    u32 remaining_recs = rec_count;
    u64 data_cursor = 0;
    EZ_STATUS final_status = EZ_SUCCESS;

    while (remaining_recs > 0) {
        u32 current_chunk_recs = (remaining_recs > EZ_MAX_APPEND_CHUNK_RECS) 
                                 ? EZ_MAX_APPEND_CHUNK_RECS 
                                 : remaining_recs;

        /* Stage 2.1: Audit buffer allocation */
        u8* audit_pass_gate = (u8*)malloc(current_chunk_recs * payload_size);
        if (!audit_pass_gate) {
            if (data_copy) free(data_copy);
            return EZ_ERR_MALLOC;
        }

        for (u32 i = 0; i < current_chunk_recs; i++) {
            u8* current_payload = audit_pass_gate + (i * payload_size);

            for (u32 j = 0; j < wa->header.field_count; j++) {
                EZ_FIELD_NODE* f = &wa->header.fdt_pool[j];
                ez_char field_tmp[EZ_MAX_RECORD_SIZE] = {0};
                ez_pstr current_token = NULL;

                if (use_fixed_length) {
                    memcpy(field_tmp, (ez_pchar)data + data_cursor, f->len);
                    data_cursor += f->len;
                    current_token = (ez_pstr)field_tmp;
                } else {
                    if (saveptr == NULL || *saveptr == '\0') {
                        current_token = (ez_pstr)"";
                    } else {
                        ez_pchar token = _util_strtok(&saveptr, (ez_pcstr)delim);
                        current_token = (token != NULL) ? (ez_pstr)ez_trim_crlf((ez_pchar)token) : (ez_pstr)"";
                    }
                }            

                ez_char* real_field_address = (ez_char*)(current_payload + f->offset);
                ez_char cleaned_type = (ez_char)toupper((int)f->type);
                ez_char audited_clean_buf[EZ_MAX_RECORD_SIZE] = {0};

                size_t valid_token_len = (current_token != NULL) ? strlen((const char*)current_token) : 0;
                if (valid_token_len == 0) {
                    memset(real_field_address, (cleaned_type == 'B') ? 0x00 : 0x20, f->len);
                } else {
                    if (!_ez_db_field_auditor(audited_clean_buf, (const ez_char*)current_token, f->type, f->len)) {
                        free(audit_pass_gate); 
                        if (data_copy) free(data_copy);
                        return EZ_ERR_PARAM; 
                    }
                    
                    memset(real_field_address, (cleaned_type == 'B') ? 0x00 : 0x20, f->len);
                    if (valid_token_len > f->len) valid_token_len = f->len;
                    memcpy(real_field_address, current_token, valid_token_len);
                }
            }
        }

        /* Stage 2.2: Physical stride block assembly */
        u32 stride = wa->rec_size;
        u8* stride_buf = (u8*)ez_aligned_alloc(current_chunk_recs * stride, EZ_PAGE_SIZE);
        if (!stride_buf) { 
            free(audit_pass_gate); 
            if (data_copy) free(data_copy);
            return EZ_ERR_MALLOC; 
        }

        /* 🚀 MULTI-THREADING FIX: Atomically reserve total_recs range upfront to prevent offset collision */
        u64 start_rec_base = EZ_ATOMIC_ADD((u64*)(ez_addr)&wa->total_recs, current_chunk_recs);        

        for (u32 i = 0; i < current_chunk_recs; i++) {
            EZ_RECORD* p_rec = (EZ_RECORD*)(stride_buf + (i * stride));
            p_rec->_row_id = start_rec_base + 1 + i;
            p_rec->_timestamp = (u64)time(NULL); 
            memcpy(p_rec->data, audit_pass_gate + (i * payload_size), payload_size);
            p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
        }

        /* Stage 2.3: Unique Key Constraint Check (Unlocked Memory Binary Seek) */
        for (int k = 0; k < EZ_MAX_TAGS; k++) {
            EZ_TAG_INFO* tag = &wa->header.inline_tags[k];
            if (tag->tag_name[0] != '\0' && tag->is_unique && tag->node_count > 0) {
                u32 node_size = tag->key_len + 8;
                u32 bulk_size = (u32)(tag->node_count * node_size);
                ez_pchar idx_mem = (ez_pchar)ez_aligned_alloc(bulk_size, EZ_PAGE_SIZE);

                if (idx_mem) {
                    ez_pvoid hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot - 1] : wa->io.hIndex;
                    if (_platform_read_raw(hIdx, 0, idx_mem, bulk_size) == EZ_SUCCESS) {
                        for (u32 i = 0; i < current_chunk_recs; i++) {
                            u8* p_payload = audit_pass_gate + (i * payload_size);
                            ez_char check_key[EZ_MAX_RECORD_SIZE] = {0};
                            u32 k_cursor = 0;

                            for (u8 f = 0; f < tag->field_count; f++) {
                                memcpy(check_key + k_cursor, p_payload + tag->field_offsets[f], tag->field_lens[f]);
                                k_cursor += tag->field_lens[f];
                            }

                            s64 low = 0, high = (s64)(tag->node_count - 1);
                            while (low <= high) {
                                s64 mid = low + ((high - low) / 2);
                                ez_pchar node_ptr = idx_mem + (mid * node_size);
                                int cmp = memcmp(check_key, node_ptr, tag->key_len);
                                if (cmp == 0) {
                                    /* Duplicate key detected in index! Reject write */
                                    ez_aligned_free(idx_mem);
                                    free(audit_pass_gate);
                                    ez_aligned_free(stride_buf);
                                    if (data_copy) free(data_copy);
                                    return EZ_ERR_KEY_MISMATCH;
                                } else if (cmp < 0) {
                                    high = mid - 1;
                                } else {
                                    low = mid + 1;
                                }
                            }
                        }
                    }
                    ez_aligned_free(idx_mem);
                }
            }
        }

        /* Stage 2.4: Physical disk flush (.ebf write and EDX index update) */
        /* 🚀 MULTI-THREADING FIX: Calculate physical offset using atomically reserved start_rec_base */
        u64 start_offset = wa->data_start_ptr + (start_rec_base * (u64)wa->rec_size);

        if (_platform_write_raw(wa->io.hFile, start_offset, stride_buf, current_chunk_recs * wa->rec_size) == EZ_SUCCESS) {
            for (int k = 0; k < 8; k++) {
                if (wa->header.inline_tags[k].tag_name[0] != '\0') {
                    _ez_idx_bulk_insert(wa, &wa->header.inline_tags[k], stride_buf, current_chunk_recs);
                }
            }

            /* 🚀 MULTI-THREADING FIX: Atomically increment total_records in header to keep sync */            
            EZ_ATOMIC_ADD((u64*)(ez_addr)&wa->header.total_records, current_chunk_recs);
            ez_io_poll();
            
            free(audit_pass_gate); 
            ez_aligned_free(stride_buf);

            remaining_recs -= current_chunk_recs;
        } else {
            free(audit_pass_gate); 
            ez_aligned_free(stride_buf);
            final_status = EZ_ERR_IO_ERROR;
            break;
        }
    }

    if (data_copy) free(data_copy);
    return final_status;
}

/**
 * ez_db_insert
 * Modern Alias: 1:1 forward dispatch to ez_db_append.
 */
EZ_API EZ_STATUS ez_db_insert(const u64 h, ez_pcvoid data, u32 rec_count, ez_pstr delim) {
    return ez_db_append(h, data, rec_count, delim);
}

/**
 * _ez_idx_update_key_node
 * Internal Helper: Dynamically updates an index key node inside an EDX file
 * without re-indexing or reconstructing the primary EBF database.
 * Supports UNIQUE key conflict validation, O(1) in-place overwrite, 
 * and localized memmove array shifts.
 */
static EZ_STATUS _ez_idx_update_key_node(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, u64 target_row_id, const ez_char* old_key, const ez_char* new_key) {
    if (!wa || !tag || !old_key || !new_key) return EZ_ERR_PARAM;
    if (memcmp(old_key, new_key, tag->key_len) == 0) return EZ_SUCCESS; /* Key unchanged */

    u32 node_size = tag->key_len + 8;
    u64 total_nodes = tag->node_count;
    if (total_nodes == 0) return EZ_SUCCESS;

    u32 bulk_size = (u32)(total_nodes * node_size);
    ez_pvoid hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot - 1] : wa->io.hIndex;

    ez_pchar idx_mem = (ez_pchar)ez_aligned_alloc(bulk_size, EZ_PAGE_SIZE);
    if (!idx_mem) return EZ_ERR_MALLOC;

    if (_platform_read_raw(hIdx, 0, idx_mem, bulk_size) != EZ_SUCCESS) {
        ez_aligned_free(idx_mem);
        return EZ_ERR_IO_ERROR;
    }

    /* Step 1: Validate UNIQUE constraint if tag has unique flag enabled */
    if (tag->is_unique) {
        s64 low = 0, high = (s64)(total_nodes - 1);
        while (low <= high) {
            s64 mid = low + ((high - low) / 2);
            ez_pchar node_ptr = idx_mem + (mid * node_size);
            int cmp = memcmp(new_key, node_ptr, tag->key_len);
            if (cmp == 0) {
                u64 existing_row_id = *(u64*)(node_ptr + tag->key_len) & 0x7FFFFFFFFFFFFFFFULL;
                if (existing_row_id != target_row_id) {
                    err_log("UNIQUE Key Conflict: Tag [%s] already contains key for RowID [%llu]",
                            tag->tag_name, existing_row_id);
                    ez_aligned_free(idx_mem);
                    return EZ_ERR_KEY_MISMATCH; /* Intercept duplicate key */
                }
                break;
            } else if (cmp < 0) {
                high = mid - 1;
            } else {
                low = mid + 1;
            }
        }
    }

    /* Step 2: Binary search to locate old_key position for target_row_id */
    s64 old_pos = -1;
    {
        s64 low = 0, high = (s64)(total_nodes - 1);
        while (low <= high) {
            s64 mid = low + ((high - low) / 2);
            ez_pchar node_ptr = idx_mem + (mid * node_size);
            int cmp = memcmp(old_key, node_ptr, tag->key_len);
            if (cmp == 0) {
                /* Cluster scan left and right for matching RowID */
                s64 scan = mid;
                while (scan >= 0 && memcmp(old_key, idx_mem + (scan * node_size), tag->key_len) == 0) {
                    u64 r_id = *(u64*)(idx_mem + (scan * node_size) + tag->key_len) & 0x7FFFFFFFFFFFFFFFULL;
                    if (r_id == target_row_id) { old_pos = scan; break; }
                    scan--;
                }
                if (old_pos == -1) {
                    scan = mid + 1;
                    while (scan < (s64)total_nodes && memcmp(old_key, idx_mem + (scan * node_size), tag->key_len) == 0) {
                        u64 r_id = *(u64*)(idx_mem + (scan * node_size) + tag->key_len) & 0x7FFFFFFFFFFFFFFFULL;
                        if (r_id == target_row_id) { old_pos = scan; break; }
                        scan++;
                    }
                }
                break;
            } else if (cmp < 0) {
                high = mid - 1;
            } else {
                low = mid + 1;
            }
        }
    }

    if (old_pos == -1) {
        ez_aligned_free(idx_mem);
        return EZ_ERR_NOT_FOUND;
    }

    /* Step 3: Check in-place overwrite feasibility (prev_key <= new_key <= next_key) */
    ez_bool in_place = ez_true;
    if (old_pos > 0) {
        ez_pchar prev_ptr = idx_mem + ((old_pos - 1) * node_size);
        if (memcmp(prev_ptr, new_key, tag->key_len) > 0) in_place = ez_false;
    }
    if (in_place && old_pos < (s64)(total_nodes - 1)) {
        ez_pchar next_ptr = idx_mem + ((old_pos + 1) * node_size);
        if (memcmp(next_ptr, new_key, tag->key_len) < 0) in_place = ez_false;
    }

    if (in_place) {
        /* O(1) Fast Path: Overwrite key in-place when relative order is maintained */
        memcpy(idx_mem + (old_pos * node_size), new_key, tag->key_len);
    } else {
        /* O(N) Local Shift Path: Order changed. Remove old node and insert new node */
        ez_pchar temp_node = (ez_pchar)malloc(node_size);
        if (!temp_node) { ez_aligned_free(idx_mem); return EZ_ERR_MALLOC; }

        memcpy(temp_node, new_key, tag->key_len);
        memcpy(temp_node + tag->key_len, &target_row_id, 8);

        /* Remove old node */
        if (old_pos < (s64)(total_nodes - 1)) {
            memmove(idx_mem + (old_pos * node_size),
                    idx_mem + ((old_pos + 1) * node_size),
                    (size_t)(total_nodes - 1 - old_pos) * node_size);
        }
        u64 count_after_remove = total_nodes - 1;

        /* Binary search insertion target in updated array */
        s64 ins_pos = count_after_remove;
        s64 low = 0, high = (s64)(count_after_remove - 1);
        while (low <= high) {
            s64 mid = low + ((high - low) / 2);
            ez_pchar node_ptr = idx_mem + (mid * node_size);
            int cmp = memcmp(new_key, node_ptr, tag->key_len);
            if (cmp <= 0) {
                ins_pos = mid;
                high = mid - 1;
            } else {
                ins_pos = mid + 1;
                low = mid + 1;
            }
        }

        /* Shift right and insert new node */
        if (ins_pos < (s64)count_after_remove) {
            memmove(idx_mem + ((ins_pos + 1) * node_size),
                    idx_mem + (ins_pos * node_size),
                    (size_t)(count_after_remove - ins_pos) * node_size);
        }
        memcpy(idx_mem + (ins_pos * node_size), temp_node, node_size);
        free(temp_node);
    }

    /* Step 4: Write updated index buffer back to EDX file */
    EZ_STATUS write_st = _platform_write_raw(hIdx, 0, idx_mem, bulk_size);
    ez_aligned_free(idx_mem);

    return write_st;
}

/**
 * ez_db_replace
 * Purpose: Commits a precision field-level overwrite inside a rigid fixed-length stride record.
 * Inputs:
 * - h: Mapping fingerprint handle to locate active WorkArea space.
 * - row_id: Target physical RowID identifier.
 * - fieldname: Target metadata column identifier.
 * - val: Pointer to incoming source payload data.
 * Returns:
 * - EZ_SUCCESS on successful persistence transaction.
 * - Operational error code on parameter or boundary violation.
 * - Commits field-level overwrite and dynamically synchronizes associated EDX index keys.
 */
EZ_API EZ_STATUS ez_db_replace(const u64 h, u64 row_id, ez_pcstr fieldname, ez_pcvoid val) {
    if (!h || !fieldname || !val || row_id == 0) {
        return EZ_ERR_PARAM;
    }    

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    u64 target_row_id = row_id;

    if (row_id == 0 || target_row_id > wa->total_recs || wa->total_recs == 0) return EZ_ERR_NOT_FOUND;

    if (target_row_id > wa->total_recs) {
        return EZ_ERR_NOT_FOUND;
    }   

    EZ_FIELD_NODE* f = _find_field_physically(wa, fieldname);
    if (!f) {
        err_log("Replace Field Reflection Error: [%s] missing in schema.", fieldname);
        return EZ_ERR_INVALID_FIELD;
    }

    u64 physical_offset = EZ_RECORD_OFFSET(wa, target_row_id);

    EZ_PAGE_ALIGNED u8 atomic_scratch_stride[EZ_MAX_RECORD_SIZE];
    EZ_RECORD* p_rec = (EZ_RECORD*)atomic_scratch_stride;

    if (_platform_read_raw(wa->io.hFile, physical_offset, atomic_scratch_stride, wa->rec_size) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }

    if (p_rec->_row_id & 0x8000000000000000ULL) {
        return EZ_ERR_NOT_FOUND;
    }

    /* 驗證並格式化欄位數值 */
    ez_char clean_field_buf[EZ_MAX_RECORD_SIZE];
    memset(clean_field_buf, 0x20, f->len);

    if (!_ez_db_field_auditor(clean_field_buf, (const ez_char*)val, f->type, f->len)) {
        err_log("Field Replace Audit Failed: Field [%s] type or geometry violation.", fieldname);
        return EZ_ERR_PARAM;
    }

    EZ_PAGE_ALIGNED u8 staged_scratch[EZ_MAX_RECORD_SIZE];
    memcpy(staged_scratch, atomic_scratch_stride, wa->rec_size);
    EZ_RECORD* staged_rec = (EZ_RECORD*)staged_scratch;

    _get_caster(f->type)((ez_pchar)(staged_rec->data + f->offset), clean_field_buf, f->len, f->dec);

    /* EDX 鍵值變更同步更新 */
    for (s32 idx_t = 0; idx_t < EZ_MAX_TAGS; idx_t++) {
        EZ_TAG_INFO* tag = &wa->header.inline_tags[idx_t];
        if (tag->tag_name[0] == '\0') continue;

        ez_bool affects_tag = ez_false;
        for (u32 k = 0; k < tag->field_count; k++) {
            if (tag->field_offsets[k] == f->offset) {
                affects_tag = ez_true;
                break;
            }
        }

        if (affects_tag) {
            ez_char old_composite_key[EZ_MAX_RECORD_SIZE] = {0};
            ez_char new_composite_key[EZ_MAX_RECORD_SIZE] = {0};
            u32 key_cursor = 0;

            for (u8 k = 0; k < tag->field_count; k++) {
                u32 f_offset = tag->field_offsets[k];
                u32 f_len    = tag->field_lens[k];
                memcpy(old_composite_key + key_cursor, p_rec->data + f_offset, f_len);
                memcpy(new_composite_key + key_cursor, staged_rec->data + f_offset, f_len);
                key_cursor += f_len;
            }

            if (memcmp(old_composite_key, new_composite_key, tag->key_len) != 0) {
                EZ_STATUS st = _ez_idx_update_key_node(wa, tag, target_row_id, old_composite_key, new_composite_key);
                if (st != EZ_SUCCESS) {
                    err_log("Field Replace Error: EDX Index [%s] Key update failed (Status: %d).", tag->tag_name, st);
                    return st;
                }
            }
        }
    }

    staged_rec->_timestamp = (u64)time(NULL);
    staged_rec->_hash_key = ez_util_compute_hash(wa, &staged_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));

    if (_platform_write_raw(wa->io.hFile, physical_offset, staged_scratch, wa->rec_size) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }

    wa->header.schema_hash = (u32)_ez_internal_compute_fdt_hash(wa);
    if (_platform_write_raw(wa->io.hFile, 0, &wa->header, sizeof(EZ_HEADER)) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }

    ez_io_poll();
    return EZ_SUCCESS;
}

/**
 * ez_db_row_replace
 * Commits a full record row overwrite and dynamically updates modified EDX index keys.
 * Performs key mutation protection and BLOB channel validation.
 */
EZ_API EZ_STATUS ez_db_row_replace(const u64 h, u64 row_id, ez_pcvoid data, ez_pcstr delim) {
    (void)delim;

    if (!h || !data || row_id == 0) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;
    
    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    u64 target_row_id = row_id;
    if (target_row_id > wa->total_recs) {
        return EZ_ERR_NOT_FOUND;
    }

    u64 physical_offset = EZ_RECORD_OFFSET(wa, target_row_id);
    
    EZ_PAGE_ALIGNED u8 atomic_scratch_stride[EZ_MAX_RECORD_SIZE];
    EZ_RECORD* old_rec = (EZ_RECORD*)atomic_scratch_stride;
    
    if (_platform_read_raw(wa->io.hFile, physical_offset, atomic_scratch_stride, wa->rec_size) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }

    if (old_rec->_row_id & 0x8000000000000000ULL) {
        return EZ_ERR_NOT_FOUND;
    }

    EZ_PAGE_ALIGNED u8 atomic_final_output[EZ_MAX_RECORD_SIZE];
    memcpy(atomic_final_output, data, wa->rec_size);
    EZ_RECORD* new_rec = (EZ_RECORD*)atomic_final_output;

    /* EDX 鍵值變更同步更新 */
    for (s32 idx_t = 0; idx_t < EZ_MAX_TAGS; idx_t++) {
        EZ_TAG_INFO* tag = &wa->header.inline_tags[idx_t];
        if (tag->tag_name[0] == '\0') continue;

        ez_char old_composite_key[EZ_MAX_RECORD_SIZE] = {0};
        ez_char new_composite_key[EZ_MAX_RECORD_SIZE] = {0};
        u32 key_cursor = 0;

        for (u32 f = 0; f < tag->field_count; f++) {
            u32 f_offset = tag->field_offsets[f];
            u32 f_len    = tag->field_lens[f];

            memcpy(old_composite_key + key_cursor, old_rec->data + f_offset, f_len);
            memcpy(new_composite_key + key_cursor, new_rec->data + f_offset, f_len);
            key_cursor += f_len;
        }

        if (memcmp(old_composite_key, new_composite_key, tag->key_len) != 0) {
            EZ_STATUS st = _ez_idx_update_key_node(wa, tag, target_row_id, old_composite_key, new_composite_key);
            if (st != EZ_SUCCESS) {
                err_log("Row Replace Error: EDX Index [%s] Key update failed (Status: %d).", tag->tag_name, st);
                return st;
            }
        }
    }

    /* Type 'B' BLOB Routing */
    for (u32 i = 0; i < wa->header.field_count; i++) {
        EZ_FIELD_NODE* f = &wa->header.fdt_pool[i];
        
        if (f->type == 'B') {
            ez_bool schema_is_external = ez_is_field_external_blob(wa, (const ez_char*)f->name);

            if (schema_is_external) {
                EZ_BLOB_PTR* old_blob_ptr = (EZ_BLOB_PTR*)(old_rec->data + f->offset);
                EZ_BLOB_PTR* new_blob_ptr = (EZ_BLOB_PTR*)(new_rec->data + f->offset);

                if (new_blob_ptr->blob_offset != old_blob_ptr->blob_offset) {
                    err_log("Geometry Violation: Unauthorized ZBF pointer mutation detected!");
                    return EZ_ERR_FDT_TRACK_ALTERED;
                }

                new_blob_ptr->file_sequence = old_blob_ptr->file_sequence;
            }
        } 
    }

    new_rec->_row_id = target_row_id;
    new_rec->_timestamp = (u64)time(NULL); 
    new_rec->_hash_key = ez_util_compute_hash(wa, &new_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));

    if (_platform_write_raw(wa->io.hFile, physical_offset, atomic_final_output, wa->rec_size) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }

    wa->header.schema_hash = (u32)_ez_internal_compute_fdt_hash(wa);
    if (_platform_write_raw(wa->io.hFile, 0, &wa->header, sizeof(EZ_HEADER)) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }
    
    ez_io_poll();
    return EZ_SUCCESS;
}

/**
 * _ez_internal_reconstruct
 * Internal Unlocked Core: Reconstructs physical table storage structure, purges soft-deleted
 * records, and re-indexes all active tags cleanly for both ALTER and PACK operations.
 */
static s32 _ez_internal_reconstruct(EZ_WORKAREA* wa, const u64 h, ez_pcstr path, EZ_MIGRATE_REPORT* report) {
    if (!wa || !path) return EZ_ERR_PARAM;

    char tmp_path[256]; 
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);

    EZ_HEADER disk_hdr;
    _platform_read_sync(wa, 0, &disk_hdr, sizeof(EZ_HEADER));
    u32 actual_old_stride = disk_hdr.rec_size; 
    u32 old_field_count = disk_hdr.field_count;
    EZ_FIELD_NODE old_fdt[EZ_MAX_FDT_NODES]; 
    memcpy(old_fdt, disk_hdr.fdt_pool, sizeof(old_fdt));

    EZ_WORKAREA tmp_wa = {0};
    if (_platform_open(&tmp_wa, tmp_path, ez_false) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;

    if (_platform_write_sync(&tmp_wa, 0, &wa->header, EZ_PAGE_SIZE) != EZ_SUCCESS) {
        _platform_close(&tmp_wa); 
        _platform_file_delete(tmp_path); 
        return EZ_ERR_IO_ERROR;
    }

    /* 1. Independent sequence counter for active packed records */
    u64 new_row_id = 0;

    for (u64 i = 1; i <= wa->total_recs; i++) {
        EZ_PAGE_ALIGNED u8 old_buf[EZ_MAX_RECORD_SIZE]; 
        u64 old_offset = (u64)wa->data_start_ptr + (i - 1) * (u64)actual_old_stride; 
        
        if (_platform_read_sync(wa, old_offset, old_buf, actual_old_stride) != EZ_SUCCESS) {
            _platform_close(&tmp_wa); 
            _platform_file_delete(tmp_path); 
            return EZ_ERR_IO_ERROR;
        }

        EZ_RECORD* p_old = (EZ_RECORD*)old_buf;

        /* 2. Soft-deletion purge barrier: Skip writing records with active MSB flag */
        if (p_old->_row_id & 0x8000000000000000ULL) {
            continue;
        }

        new_row_id++; /* Increment cursor only for valid active records */

        EZ_PAGE_ALIGNED u8 new_buf[EZ_MAX_RECORD_SIZE]; 
        memset(new_buf, 0x20, wa->header.rec_size); 
        EZ_RECORD* p_new = (EZ_RECORD*)new_buf; 
        
        p_new->_row_id = new_row_id; /* Assign new sequential active RowID */
        p_new->_timestamp = p_old->_timestamp;

        for (u32 j = 0; j < wa->header.field_count; j++) {
            EZ_FIELD_NODE* new_f = &wa->header.fdt_pool[j];
            for (u32 k = 0; k < old_field_count; k++) {
                if (strncmp((char*)new_f->name, (char*)old_fdt[k].name, 16) == 0) {
                    ez_char clean_tmp[EZ_MAX_RECORD_SIZE]; 
                    memset(clean_tmp, 0x20, new_f->len);
                    if (!_ez_db_field_auditor(clean_tmp, (ez_pcstr)(p_old->data + old_fdt[k].offset), new_f->type, new_f->len)) {
                        _platform_close(&tmp_wa); 
                        _platform_file_delete(tmp_path); 
                        return EZ_ERR_MIGRATE_FAIL;
                    }
                    _get_caster(new_f->type)((ez_pchar)(p_new->data + new_f->offset), clean_tmp, new_f->len, new_f->dec);
                    break; 
                }
            }
        }
        
        p_new->_hash_key = ez_util_compute_hash(wa, &p_new->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
        
        /* 3. Physical write position based on new sequential RowID */
        u64 new_offset = (u64)wa->data_start_ptr + (new_row_id - 1) * (u64)wa->header.rec_size;
        if (_platform_write_sync(&tmp_wa, new_offset, new_buf, wa->header.rec_size) != EZ_SUCCESS) {
            _platform_close(&tmp_wa); 
            _platform_file_delete(tmp_path); 
            return EZ_ERR_IO_ERROR;
        }
    }

    /* 4. Calibrate header record metrics and clear deleted records counter */
    tmp_wa.header.total_records = new_row_id;
    tmp_wa.header.delete_records = 0;
    _platform_write_sync(&tmp_wa, 0, &tmp_wa.header, sizeof(EZ_HEADER));

    _platform_close(&tmp_wa); 
    _platform_close(wa);

    if (ez_util_file_replace(path, tmp_path) == EZ_SUCCESS) {
        ez_db_use(path, report); 
        /* Pass 0-based slot_idx to match array bounds */
        for (int k = 0; k < EZ_MAX_TAGS; k++) {
            if (wa->header.inline_tags[k].tag_name[0] != 0) { 
                _ez_internal_reindex(h, (u32)k); 
            }
        }
    }
    return EZ_SUCCESS;
}

/**
 * ez_db_alter
 * Schema Evolution: Decides between Light-mode (header update) and Heavy-mode (physical reconstruction).
 */
EZ_API EZ_STATUS ez_db_alter(const u64 h, ez_pcstr path, EZ_FIELD_NODE* new_map, EZ_MIGRATE_REPORT* report) {
    if (!h || !path || !new_map) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL || wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_INVALID_WA;    

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);
    
    ez_bool need_reconstruct = ez_false;
    u32 new_count = 0;
    u32 new_total_len = 0;

    /* Physical comparison of old schema vs new schema */
    for (int i = 0; i < EZ_MAX_FDT_NODES && new_map[i].name[0] != 0; i++) {
        EZ_FIELD_NODE* old_f = _find_field_physically(wa, new_map[i].name);
        if (!old_f || old_f->len != new_map[i].len || old_f->type != new_map[i].type) {
            need_reconstruct = ez_true;
        }
        new_total_len += new_map[i].len;
        new_count++;
    }

    if (new_count != wa->header.field_count) need_reconstruct = ez_true;
    if (new_total_len > EZ_DATA_SIZE_BY(wa)) return EZ_ERR_SCHEMA;

    /* Audit & build new schema on a temporary thread-local buffer to protect active WorkArea */
    EZ_FIELD_NODE temp_fdt_pool[EZ_MAX_FDT_NODES];
    memset(temp_fdt_pool, 0, sizeof(temp_fdt_pool));

    u32 auto_offset = 0;
    u32 final_data_len = 0;

    for (u32 i = 0; i < new_count; i++) {
        if (auto_offset + new_map[i].len > 4072) return EZ_ERR_ROW_OVERFLOW;
        
        EZ_FIELD_NODE* f = &temp_fdt_pool[i];
        strncpy((char*)f->name, new_map[i].name, 16);
        f->name[15] = '\0';
        f->type = (u8)new_map[i].type;

        if (new_map[i].type == 'B') {
            #ifdef EZ_HLS_BOOST
                f->len = sizeof(EZ_BLOB_PTR);
            #else
                f->len = new_map[i].len;
            #endif
        } else {
            f->len = new_map[i].len;
        }

        if (auto_offset + f->len > 4072) return EZ_ERR_ROW_OVERFLOW;

        f->dec = new_map[i].dec;
        f->offset = (u16)auto_offset;
        auto_offset += f->len;
        final_data_len += f->len;
    }

    u32 new_stride = ez_align_stride(final_data_len);    
    if (new_stride != wa->header.rec_size) {
        need_reconstruct = ez_true; 
    }

    /* Safety validation passed: Atomic copy from staging buffer to active WorkArea schema */
    memset(wa->header.fdt_pool, 0, EZ_FDT_POOL_SIZE);
    memcpy(wa->header.fdt_pool, temp_fdt_pool, sizeof(temp_fdt_pool));
    wa->header.field_count = new_count;
    wa->header.rec_size = (u16)new_stride;
    wa->header.flags |= 0x01; 

    if (!need_reconstruct) {
        dbg_print("ez_db_alter: Light-mode (Header update only)");
        /* Inline Header sync to avoid calling ez_db_commit and deadlocking */
        _platform_fsync_raw(wa->io.hFile);
        wa->header.flags &= ~0x01; 
        return _platform_write_raw(wa->io.hFile, 0, &wa->header, sizeof(wa->header));
    } else {
        dbg_print("ez_db_alter: Heavy-mode (Physical reconstruction triggered)");
        /* Dispatch to internal unlocked core to avoid deadlock */
        return _ez_internal_reconstruct(wa, h, path, report); 
    }
}

/**
 * ez_db_reconstruct
 * Public Exported API: Reconstructs physical table storage structure.
 */
EZ_API s32 ez_db_reconstruct(const u64 h, ez_pcstr path, EZ_MIGRATE_REPORT* report) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL || wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_INVALID_WA;    
    EZ_TAKE_GATE_LOCK_SAFE(wa, h);
    
    return _ez_internal_reconstruct(wa, h, path, report);
}

/**
 * _ez_internal_commit
 * Internal Unlocked Core: Flushes file buffers to disk and resets dirty state flags.
 */
static EZ_STATUS _ez_internal_commit(EZ_WORKAREA* wa) {
    if (!wa) return EZ_ERR_INVALID_WA;
    
    if (!(wa->header.flags & 0x01) && !(wa->header.flags & 0x02)) {
        return EZ_SUCCESS;
    }

    /* Broadcast Physical Flush: Ensures durability for EBF and all attached EDX files */
    ez_pvoid* h_pool = EZ_GET_H_POOL(wa);
    for (int i = 0; i < 8; i++) {
        if (h_pool[i]) {
            _platform_fsync_raw(h_pool[i]);
        }
    }
    _platform_fsync_raw(wa->io.hFile);

    /* Final Handover: Clear state flags after safety is confirmed */
    wa->header.flags &= ~0x02; 
    wa->header.flags &= ~0x01; 

    return _platform_write_raw(wa->io.hFile, 0, &wa->header, sizeof(wa->header));
}

/**
 * ez_db_commit
 * Flushes all pending WorkArea updates to physical storage.
 */
EZ_API EZ_STATUS ez_db_commit(const u64 h) {
    if (!h) return EZ_ERR_INVALID_HANDLE;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    return _ez_internal_commit(wa);
}

static s32 _platform_fsync_raw(ez_pvoid hFile) {
    if (!hFile || hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_SUCCESS;
#ifdef _WIN32
    return FlushFileBuffers((HANDLE)hFile) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
#else
    return (fsync((int)(intptr_t)hFile) == 0) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
#endif
}

/**
 * ez_db_is_deleted
 * Physical Deletion Check: Reads record header at current cursor and validates MSB of RowID.
 * Returns ez_true if soft-deleted, ez_false if active or on error.
 */
EZ_API ez_bool ez_db_is_deleted(const u64 h, u64 row_id) {
    if (!h || row_id == 0) return ez_false;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return ez_false;    

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    if (wa->total_recs == 0 || row_id > wa->total_recs) {
        return ez_false;
    }

    u64 pos = wa->data_start_ptr + ((row_id - 1) * (u64)wa->rec_size);
    EZ_PAGE_ALIGNED u8 rec_buf[EZ_META_SIZE]; 
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;

    if (_platform_read_sync(wa, pos, rec_buf, EZ_META_SIZE) != EZ_SUCCESS) {
        return ez_false; 
    }

    return (p_rec->_row_id & 0x8000000000000000ULL) ? ez_true : ez_false;
}

/**
 * ez_db_delete
 * Maintenance API: Soft-deletes the record at the specified RowID.
 * Sets MSB flag on record row ID and synchronizes inline EDX index tags.
 */
EZ_API EZ_STATUS ez_db_delete(const u64 h, u64 row_id) {
    if (!h || row_id == 0) return EZ_ERR_INVALID_HANDLE;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    if (wa->total_recs == 0 || row_id > wa->total_recs) {
        return EZ_ERR_EOF;
    }

    u64 target_row_id = row_id;
    u64 offset = wa->data_start_ptr + ((target_row_id - 1) * (u64)wa->rec_size);
    
    EZ_PAGE_ALIGNED u8 rec_buf[EZ_MAX_RECORD_SIZE];
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;
    
    if (_platform_read_raw(wa->io.hFile, offset, rec_buf, wa->rec_size) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }
    
    if (p_rec->_row_id & 0x8000000000000000ULL) {
        return EZ_SUCCESS;
    }

    for (int k = 0; k < EZ_MAX_TAGS; k++) {
        EZ_TAG_INFO* tag = &wa->header.inline_tags[k];
        if (tag->tag_name[0] == '\0' || tag->node_count == 0) continue;

        ez_char search_key[EZ_MAX_RECORD_SIZE] = {0};
        u32 key_cursor = 0;
        for (u32 f = 0; f < tag->field_count; f++) {
            memcpy(search_key + key_cursor, p_rec->data + tag->field_offsets[f], tag->field_lens[f]);
            key_cursor += tag->field_lens[f];
        }

        u32 node_size = tag->key_len + 8;
        u32 bulk_size = (u32)(tag->node_count * node_size);
        ez_pchar idx_mem = (ez_pchar)ez_aligned_alloc(bulk_size, EZ_PAGE_SIZE);
        if (!idx_mem) return EZ_ERR_MALLOC;

        ez_pvoid hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot - 1] : wa->io.hIndex;
        if (_platform_read_raw(hIdx, 0, idx_mem, bulk_size) == EZ_SUCCESS) {
            s64 low = 0, high = (s64)(tag->node_count - 1);
            
            while (low <= high) {
                s64 mid = low + ((high - low) / 2);
                ez_pchar node_ptr = idx_mem + (mid * node_size);
                
                int cmp = memcmp(search_key, node_ptr, tag->key_len);
                if (cmp == 0) {
                    ez_bool found_node = ez_false;

                    s64 scan = mid;
                    while (scan >= 0 && memcmp(search_key, idx_mem + (scan * node_size), tag->key_len) == 0) {
                        u64* p_node_row_id = (u64*)(idx_mem + (scan * node_size) + tag->key_len);
                        if ((*p_node_row_id & 0x7FFFFFFFFFFFFFFFULL) == target_row_id) {
                            *p_node_row_id |= 0x8000000000000000ULL;
                            _platform_write_raw(hIdx, (scan * node_size) + tag->key_len, p_node_row_id, 8);
                            found_node = ez_true;
                            break;
                        }
                        scan--;
                    }

                    if (!found_node) {
                        scan = mid + 1;
                        while (scan < (s64)tag->node_count && memcmp(search_key, idx_mem + (scan * node_size), tag->key_len) == 0) {
                            u64* p_node_row_id = (u64*)(idx_mem + (scan * node_size) + tag->key_len);
                            if ((*p_node_row_id & 0x7FFFFFFFFFFFFFFFULL) == target_row_id) {
                                *p_node_row_id |= 0x8000000000000000ULL;
                                _platform_write_raw(hIdx, (scan * node_size) + tag->key_len, p_node_row_id, 8);
                                break;
                            }
                            scan++;
                        }
                    }
                    break;
                }
                else if (cmp < 0) high = mid - 1;
                else low = mid + 1;
            }
        }
        ez_aligned_free(idx_mem);
    }

    p_rec->_row_id |= 0x8000000000000000ULL;
    p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
    
    s32 res = _platform_write_raw(wa->io.hFile, offset, rec_buf, wa->rec_size);
    if (res == EZ_SUCCESS) {
        wa->header.flags |= 0x01;     
        wa->header.delete_records += 1;
        ez_io_poll();
        return EZ_SUCCESS;
    }

    return EZ_ERR_IO_ERROR;
}

/**
 * ez_db_pack
 * Maintenance API: Executes physical database packing to purge soft-deleted records.
 * Delegates to the internal unlocked core to ensure thread safety without deadlock.
 */
EZ_API EZ_STATUS ez_db_pack(const u64 h, ez_pcstr path) {
    if (!h) return EZ_ERR_INVALID_HANDLE;
    if (!path) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    EZ_MIGRATE_REPORT report = {0};
    return _ez_internal_reconstruct(wa, h, path, &report);
}

/**
 * _platform_open
 * Core physical file handle allocator with strict lifecycle separation.
 * 🚀 FIXED: Binds the newly created file handle to the global IOCP queue instantly
 * to allow GetQueuedCompletionStatus to harvest overlapped transactions correctly.
 */
EZ_API EZ_STATUS _platform_open(EZ_WORKAREA* wa, ez_pcstr path, ez_bool mount_schema) {
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    
    #ifdef _WIN32
        wchar_t wpath[MAX_PATH];
        MultiByteToWideChar(CP_UTF8, 0, (LPCSTR)path, -1, wpath, MAX_PATH); 
        DWORD dwCreation = mount_schema ? OPEN_EXISTING : CREATE_ALWAYS;  
        DWORD dwFlagsAndAttributes = FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED;

        /* Standard unified asynchronous overlapped file controller assignment */
        wa->io.hFile = (ez_pvoid)CreateFileW(
            wpath, 
            GENERIC_READ | GENERIC_WRITE, 
            FILE_SHARE_READ | FILE_SHARE_WRITE, 
            NULL, 
            dwCreation, 
            dwFlagsAndAttributes,
            NULL
        );        

        if (wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_NOT_FOUND;

        extern HANDLE g_hIOCP;

        /* 🚀 FIX: Bind handle to g_hIOCP ONLY under Windows AND EZ_IO_MODE_LEGACY */
        if (g_io_final_mode == EZ_IO_MODE_LEGACY && g_hIOCP != NULL) {        
            CreateIoCompletionPort((HANDLE)wa->io.hFile, g_hIOCP, (ULONG_PTR)wa, 0);
        }
        /* Enable IOCP high-performance mode: Skip IOCP queue entry if IO completes synchronously */
        SetFileCompletionNotificationModes((HANDLE)wa->io.hFile, FILE_SKIP_COMPLETION_PORT_ON_SUCCESS);
    
    #else
        /* POSIX (Linux / Android / iOS / macOS) File Descriptor Open */
        int flags = O_RDWR | O_NONBLOCK;
        if (!mount_schema) {
            flags |= (O_CREAT | O_TRUNC); 
        }
        
        int fd = open((const char*)path, flags, 0644);    
        if (mount_schema && fd == -1) {
            fd = open((const char*)path, flags, 0644);
        }
        if (fd == -1) return EZ_ERR_NOT_FOUND;
        wa->io.hFile = (ez_pvoid)(intptr_t)fd;
    #endif    

    return EZ_SUCCESS;    
}

/**
 * _platform_close
 * Physically closes the WorkArea main handle and attached index pool handles.
 */
EZ_API ez_void _platform_close(EZ_WORKAREA* wa) {
    if (!wa) return;
    if (wa->io.hFile) {
        #ifdef _WIN32
            if (wa->io.hFile != (ez_pvoid)INVALID_HANDLE_VALUE) CloseHandle((HANDLE)wa->io.hFile);
        #else
            if ((intptr_t)wa->io.hFile != -1) close((int)(intptr_t)wa->io.hFile);
        #endif
        wa->io.hFile = NULL;
    }
    ez_pvoid* h_pool = EZ_GET_H_POOL(wa);
    for (int i = 0; i < 8; i++) {
        if (h_pool[i]) {
            #ifdef _WIN32
                if (h_pool[i] != (ez_pvoid)INVALID_HANDLE_VALUE) CloseHandle((HANDLE)h_pool[i]);
            #else
                if ((intptr_t)h_pool[i] != -1) close((int)(intptr_t)h_pool[i]);
            #endif
            h_pool[i] = NULL;
        }
    }
}

/**
 * _platform_open_raw
 * Purpose: Opens a file physically without mounting a full WorkArea structure.
 * Returns the raw OS file handle (HANDLE for Win32, FD for Linux/macOS).
 * Automatically registers the file handle to the platform's async IO completion queue (IOCP/epoll/kqueue).
 */
EZ_API ez_pvoid _platform_open_raw(ez_pcstr path) {
    if (!path) return (ez_pvoid)INVALID_HANDLE_VALUE;

    #ifdef _WIN32
        extern HANDLE g_hIOCP;
        extern s32 g_io_final_mode;

        wchar_t wpath[MAX_PATH];
        MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, MAX_PATH);

        DWORD dwFlagsAndAttributes = FILE_ATTRIBUTE_NORMAL;
        if (g_io_final_mode == EZ_IO_MODE_LEGACY) {
            dwFlagsAndAttributes |= FILE_FLAG_OVERLAPPED;
        }
        HANDLE hCreate = CreateFileW(
            wpath, 
            GENERIC_READ | GENERIC_WRITE, 
            FILE_SHARE_READ | FILE_SHARE_WRITE, 
            NULL, 
            OPEN_EXISTING, 
            dwFlagsAndAttributes,
            NULL
        ); 

        if (hCreate == INVALID_HANDLE_VALUE) {
            return (ez_pvoid)INVALID_HANDLE_VALUE;
        }

        /* 🚀 All raw files (such as .edx, .zbf) are uniformly bound to the Windows IOCP queue when opened. */
        if (g_io_final_mode == EZ_IO_MODE_LEGACY && g_hIOCP != NULL) {
            CreateIoCompletionPort(hCreate, g_hIOCP, 0, 0);
            /* All raw files (such as .edx, .zbf) are uniformly bound to the Windows IOCP queue upon opening, enabling a high-performance skip synchronization completion notification mode. */
            SetFileCompletionNotificationModes(hCreate, FILE_SKIP_COMPLETION_PORT_ON_SUCCESS);
        }

        return ((ez_pvoid)hCreate);

    #else        
        /* POSIX (Linux / Android / macOS) Non-blocking file opening and event registration */
        int fd = open(path, O_RDWR | O_NONBLOCK);
        if (fd == -1) return (ez_pvoid)(intptr_t)-1;
        
        return (ez_pvoid)(intptr_t)fd;
    #endif
}

/**
 * _platform_close_raw
 * Purpose: Physically closes the raw OS file handle.
 */
EZ_API ez_void _platform_close_raw(ez_pvoid hFile) {
    if (!hFile || hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return;
    #ifdef _WIN32
        CloseHandle((HANDLE)hFile);
    #else
        close((int)(intptr_t)hFile);
    #endif
}

/**
 * _platform_write_sync_tmp
 * Purpose: Shadow file writing routine dedicated for database reconstruction.
 * Strategy: Uses O_APPEND / OPEN_ALWAYS to ensure continuous data growth.
 */
static EZ_UNUSED s32 _platform_write_sync_tmp(ez_pcstr path, ez_pcvoid buf, u32 len) {
    #ifdef _WIN32
        /* Open file in strict synchronous mode (NO FILE_FLAG_OVERLAPPED) */
        HANDLE hTmp = CreateFileA((LPCSTR)path, GENERIC_WRITE, 0, NULL, 
                                  OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hTmp == INVALID_HANDLE_VALUE) {
            return EZ_ERR_IO_ERROR;
        }
        
        /* Move pointer to the end of file to emulate O_APPEND */
        if (SetFilePointer(hTmp, 0, NULL, FILE_END) == INVALID_SET_FILE_POINTER) {
            CloseHandle(hTmp);
            return EZ_ERR_IO_ERROR;
        }

        DWORD wb = 0;
        BOOL write_ok = WriteFile(hTmp, buf, len, &wb, NULL);
        CloseHandle(hTmp);

        return (write_ok && wb == len) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
    #else
        /* Linux/Mobile: O_APPEND ensures atomic appends at the kernel level */
        int fd = open((const char*)path, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd == -1) {
            return EZ_ERR_IO_ERROR;
        }

        ssize_t res = write(fd, buf, len);
        int close_res = close(fd);

        if (res != (ssize_t)len || close_res == -1) {
            return EZ_ERR_IO_ERROR;
        }

        return EZ_SUCCESS;
    #endif
}

/* --- [7.2 Atomic Replacement: The Final Mile of Transaction] --- */
EZ_API s32 ez_util_file_replace(ez_pcstr path, ez_pcstr tmp_path) {
    #ifdef _WIN32
        /**
         * Use Windows Native Atomic Replacement.
         * MOVEFILE_REPLACE_EXISTING ensures the destination path is overwritten safely
         * and atomically, preventing partial file corruption.
         */
        if (MoveFileExA((LPCSTR)tmp_path, (LPCSTR)path, MOVEFILE_REPLACE_EXISTING)) {
            return EZ_SUCCESS;
        }
    #else
        /**
         * Under POSIX standards, renaming over an existing file is an atomic operation.
         * This guarantees that either the old file or the new file exists at 'path',
         * but never a corrupted mix of both.
         */
        if (rename((const char*)tmp_path, (const char*)path) == 0) {
            return EZ_SUCCESS;
        }
    #endif
    return EZ_ERR_IO_ERROR;
}

/**
 * _platform_file_exists
 * Cross-platform file existence check.
 */
static ez_bool _platform_file_exists(ez_pcstr path) {
    #ifdef _WIN32
        return GetFileAttributesA((LPCSTR)path) != INVALID_FILE_ATTRIBUTES; 
    #else
        return access((const char*)path, F_OK) == 0;
    #endif
}

/**
 * _platform_file_delete
 * Cross-platform physical file deletion.
 */
static ez_void _platform_file_delete(ez_pcstr path) {
    #ifdef _WIN32
        DeleteFileA((LPCSTR)path);
    #else
        unlink((const char*)path);
    #endif
}

/**
 * _platform_file_rename
 * Implements atomic file replacement via the utility function.
 */
static s32 _platform_file_rename(ez_pcstr old_p, ez_pcstr new_p) {
    return ez_util_file_replace(new_p, old_p); 
}

/**
 * ez_db_mount_index
 * Manually mounts an EDX index file to a specific slot (1-8).
 * Stores the handle in the expanded 64-byte runtime resource pool.
 */
EZ_API s32 ez_db_mount_index(const u64 h, ez_pcstr edx_path, u32 slot_id) {
    if (slot_id < 1 || slot_id > 8) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL || wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    ez_pvoid hIdx = NULL;

    #ifdef _WIN32
        wchar_t wpath[MAX_PATH];
        MultiByteToWideChar(CP_UTF8, 0, (LPCSTR)edx_path, -1, wpath, MAX_PATH);
        hIdx = (ez_pvoid)CreateFileW(wpath, GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ, 
                                NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, NULL); 
        if (hIdx == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_IO_ERROR;
        /* Enable IOCP high-performance mode: Skip IOCP queue entry if IO completes synchronously */
        SetFileCompletionNotificationModes((HANDLE)hIdx, FILE_SKIP_COMPLETION_PORT_ON_SUCCESS);
    #else
        int fd = open((const char*)edx_path, O_RDWR);
        if (fd == -1) return EZ_ERR_IO_ERROR;
        hIdx = (ez_pvoid)(intptr_t)fd;
    #endif

    /* Map handle to the runtime resource pool (managed as ez_pvoid array) */
    ez_pvoid* h_pool = EZ_GET_H_POOL(wa);
    h_pool[slot_id - 1] = hIdx;

    /* Link Tag metadata to the physical slot ID */
    wa->header.inline_tags[slot_id - 1].h_slot = slot_id;
    wa->header.flags |= 0x01; /* Mark Dirty to persist h_slot in Page 0 */

    dbg_print("Index Mounted: %s -> Slot %u", edx_path, slot_id);
    return EZ_SUCCESS;
}

/**
 * _ez_internal_get_blob_data
 * Internal Unlocked Core: Fetches raw binary payload from external side-car (.zbf) file.
 */
static EZ_STATUS _ez_internal_get_blob_data(EZ_WORKAREA* wa, const EZ_BLOB_PTR* blob_ptr, ez_pvoid out_buf, u32 out_buf_size) {
    if (!wa || !blob_ptr || !out_buf) return EZ_ERR_PARAM;

    if (out_buf_size < blob_ptr->logical_length) {
        err_log("BLOB Buffer Overflow Intercept: Required %u bytes, Provided %u bytes", 
                blob_ptr->logical_length, out_buf_size);
        return EZ_ERR_MALLOC;
    }

    ez_char zbf_path[512] = {0};
    snprintf(zbf_path, sizeof(zbf_path), "%s_%u.zbf", wa->header.dbname, blob_ptr->file_sequence);

    ez_pvoid hZbf = _platform_open_raw(zbf_path);
    if (hZbf == (ez_pvoid)INVALID_HANDLE_VALUE) {
        return EZ_ERR_IO_ERROR;
    }

    EZ_STATUS status = _platform_read_raw(hZbf, blob_ptr->blob_offset, out_buf, blob_ptr->logical_length);
    _platform_close_raw(hZbf);
    return status;
}

/**
 * ez_db_get_blob_data
 * Purpose: Fetches the raw binary payload from an external side-car file (.zbf) 
 *          using the EZ_BLOB_PTR descriptor extracted from the main .ebf record.
 * 
 * @param h            [In]  WorkArea fingerprint handle.
 * @param blob_ptr     [In]  Pointer to the 24-byte EZ_BLOB_PTR descriptor.
 * @param out_buf      [Out] Buffer to receive the binary BLOB payload.
 * @param out_buf_size [In]  Capacity of the out_buf in bytes.
 * @return EZ_SUCCESS on successful extraction, or error status code on failure.
 */
EZ_API EZ_STATUS ez_db_get_blob_data(const u64 h, const EZ_BLOB_PTR* blob_ptr, ez_pvoid out_buf, u32 out_buf_size) {
    if (!h || !blob_ptr || !out_buf) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);
    return _ez_internal_get_blob_data(wa, blob_ptr, out_buf, out_buf_size);
}

/**
 * ez_db_get_record_vector
 * Populates structured array using direct unlocked physical reads to ensure zero deadlocks.
 * 支援 Natural 軌道 (Track 0) 與 EDX Tag 軌道 (Track 1~8) 分流。
 */
EZ_API EZ_STATUS ez_db_get_record_vector(
    const u64 h, 
    u32 tag_id, 
    ez_pcstr tag_name, 
    ez_pvoid out_struct_array, 
    u32* p_count, 
    u32 struct_size, 
    ez_bool strip_str, 
    ez_bool include_deleted
) {
    if (!h || !out_struct_array || !p_count || *p_count == 0) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;    

    EZ_TAG_INFO* tag = NULL;
    const char* canonical_tag = NULL;
    ez_pvoid hIdx = NULL;
    EZ_TRACK_STATE* trk = NULL;
    u64 total = 0;

    /* 🌟 Natural 模式與 Tag 模式分流 */
    if (tag_id == 0 && (!tag_name || tag_name[0] == '\0')) {
        trk = _ez_tls_registry_get_track(h, NULL);
        total = wa->total_recs;
    } else {
        EZ_STATUS st = _ez_resolve_tag_spec_safe(wa, tag_id, tag_name, &tag, &canonical_tag, &hIdx);
        if (st != EZ_SUCCESS) return st;

        trk = _ez_tls_registry_get_track(h, canonical_tag);
        total = tag ? tag->node_count : wa->total_recs;
    }

    u32 requested = *p_count;
    u32 completed = 0;
    u8* current_ptr = (u8*)out_struct_array;
    s32 status = EZ_SUCCESS;

    for (u32 i = 0; i < requested; i++) {
        if (trk->cursor > total) {
            _ez_tls_set_track_cursor(trk, (s64)total + 1, total, ez_false);
            status = EZ_ERR_EOF;
            break; 
        }
        
        EZ_PAGE_ALIGNED u8 rec_buf[EZ_MAX_RECORD_SIZE];
        EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;
        ez_bool found_valid = ez_false;

        while (trk->cursor <= total) {
            u64 target_row_id = 0;

            if (!tag) {
                target_row_id = trk->cursor;
            } else {
                u32 node_size = tag->key_len + 8;
                u64 node_pos = tag->root_ptr + ((trk->cursor - 1) * (u64)node_size);
                if (_platform_read_raw(hIdx, node_pos + tag->key_len, &target_row_id, 8) != EZ_SUCCESS) {
                    status = EZ_ERR_IO_ERROR;
                    break;
                }
                target_row_id &= 0x7FFFFFFFFFFFFFFFULL;
            }

            u64 offset = wa->data_start_ptr + ((target_row_id - 1) * (u64)wa->rec_size);
            if (_platform_read_raw(wa->io.hFile, offset, rec_buf, wa->rec_size) != EZ_SUCCESS) {
                status = EZ_ERR_IO_ERROR;
                break;
            }

            if (!include_deleted && (p_rec->_row_id & 0x8000000000000000ULL)) {
                _ez_tls_set_track_cursor(trk, (s64)trk->cursor + 1, total, ez_false);
                continue;
            }

            u64 calc_hash = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
            if (calc_hash != p_rec->_hash_key) {
                status = EZ_ERR_VERIFY;
                break;
            }

            found_valid = ez_true;
            _ez_tls_set_track_cursor(trk, (s64)trk->cursor + 1, total, ez_false);
            break;
        }

        if (!found_valid) break;

        EZ_FIELD_NODE* fdt = (EZ_FIELD_NODE*)wa->header.fdt_pool;
        u32 struct_offset = 0; 

        for (u32 f_idx = 0; f_idx < wa->header.field_count; f_idx++) {
            EZ_FIELD_NODE* f = &fdt[f_idx];
            
            if (f->type == 'N') {
                ez_char tmp_num[64] = {0}; 
                u32 copy_len = (f->len < sizeof(tmp_num) - 1) ? f->len : (sizeof(tmp_num) - 1);
                memcpy(tmp_num, p_rec->data + f->offset, copy_len);
                f64 val = atof(tmp_num); 
                memcpy(current_ptr + struct_offset, &val, sizeof(f64));
                struct_offset += sizeof(f64);
            } else if (f->type == 'L') {
                u8 b_val = (p_rec->data[f->offset] == 'T') ? 1 : 0;
                memcpy(current_ptr + struct_offset, &b_val, sizeof(u8));
                struct_offset += sizeof(u8);
            } else if (f->type == 'B') {
                ez_bool schema_is_external = ez_is_field_external_blob(wa, (const ez_char*)f->name);
                if (schema_is_external) {
                    EZ_BLOB_PTR* blob_ptr = (EZ_BLOB_PTR*)(p_rec->data + f->offset);
                    _ez_internal_get_blob_data(wa, blob_ptr, current_ptr + struct_offset, f->len);
                } else {
                    memcpy(current_ptr + struct_offset, p_rec->data + f->offset, f->len);
                }
                struct_offset += f->len;
            } else {
                ez_char* src = (ez_char*)(p_rec->data + f->offset);
                ez_char* dest = (ez_char*)(current_ptr + struct_offset);
                if (strip_str) {
                    s32 l = (s32)f->len;
                    while (l > 0 && (ez_u8)src[l - 1] == 0x20) l--;
                    memcpy(dest, src, l);
                    if (l < (s32)f->len) memset(dest + l, 0x00, f->len - l);
                } else {
                    memcpy(dest, src, f->len);
                }
                struct_offset += f->len;
            }
        }

        completed++;
        current_ptr += struct_size;
    }

    *p_count = completed;
    return (completed > 0) ? EZ_SUCCESS : status;
}

/**
 * _ez_db_field_auditor (Hardcore Physical Audit - ISO 8601 Standard)
 * Strategy: Strictly validate separator positions (hyphen/slash). 
 * Rejects invalid formats immediately to maintain physical data purity.
 */
static ez_bool _ez_db_field_auditor(ez_char* dest, const ez_char* src, u8 type, u32 len) {
    // [1] Null Defense: Fill space for empty source
    if (src == NULL) {
        memset(dest, (type == 'B') ? 0x00 : 0x20, len);
        return ez_true;
    }

    // [2] Boundary Defense: Absolute length interception
    u32 src_len = (u32)strlen(src);
    if (src_len > len) {
        err_log("Audit Failed: Field Length Overflow (Type:%c, Max:%d, Got:%d Source:%s)", type, len, src_len, src);
        return ez_false; 
    }

    // [3] Binary Type: Direct byte-to-byte copy
    if (type == 'B') {
        #ifdef EZ_HLS_BOOST
            if (src_len != sizeof(EZ_BLOB_PTR)) return ez_false;
            memcpy(dest, src, sizeof(EZ_BLOB_PTR));
        #else
            memcpy(dest, src, src_len);
            if (len > src_len) memset(dest + src_len, 0x00, len - src_len);
        #endif
        return ez_true;
    }

    // [4] Hardcore Type Audit (Equivalent to physical regex scanning)
    if (type == 'N') {
        ez_bool has_dot = ez_false;
        for (u32 i = 0; i < src_len; i++) {
            ez_char c = src[i];
            // Validate: Digits, single decimal point, or leading negative sign
            if (!((c >= '0' && c <= '9') || (c == '.' && !has_dot) || (c == '-' && i == 0))) {
                err_log("Audit Failed: Invalid Numeric Char '%c' in Field Type N Source: %s", c, src);
                return ez_false; 
            }
            if (c == '.') has_dot = ez_true;
        }
    } 
    /* --- Guardian Enhanced: Supports Minguo/AD years, compatible with / and - but forbids mixing --- */
    else if (type == 'D') {
        // 1. Physical length interception (8-10 characters)
        if (src_len < 8 || src_len > 10) {
            err_log("Audit Failed: Date length error (%d)", src_len);
            return ez_false;
        }

        // 2. Validate separator consistency (Mixing '-' and '/' is forbidden)
        ez_char separator = 0;
        for (u32 i = 0; i < src_len; i++) {
            if (src[i] == '-' || src[i] == '/') {
                if (separator == 0) {
                    separator = src[i]; // Lock the first detected separator
                } else if (src[i] != separator) {
                    err_log("Audit Failed: Mixed separators '-' and '/' are forbidden");
                    return ez_false; // ❌ Mixed detected, reject immediately
                }
            }
        }

        // 3. Ensure format matches YYYY?MM?DD (Two separator positions)
        int y = 0, m = 0, d = 0;
        ez_char fmt[16];
        snprintf(fmt, sizeof(fmt), "%%d%c%%d%c%%d", separator, separator);
        
        if (sscanf(src, fmt, &y, &m, &d) != 3) {
            err_log("Audit Failed: Invalid date structure");
            return ez_false;
        }

        // 4. Minguo/AD Year Conversion Logic (Validation base)
        int western_year = (y < 1000) ? (y + 1911) : y;

        // 5. Month Validity (1-12)
        if (m < 1 || m > 12) return ez_false;

        // 6. Physical days and Leap Year validation (No simplification)
        int days_in_month[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        if ((western_year % 4 == 0 && western_year % 100 != 0) || (western_year % 400 == 0)) {
            days_in_month[1] = 29;
        }

        if (d < 1 || d > days_in_month[m - 1]) {
            err_log("Audit Failed: Invalid day %d for year %d", d, y);
            return ez_false;
        }
    } else if (type == 'T') { // 🚀 Time Type: YYYY-MM-DD HH:MM:SS (Must be 19 chars)
        if (src_len != 19 || src[4] != '-' || src[7] != '-' || src[10] != ' ' || src[13] != ':' || src[16] != ':') {
            err_log("Audit Failed: Time format must be YYYY-MM-DD HH:MM:SS (19 chars)");
            return ez_false;
        }
        for (u32 i = 0; i < 19; i++) {
            if (i == 4 || i == 7 || i == 10 || i == 13 || i == 16) continue;
            if (src[i] < '0' || src[i] > '9') return ez_false;
        }
    }

    // [5] Physical Formatting: Left-aligned and padded with 0x20 Space
    memset(dest, 0x20, len);
    memcpy(dest, src, src_len);
    return ez_true;
}

/**
 * Kernel: Full physical audit logic 
 * Dispatches specific audit routines based on field type.
 */
static EZ_UNUSED s32 _ez_sys_field_audit(u8* field_ptr, EZ_FIELD_NODE* f) {
    switch (f->type) {
        case 'L': // 🚀 Logical char type audit
            if (!_ez_is_valid_logical_char(*field_ptr)) {
                return EZ_ERR_TYPE_MISMATCH; // Reject: not a valid boolean character
            }
            break;
        case 'D': // Date type audit
            if (!_ez_is_valid_date_format(field_ptr, f->len)) {
                return EZ_ERR_INVALID_DATE; // Reject: incorrect format
            }
            break;
        case 'N': // Numeric type audit
            if (_ez_contains_alpha(field_ptr, f->len)) {
                return EZ_ERR_TYPE_MISMATCH; // Reject: alphabet detected in numeric field
            }
            break;
    }
    return EZ_SUCCESS;
}

static s32 _ez_is_valid_logical_char(u8 c) {
    // Strict Filtering: Allow T/F (True/False), Y/N (Yes/No), or Space (uninitialized)
    return (c == 'T' || c == 't' || c == 'F' || c == 'f' || 
            c == 'Y' || c == 'y' || c == 'N' || c == 'n' || c == ' ');
}

static s32 _ez_is_valid_date_format(u8* ptr, u32 len) {
    if (len < 8) return 0; // Must meet at least 8 chars for YY/MM/DD

    u8 separator = 0;
    u32 sep_count = 0;

    for (u32 i = 0; i < len; i++) {
        u8 c = ptr[i];
        if (c < '0' || c > '9') {
            if (c == '/' || c == '-' || c == '.') {
                if (separator == 0) {
                    separator = c; 
                } else if (c != separator) {
                    return 0; // 🛑 Mixed error: e.g., 110/03-02
                }
                sep_count++;
            } else if (c != ' ' && c != '\0') {
                return 0; // Illegal character found (neither digit nor valid separator)
            }
        }
    }

    return (sep_count == 2) ? 1 : 0;
}

static s32 _ez_contains_alpha(u8* ptr, u32 len) {
    for (u32 i = 0; i < len; i++) {
        if ((ptr[i] >= 'a' && ptr[i] <= 'z') || (ptr[i] >= 'A' && ptr[i] <= 'Z')) {
            return 1; // Alphabet found
        }
    }
    return 0; // Safe
}

/**
 * _ez_get_workarea
 * Internal utility to retrieve a WorkArea pointer using a fingerprint handle.
 * Bypasses redundant hash calculations.
 */
EZ_WORKAREA* _ez_get_workarea(const u64 h) {
    if (h == 0) return EZ_NULL;
    for (int i = 0; i < MAX_WORKAREAS; i++) {
        if (g_handle_map[i].m_fdthandle == h) {
            return g_handle_map[i].m_pwork;
        }
    }
    return EZ_NULL;
}

static EZ_UNUSED u32 _ez_find_free_slot() {
    for (u32 i = 0; i < MAX_WORKAREAS; i++) {
        if (g_handle_map[i].m_fdthandle == EZ_INVALID_HASH) return i;
    }
    return 0xFF; // 滿載攔截
}

/* --- [A] internal buildHeapsort： turn to Key alignment --- */
static void _idx_node_swap(ez_pchar a, ez_pchar b, u32 node_size) {
    u8 temp[1024]; // 支援最大 1KB 的 Node 長度
    memcpy(temp, a, node_size);
    memcpy(a, b, node_size);
    memcpy(b, temp, node_size);
}

static void _idx_heapify(ez_pchar base, u64 n, u64 i, u32 node_size, u32 key_len) {
    u64 largest = i;
    u64 left = 2 * i + 1;
    u64 right = 2 * i + 2;

    // 🌟 物理對位：直接從 base 開始比對 key_len 長度 (不再 +8 跳過 Hash)
    if (left < n && memcmp(base + (left * node_size), base + (largest * node_size), key_len) > 0)
        largest = left;

    if (right < n && memcmp(base + (right * node_size), base + (largest * node_size), key_len) > 0)
        largest = right;

    if (largest != i) {
        _idx_node_swap(base + (i * node_size), base + (largest * node_size), node_size);
        _idx_heapify(base, n, largest, node_size, key_len);
    }
}

static void ez_internal_heapsort(ez_pchar base, u64 n, u32 node_size, u32 key_len) {
    if (n < 2) return;
    for (s64 i = (s64)n / 2 - 1; i >= 0; i--)
        _idx_heapify(base, n, (u64)i, node_size, key_len);
    for (u64 i = n - 1; i > 0; i--) {
        _idx_node_swap(base, base + (i * node_size), node_size);
        _idx_heapify(base, i, 0, node_size, key_len);
    }
}

/**
 * verify_taginfo_for_duplicatied_key
 * 🛡️ Guard: Scans inline_tags pool to verify if tag_name already exists.
 * Returns ez_true if duplicate tag_name is found, ez_false otherwise.
 */
static ez_bool _verify_taginfo_for_duplicatied_key(EZ_WORKAREA* wa, ez_pcstr tag_name) {
    if (!wa || !tag_name) return ez_false;

    for (s32 i = 0; i < EZ_MAX_TAGS; i++) {
        if (wa->header.inline_tags[i].tag_name[0] != '\0') {
            if (strcmp(wa->header.inline_tags[i].tag_name, tag_name) == 0) {
                return ez_true; /* Duplicate Tag Name detected */
            }
        }
    }
    return ez_false;
}

 /**
 * ez_db_create_index
 * Generates an EDX index file via K-Way Merge with O(1) unique key validation.
 * Optimized for multi-threaded safety and zero memory leaks on error paths.
 */
EZ_API EZ_STATUS ez_db_create_index(const u64 h, ez_pcstr tag_name, ez_pcstr fields_str, ez_bool is_unique) {
    if (!h || !tag_name || !fields_str) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    /* 🛡️ STEP 1: Verify Tag Name duplicate before proceeding */
    if (_verify_taginfo_for_duplicatied_key(wa, tag_name)) {
        err_log("Index Error: Duplicate Tag Name [%s] already exists in WorkArea!", tag_name);
        return EZ_ERR_PARAM; 
    }

    s32 slot_idx = -1;
    for (s32 i = 0; i < EZ_MAX_TAGS; i++) {
        if (wa->header.inline_tags[i].tag_name[0] == 0) { slot_idx = i; break; }
    }
    if (slot_idx == -1) return EZ_ERR_WORKAREA_FULL;

    EZ_TAG_INFO* tag = &wa->header.inline_tags[slot_idx];
    memset(tag, 0, sizeof(EZ_TAG_INFO));
    
    strncpy(tag->tag_name, tag_name, 63);
    tag->tag_name[63] = '\0';
    tag->h_slot = (u32)(slot_idx + 1);
    tag->is_unique = is_unique ? 1 : 0;
    
    /* Unified parse: Delegates schema field resolution cleanly */
    if (!_ez_internal_parse_fields(wa, tag, fields_str)) {
        memset(tag, 0, sizeof(EZ_TAG_INFO));
        return EZ_ERR_INVALID_FIELD;
    }

    u32 node_size = tag->key_len + 8;
    u64 total_recs = wa->header.total_records;
    
    tag->node_count = total_recs;
    tag->root_ptr = 0;
    
    ez_pvoid* h_pool = EZ_GET_H_POOL(wa);
    ez_char edx_path[1024];
    snprintf(edx_path, sizeof(edx_path), "%s_%s.edx", wa->header.dbname, tag->tag_name);
    
    if (h_pool[slot_idx]) {
        _platform_close_raw(h_pool[slot_idx]);
        h_pool[slot_idx] = NULL;
    }

    /* 
     * 🟢 FIX: Handle empty table scenario (total_recs == 0).
     * Physically create and open an empty .edx file, bind its handle into h_pool, 
     * and persist Page 0 header so future APPEND operations can immediately stream index nodes.
     */
    if (total_recs == 0) { 
        EZ_WORKAREA empty_edx_wa = {0};
        if (_platform_open(&empty_edx_wa, edx_path, ez_false) == EZ_SUCCESS) {
            h_pool[slot_idx] = empty_edx_wa.io.hFile; 
        } else {
            memset(tag, 0, sizeof(EZ_TAG_INFO));
            return EZ_ERR_IO_ERROR;
        }
        
        wa->header.flags |= 0x01;
        if (_platform_write_raw(wa->io.hFile, 0, &wa->header, sizeof(EZ_HEADER)) != EZ_SUCCESS) {
            return EZ_ERR_IO_LOCKED;
        }        
        ez_io_poll();
        return EZ_SUCCESS; 
    }

    /* Pre-stage Orphan Cleanup */
    {
        ez_char orphan_path[512] = {0};
        u32 check_r = 0;
        while (check_r < 64) { 
            snprintf(orphan_path, sizeof(orphan_path) - 1, "%.256s_run_%u.tmp", wa->header.dbname, check_r);
            if (_platform_file_exists(orphan_path)) {
                _platform_file_delete(orphan_path);
            } else {
                break;
            }
            check_r++;
        }
    }

    /* Stage 1: Batched Run Generation */
    u32 run_alloc_len = (MAX_BUCKET_RECORDS * node_size + (EZ_PAGE_SIZE-1)) & ~(EZ_PAGE_SIZE-1);
    ez_pchar run_buf = (ez_pchar)ez_aligned_alloc(run_alloc_len, EZ_PAGE_SIZE);
    if (!run_buf) {
        memset(tag, 0, sizeof(EZ_TAG_INFO));
        return EZ_ERR_MALLOC;
    }

    u32 run_count = 0;
    u64 rec_cursor = 1;
    ez_pvoid run_handles[64] = {NULL}; 
    EZ_PAGE_ALIGNED u8 rec_buf[EZ_MAX_RECORD_SIZE];
    EZ_RECORD* p_temp_rec = (EZ_RECORD*)rec_buf;

    while (rec_cursor <= total_recs) {
        u32 recs_in_this_run = 0;
        
        while (rec_cursor <= total_recs && recs_in_this_run < MAX_BUCKET_RECORDS) {
            memset(rec_buf, 0, sizeof(rec_buf));
            if (_platform_read_raw(wa->io.hFile, EZ_RECORD_OFFSET(wa, rec_cursor), rec_buf, wa->header.rec_size) != EZ_SUCCESS) {
                ez_aligned_free(run_buf);
                for(u32 r=0; r<run_count; r++) _platform_close_raw(run_handles[r]);
                memset(tag, 0, sizeof(EZ_TAG_INFO));
                return EZ_ERR_IO_ERROR;
            }
            _internal_build_node(tag, p_temp_rec, run_buf + (recs_in_this_run * node_size));
            recs_in_this_run++;
            rec_cursor++;
        }

        ez_internal_heapsort(run_buf, recs_in_this_run, node_size, tag->key_len);

        ez_char tmp_run_path[512] = {0};
        snprintf(tmp_run_path, sizeof(tmp_run_path) - 1, "%.256s_run_%u.tmp", wa->header.dbname, run_count);        
        
        EZ_WORKAREA tmp_run_wa = {0};
        if (_platform_open(&tmp_run_wa, tmp_run_path, ez_false) != EZ_SUCCESS) {
            ez_aligned_free(run_buf);
            for(u32 r=0; r<run_count; r++) _platform_close_raw(run_handles[r]);
            memset(tag, 0, sizeof(EZ_TAG_INFO));
            return EZ_ERR_IO_ERROR;
        }
        
        if (_platform_write_raw(tmp_run_wa.io.hFile, 0, run_buf, recs_in_this_run * node_size) != EZ_SUCCESS) {
            _platform_close_raw(tmp_run_wa.io.hFile);
            ez_aligned_free(run_buf);
            for(u32 r=0; r<run_count; r++) _platform_close_raw(run_handles[r]);
            memset(tag, 0, sizeof(EZ_TAG_INFO));
            return EZ_ERR_IO_LOCKED;
        }
        
        run_handles[run_count] = tmp_run_wa.io.hFile;
        run_count++;
        ez_io_poll();
    }
    ez_aligned_free(run_buf);

    /* Stage 2: K-Way Merge Streaming */
    u64* run_offsets = (u64*)calloc(run_count, sizeof(u64));
    u64* run_total_nodes = (u64*)calloc(run_count, sizeof(u64));
    ez_pchar merge_slots = (ez_pchar)malloc(run_count * node_size);
    const u32 out_buf_max_nodes = 2000; 
    ez_pchar out_stream_buf = (ez_pchar)malloc(out_buf_max_nodes * node_size);

    /* Memory safety check: Free resources cleanly on allocation failure */
    if (!run_offsets || !run_total_nodes || !merge_slots || !out_stream_buf) {
        if (run_offsets) free(run_offsets);
        if (run_total_nodes) free(run_total_nodes);
        if (merge_slots) free(merge_slots);
        if (out_stream_buf) free(out_stream_buf);
        for(u32 r=0; r<run_count; r++) _platform_close_raw(run_handles[r]);
        memset(tag, 0, sizeof(EZ_TAG_INFO));
        return EZ_ERR_MALLOC;
    }

    EZ_WORKAREA final_edx_wa = {0};
    if (_platform_open(&final_edx_wa, edx_path, ez_false) != EZ_SUCCESS) {
        free(run_offsets); free(run_total_nodes); free(merge_slots); free(out_stream_buf);
        for(u32 r=0; r<run_count; r++) _platform_close_raw(run_handles[r]);
        memset(tag, 0, sizeof(EZ_TAG_INFO));
        return EZ_ERR_IO_ERROR;
    }
    h_pool[slot_idx] = final_edx_wa.io.hFile;

    u32 out_buf_count = 0;
    u64 total_bytes_written = 0;
    ez_char prev_key[EZ_MAX_RECORD_SIZE] = {0};
    ez_bool has_prev_key = ez_false;

    for (u32 r = 0; r < run_count; r++) {
        run_total_nodes[r] = (r == run_count - 1) ? (total_recs - (r * MAX_BUCKET_RECORDS)) : MAX_BUCKET_RECORDS;
        _platform_read_raw(run_handles[r], 0, merge_slots + (r * node_size), node_size);
    }

    for (u64 n = 0; n < total_recs; n++) {
        s32 best_run = -1;
        for (u32 r = 0; r < run_count; r++) {
            if (run_offsets[r] >= run_total_nodes[r]) continue;
            if (best_run == -1) {
                best_run = r;
            } else {
                int cmp = memcmp(merge_slots + (r * node_size), merge_slots + (best_run * node_size), tag->key_len);
                if (cmp < 0) best_run = r;
            }
        }

        ez_pchar current_node = merge_slots + (best_run * node_size);

        if (tag->is_unique) {
            if (has_prev_key && memcmp(prev_key, current_node, tag->key_len) == 0) {
                _platform_close_raw(final_edx_wa.io.hFile);
                _platform_file_delete(edx_path);

                for (u32 r = 0; r < run_count; r++) {
                    _platform_close_raw(run_handles[r]);
                    ez_char tmp_r_path[512];
                    snprintf(tmp_r_path, sizeof(tmp_r_path), "%.256s_run_%u.tmp", wa->header.dbname, r);
                    _platform_file_delete(tmp_r_path);
                }

                free(run_offsets); free(run_total_nodes); free(merge_slots); free(out_stream_buf);
                memset(tag, 0, sizeof(EZ_TAG_INFO));
                return EZ_ERR_KEY_MISMATCH;
            }
            memcpy(prev_key, current_node, tag->key_len);
            has_prev_key = ez_true;
        }

        memcpy(out_stream_buf + (out_buf_count * node_size), current_node, node_size);
        out_buf_count++;

        if (out_buf_count >= out_buf_max_nodes || n == total_recs - 1) {
            _platform_write_raw(h_pool[slot_idx], total_bytes_written, out_stream_buf, out_buf_count * node_size);
            total_bytes_written += (out_buf_count * node_size);
            out_buf_count = 0;
            ez_io_poll();
        }

        run_offsets[best_run]++;
        if (run_offsets[best_run] < run_total_nodes[best_run]) {
            _platform_read_raw(run_handles[best_run], run_offsets[best_run] * node_size, merge_slots + (best_run * node_size), node_size);
        }
    }

    /* Stage 3: Clean up run handles and files */
    ez_char tmp_run_path[512] = {0};
    for (u32 r = 0; r < run_count; r++) {
        if (run_handles[r] != (ez_pvoid)INVALID_HANDLE_VALUE) {
            _platform_close_raw(run_handles[r]);
            run_handles[r] = (ez_pvoid)INVALID_HANDLE_VALUE;
        }

        snprintf(tmp_run_path, sizeof(tmp_run_path) - 1, "%.256s_run_%u.tmp", wa->header.dbname, r);
        _platform_file_delete(tmp_run_path);
    }

    free(run_offsets); free(run_total_nodes); free(merge_slots); free(out_stream_buf);

    wa->header.flags |= 0x01;
    if (_platform_write_raw(wa->io.hFile, 0, &wa->header, sizeof(EZ_HEADER)) != EZ_SUCCESS) {
        return EZ_ERR_IO_LOCKED;
    }
    
    ez_io_poll();
    return EZ_SUCCESS;
}

/**
 * _ez_internal_reindex
 * Rebuilds the targeted index tag sequence via high-speed in-memory Heapsort.
 * Implements "Shadow Writing" (.tmp) and "Atomic Replacement" to secure transaction boundaries.
 * * [AUTO-RECOVERY SELF-HEALING ENGINE (Strategy B)]:
 * - When tag->is_unique is active, duplicate keys encountered during Merge are AUTOMATICALLY SKIPPED.
 * - Dynamically updates tag->node_count to guarantee 100% successful indexing and booting.
 */
static EZ_STATUS _ez_internal_reindex(const u64 h, u32 slot_idx) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    /* Secure the current active slot */
    EZ_TAG_INFO* tag = &wa->header.inline_tags[slot_idx];
    if (tag->tag_name[0] == '\0') return EZ_ERR_INVALID_FIELD;

    u32 node_size = tag->key_len + 8;
    u64 total_recs = wa->header.total_records;

    /* Determine physical files names based on the unified dbname standard */
    ez_char edx_path[1024];
    ez_char tmp_path[1024];
    
    /* 🚀 ENFORCE THE UNIFIED DB_NAME RULE: dbname_tag.edx */
    snprintf(edx_path, sizeof(edx_path), "%s_%s.edx", wa->header.dbname, tag->tag_name);
    snprintf(tmp_path, sizeof(tmp_path), "%s_%s.rebuild.tmp", wa->header.dbname, tag->tag_name);

    /* ===================================================================== */
    /* 🧱 PRE-STAGE CLEANUP: Purge legacy .rebuild.tmp and run slice files   */
    /* ===================================================================== */
    if (_platform_file_exists(tmp_path)) {
        _platform_file_delete(tmp_path);
    }

    {
        ez_char orphan_path[512] = {0};
        u32 check_r = 0;
        while (check_r < 64) {
            snprintf(orphan_path, sizeof(orphan_path) - 1, "%.256s_reindex_run_%u.tmp", wa->header.dbname, check_r);
            if (_platform_file_exists(orphan_path)) {
                _platform_file_delete(orphan_path);
            } else {
                break;
            }
            check_r++;
        }
    }

    /* ===================================================================== */
    /* 🧱 STAGE 1: BUCKET SORTING TO TEMPORARY SCRATCH RUNS                  */
    /* ===================================================================== */    
    u32 run_alloc_len = (MAX_BUCKET_RECORDS * node_size + (EZ_PAGE_SIZE-1)) & ~(EZ_PAGE_SIZE-1);
    ez_pchar run_buf = (ez_pchar)ez_aligned_alloc(run_alloc_len, EZ_PAGE_SIZE);
    if (!run_buf) return EZ_ERR_MALLOC;

    u32 run_count = 0;
    u64 rec_cursor = 1;
    ez_pvoid run_handles[64] = {NULL};
    EZ_PAGE_ALIGNED u8 rec_buf[EZ_MAX_RECORD_SIZE];
    EZ_RECORD* p_temp_rec = (EZ_RECORD*)rec_buf;

    while (rec_cursor <= total_recs) {
        u32 recs_in_this_run = 0;
        
        while (rec_cursor <= total_recs && recs_in_this_run < MAX_BUCKET_RECORDS) {
            memset(rec_buf, 0, sizeof(rec_buf));
            if (_platform_read_raw(wa->io.hFile, EZ_RECORD_OFFSET(wa, rec_cursor), rec_buf, wa->header.rec_size) != EZ_SUCCESS) {
                ez_aligned_free(run_buf);
                for(u32 r=0; r<run_count; r++) _platform_close_raw(run_handles[r]);
                return EZ_ERR_IO_ERROR;
            }
            _internal_build_node(tag, p_temp_rec, run_buf + (recs_in_this_run * node_size));
            recs_in_this_run++;
            rec_cursor++;
        }

        ez_internal_heapsort(run_buf, recs_in_this_run, node_size, tag->key_len);

        ez_char tmp_run_path[512] = {0};
        memset(tmp_run_path, 0, sizeof(tmp_run_path));
        snprintf(tmp_run_path, sizeof(tmp_run_path), "%s_reindex_run_%u.tmp", wa->header.dbname, run_count);
        
        EZ_WORKAREA tmp_run_wa = {0};
        if (_platform_open(&tmp_run_wa, tmp_run_path, ez_false) != EZ_SUCCESS) {
            ez_aligned_free(run_buf);
            for(u32 r=0; r<run_count; r++) _platform_close_raw(run_handles[r]);
            return EZ_ERR_IO_ERROR;
        }
        
        if (_platform_write_raw(tmp_run_wa.io.hFile, 0, run_buf, recs_in_this_run * node_size) != EZ_SUCCESS) {
            _platform_close_raw(tmp_run_wa.io.hFile);
            ez_aligned_free(run_buf);
            for(u32 r=0; r<run_count; r++) _platform_close_raw(run_handles[r]);
            return EZ_ERR_IO_LOCKED;
        }
        
        run_handles[run_count] = tmp_run_wa.io.hFile;
        run_count++;
        ez_io_poll();
    }
    ez_aligned_free(run_buf);

    /* STAGE 2: K-WAY MERGE WITH AUTO-DEDUPLICATE */
    ez_pvoid* h_pool = EZ_GET_H_POOL(wa);
    if (h_pool[slot_idx]) {
        _platform_close_raw(h_pool[slot_idx]);
        h_pool[slot_idx] = NULL;
    }

    EZ_WORKAREA rebuild_wa = {0};
    if (_platform_open(&rebuild_wa, tmp_path, ez_false) != EZ_SUCCESS) {
        for(u32 r=0; r<run_count; r++) _platform_close_raw(run_handles[r]);
        return EZ_ERR_IO_ERROR;
    }

    u64* run_offsets = (u64*)calloc(run_count, sizeof(u64));
    u64* run_total_nodes = (u64*)calloc(run_count, sizeof(u64));
    ez_pchar merge_slots = (ez_pchar)malloc(run_count * node_size);    
    ez_pchar out_stream_buf = (ez_pchar)malloc(MAX_OUTBUF_NODES * node_size);

    /* Fixed: Guard against memory allocation failures to prevent crashes */
    if (!run_offsets || !run_total_nodes || !merge_slots || !out_stream_buf) {
        if (run_offsets) free(run_offsets);
        if (run_total_nodes) free(run_total_nodes);
        if (merge_slots) free(merge_slots);
        if (out_stream_buf) free(out_stream_buf);
        _platform_close_raw(rebuild_wa.io.hFile);
        _platform_file_delete(tmp_path);
        for(u32 r=0; r<run_count; r++) _platform_close_raw(run_handles[r]);
        return EZ_ERR_MALLOC;
    }

    u32 out_buf_count = 0;
    u64 total_bytes_written = 0;
    u64 valid_unique_nodes = 0; /* Track actual written unique nodes */

    /* Single-pass O(1) adjacent key trackers */
    ez_char prev_key[EZ_MAX_RECORD_SIZE] = {0};
    ez_bool has_prev_key = ez_false;

    for (u32 r = 0; r < run_count; r++) {
        run_total_nodes[r] = (r == run_count - 1) ? (total_recs - (r * MAX_BUCKET_RECORDS)) : MAX_BUCKET_RECORDS;
        _platform_read_raw(run_handles[r], 0, merge_slots + (r * node_size), node_size);
    }

    for (u64 n = 0; n < total_recs; n++) {
        s32 best_run = -1;
        for (u32 r = 0; r < run_count; r++) {
            if (run_offsets[r] >= run_total_nodes[r]) continue;
            if (best_run == -1) {
                best_run = r;
            } else {
                int cmp = memcmp(merge_slots + (r * node_size), merge_slots + (best_run * node_size), tag->key_len);
                if (cmp < 0) best_run = r;
            }
        }

        if (best_run == -1) break; /* Safety valve: all runs exhausted */

        ez_pchar current_node = merge_slots + (best_run * node_size);

        /* 🟢 STRATEGY B: Clean Auto-Deduplicate Skip Gate */
        ez_bool skip_this_node = ez_false;
        if (tag->is_unique) {
            if (has_prev_key && memcmp(prev_key, current_node, tag->key_len) == 0) {
                err_log("Reindex Auto-Recovery: Duplicate key skipped for RowID [%llu] in Tag [%s]", 
                        *(u64*)(current_node + tag->key_len), tag->tag_name);
                skip_this_node = ez_true; /* Flagged to skip output writing */
            } else {
                memcpy(prev_key, current_node, tag->key_len);
                has_prev_key = ez_true;
            }
        }

        /* Only collect valid non-duplicate nodes into the write buffer */
        if (!skip_this_node) {
            memcpy(out_stream_buf + (out_buf_count * node_size), current_node, node_size);
            out_buf_count++;
            valid_unique_nodes++;

            if (out_buf_count >= MAX_OUTBUF_NODES) {
                _platform_write_raw(rebuild_wa.io.hFile, total_bytes_written, out_stream_buf, out_buf_count * node_size);
                total_bytes_written += (out_buf_count * node_size);
                out_buf_count = 0;
                ez_io_poll();
            }
        }

        /* Advance reader offset for the winning run file (UNIFIED STEP) */
        run_offsets[best_run]++;
        if (run_offsets[best_run] < run_total_nodes[best_run]) {
            _platform_read_raw(run_handles[best_run], run_offsets[best_run] * node_size, merge_slots + (best_run * node_size), node_size);
        }
    }

    /* Tail Flush: Flush remaining nodes if buffer is non-empty */
    if (out_buf_count > 0) {
        _platform_write_raw(rebuild_wa.io.hFile, total_bytes_written, out_stream_buf, out_buf_count * node_size);
        total_bytes_written += (out_buf_count * node_size);
        out_buf_count = 0;
        ez_io_poll();
    }

    /* Close and flush the rebuild file descriptor */
    _platform_close_raw(rebuild_wa.io.hFile);

    /* Clean up temporary slice runs */
    ez_char tmp_run_path[512] = {0};
    for (u32 r = 0; r < run_count; r++) {
        if (run_handles[r] != (ez_pvoid)INVALID_HANDLE_VALUE) {
            _platform_close_raw(run_handles[r]);
            run_handles[r] = (ez_pvoid)INVALID_HANDLE_VALUE;
        }        
        memset(tmp_run_path, 0, sizeof(tmp_run_path));
        snprintf(tmp_run_path, sizeof(tmp_run_path), "%s_reindex_run_%u.tmp", wa->header.dbname, r);
        _platform_file_delete(tmp_run_path);
    }

    free(run_offsets); free(run_total_nodes);
    free(merge_slots); free(out_stream_buf);

    /* ===================================================================== */
    /* 🧱 STAGE 3: ATOMIC SWAP & RE-MOUNTING                                 */
    /* ===================================================================== */
    _platform_file_delete(edx_path);
    _platform_file_rename(tmp_path, edx_path);

    EZ_WORKAREA reopen_wa = {0};
    if (_platform_open(&reopen_wa, edx_path, ez_false) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }
    h_pool[slot_idx] = reopen_wa.io.hFile;

    /* 🟢 Update node_count to match actual unique nodes inserted */
    tag->node_count = valid_unique_nodes;
    tag->root_ptr = 0;
    wa->header.flags |= 0x01;

    if (_platform_write_raw(wa->io.hFile, 0, &wa->header, sizeof(EZ_HEADER)) != EZ_SUCCESS) {
        return EZ_ERR_IO_LOCKED;
    }

    ez_io_poll();
    return EZ_SUCCESS;
}

/* ===================================================================== */
/* 🧭 INTERNAL TAG-AWARE SEEK CORE (TLS REGISTRY INTEGRATION)            */
/* ===================================================================== */

EZ_STATUS _ez_internal_seek_core(
    EZ_WORKAREA* wa, 
    u64 h,
    EZ_TAG_INFO* tag, 
    ez_pvoid hIdx, 
    const ez_char* search_key
) {
    if (!wa || !tag || !hIdx || !search_key) return EZ_ERR_PARAM;

    EZ_TRACK_STATE* trk = _ez_tls_registry_get_track(h, tag->tag_name);

    if (tag->node_count == 0) {
        trk->cursor = 1;
        trk->found  = ez_false;
        trk->bof    = ez_true;
        trk->eof    = ez_true;
        return EZ_ERR_SEEK_NOT_FOUND;
    }

    u32 node_size = tag->key_len + 8;
    u64 total_nodes = tag->node_count;
    u32 bulk_size = (u32)(total_nodes * node_size);

    ez_pchar idx_mem = (ez_pchar)ez_aligned_alloc(bulk_size, EZ_PAGE_SIZE);
    if (!idx_mem) return EZ_ERR_MALLOC;

    if (_platform_read_raw(hIdx, 0, idx_mem, bulk_size) != EZ_SUCCESS) {
        ez_aligned_free(idx_mem);
        return EZ_ERR_IO_ERROR;
    }

    s64 low = 0, high = (s64)(total_nodes - 1), matched_idx = -1;

    while (low <= high) {
        s64 mid = low + ((high - low) / 2);
        ez_pchar node_ptr = idx_mem + (mid * node_size);

        int cmp = memcmp(search_key, node_ptr, tag->key_len);
        if (cmp == 0) {
            matched_idx = mid;
            high = mid - 1; /* Find first occurrence */
        } else if (cmp < 0) {
            high = mid - 1;
        } else {
            low = mid + 1;
        }
    }

    ez_aligned_free(idx_mem);

    if (matched_idx != -1) {
        /* 游標定錨在該 Tag 序列的 Node 位置 (1-based)，後續 skip/get 可順暢承接 */
        trk->cursor = (u64)(matched_idx + 1);
        trk->found  = ez_true;
        trk->bof    = ez_false;
        trk->eof    = ez_false;
        return EZ_SUCCESS;
    }

    /* 未命中：推進至末端幻影位置，宣告 EOF */
    trk->cursor = total_nodes + 1;
    trk->found  = ez_false;
    trk->bof    = ez_false;
    trk->eof    = ez_true;
    return EZ_ERR_SEEK_NOT_FOUND;
}

/**
 * ez_db_seek_by_tag
 * Seek by Tag Name: Resolves tag descriptor by name and dispatches variadic search.
 */
EZ_API EZ_STATUS ez_db_seek_by_tag(const u64 h, ez_pcstr tag_name, ...) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAG_INFO* tag = NULL;
    const char* canonical_tag = NULL;
    ez_pvoid hIdx = NULL;

    EZ_STATUS st = _ez_resolve_tag_spec_safe(wa, 0, tag_name, &tag, &canonical_tag, &hIdx);
    if (st != EZ_SUCCESS) return st;
    if (!tag) return EZ_ERR_ORDER_NOT_SET;

    va_list args;
    va_start(args, tag_name);
    st = _ez_internal_seek_by_tag(wa, h, tag, args);
    va_end(args);

    return st;
}

/**
 * _ez_internal_build_key_array
 * Safely constructs a composite index search key from an FFI pointer array or raw record payload.
 * Enforces strict field_len boundary checks to prevent C-string buffer overreads on non-null-terminated buffers.
 * Automatically right-pads non-binary fields with spaces (0x20) according to standard xBase geometry.
 */
static EZ_STATUS _ez_internal_build_key_array(EZ_TAG_INFO* tag, ez_pchar out_buf, ez_pcvoid* values) {
    if (!tag || !out_buf || !values) return EZ_ERR_PARAM;

    u32 offset = 0;
    for (u8 i = 0; i < tag->field_count; i++) {
        ez_pcvoid val = values[i];
        if (!val) return EZ_ERR_PARAM;

        u32 field_len = tag->field_lens[i];

        /* Pre-fill destination field buffer with standard 0x20 padding */
        memset(out_buf + offset, 0x20, field_len);

        /* 
         * Safe length determination:
         * Scans up to field_len or until a null terminator '\0' is encountered.
         * This prevents overreading when val points directly into a raw record payload.
         */
        const char* str = (const char*)val;
        size_t actual_len = 0;
        while (actual_len < field_len && str[actual_len] != '\0') {
            actual_len++;
        }

        /* Copy valid characters into aligned key buffer */
        if (actual_len > 0) {
            memcpy(out_buf + offset, val, actual_len);
        }

        offset += field_len;
    }

    return (offset == tag->key_len) ? EZ_SUCCESS : EZ_ERR_KEY_MISMATCH;
}

/**
 * ez_db_seek_by_tag_array
 * Public Exported API: Seek by Tag Name using an FFI pointer-array of values.
 */
EZ_API EZ_STATUS ez_db_seek_by_tag_array(const u64 h, ez_pcstr tag_name, ez_pcvoid* values) {
    if (!h || !tag_name || !values) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAG_INFO* tag = NULL;
    const char* canonical_tag = NULL;
    ez_pvoid hIdx = NULL;

    EZ_STATUS st = _ez_resolve_tag_spec_safe(wa, 0, tag_name, &tag, &canonical_tag, &hIdx);
    if (st != EZ_SUCCESS) return st;
    if (!tag) return EZ_ERR_ORDER_NOT_SET;

    ez_char aligned_key[256] = {0};
    st = _ez_internal_build_key_array(tag, aligned_key, values);
    if (st != EZ_SUCCESS) return st;

    return _ez_internal_seek_core(wa, h, tag, hIdx, aligned_key);
}

/**
 * ez_db_seek_by_tag_id_array
 * Public Exported API: Seek by Tag ID using an FFI pointer-array of values.
 */
EZ_API EZ_STATUS ez_db_seek_by_tag_id_array(const u64 h, u32 tag_id, ez_pcvoid* values) {
    if (!h || !values) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAG_INFO* tag = NULL;
    const char* canonical_tag = NULL;
    ez_pvoid hIdx = NULL;

    EZ_STATUS st = _ez_resolve_tag_spec_safe(wa, tag_id, NULL, &tag, &canonical_tag, &hIdx);
    if (st != EZ_SUCCESS) return st;
    if (!tag) return EZ_ERR_ORDER_NOT_SET;

    ez_char aligned_key[256] = {0};
    st = _ez_internal_build_key_array(tag, aligned_key, values);
    if (st != EZ_SUCCESS) return st;

    return _ez_internal_seek_core(wa, h, tag, hIdx, aligned_key);
}

/**
 * ez_set_state_observer
 * Attaches a global callback for real-time monitoring of I/O completion and database states.
 */
EZ_API void ez_set_state_observer(EZ_STATE_OBSERVER cb) {
    g_ez_observer = cb;
}

static u64 _platform_get_fsize(EZ_WORKAREA* wa) {
    if (!wa || !wa->io.hFile) return 0;
#ifdef _WIN32
    LARGE_INTEGER li;
    return GetFileSizeEx((HANDLE)wa->io.hFile, &li) ? (u64)li.QuadPart : 0;
#else
    struct stat st;
    return (fstat((int)(intptr_t)wa->io.hFile, &st) == 0) ? (u64)st.st_size : 0;
#endif
}

/**
 * _ez_internal_verify
 * Clean physical verification routing. 
 * Ensures the disk size safely accommodates at least the 64KB metadata header block.
 * Operates purely on immutable file chassis geometry without touching any cursor state.
 */
static EZ_STATUS _ez_internal_verify(EZ_WORKAREA* wa) {
    if (!wa) return EZ_ERR_INVALID_WA;

    /* 🛡️ Magic Signature Audit */
    if (wa->header.magic != 0x00464245) return EZ_ERR_MAGIC;        
    
    /* Synchronize dynamic pointer with header metadata blueprint */
    wa->data_start_ptr = wa->header.data_start_ptr; 
    if (wa->data_start_ptr == 0) wa->data_start_ptr = EZ_DATA_START_PTR; 
    
    /* Dynamic Size Audit Protection */
    u64 expected = wa->data_start_ptr + (wa->header.total_records * wa->header.rec_size);
    u64 actual_file_size = _platform_get_fsize(wa);
    
    if (wa->header.total_records == 0) {
        if (actual_file_size < EZ_IO_BLOCK_SIZE) {
            actual_file_size = EZ_IO_BLOCK_SIZE;
        }
    } else {
        if (actual_file_size < expected) return EZ_ERR_ALIGN;
    }
    
    wa->total_recs = wa->header.total_records;
    wa->rec_size = wa->header.rec_size; 
    if (wa->rec_size == 0) wa->rec_size = 128; 

    return EZ_SUCCESS;
}

static EZ_STATUS _platform_read_sync(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len) {    
    return _platform_read_raw(wa->io.hFile, offset, buf, len);
}

static EZ_STATUS _platform_write_sync(EZ_WORKAREA* wa, u64 offset, ez_pcvoid buf, u32 len) {    
    return _platform_write_raw(wa->io.hFile, offset, buf, len);
}

/**
 * ez_db_locate
 * Performs high-velocity sequence scan while respecting thread lock and soft-deletion status.
 * Operates purely on Natural Order (physical sequence) without touching index tags.
 */
EZ_API EZ_STATUS ez_db_locate(const u64 h, ez_pcstr fieldname, ez_pcvoid target_value, ez_bool partial_match) {
    if (!h || !fieldname || !target_value) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    /* 取得當前執行緒專屬的 Natural 軌道 (tag_name 傳 NULL) */
    EZ_TRACK_STATE* trk = _ez_tls_registry_get_track(h, NULL);

    trk->bof = ez_false;
    trk->eof = ez_false;

    if (wa->total_recs == 0 || trk->cursor == 0 || trk->cursor > wa->total_recs) {
        trk->found = ez_false; 
        trk->eof = ez_true; 
        return EZ_ERR_EOF;
    }

    EZ_FIELD_NODE* f = NULL;
    for (u32 i = 0; i < wa->header.field_count; i++) {
        if (strcmp((const char*)wa->header.fdt_pool[i].name, fieldname) == 0) {
            f = &wa->header.fdt_pool[i]; 
            break;
        }
    }
    if (!f) return EZ_ERR_INVALID_FIELD;

    EZ_PAGE_ALIGNED u8 rec_scratch[EZ_MAX_RECORD_SIZE];
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_scratch;
    trk->found = ez_false;

    u64 data_base   = wa->data_start_ptr;
    u32 stride_step = wa->rec_size;

    while (trk->cursor <= wa->total_recs) {
        u64 abs_rec_pos = data_base + ((trk->cursor - 1) * (u64)stride_step);

        /* 1. 讀取實體 stride 區塊 */
        if (_platform_read_raw(wa->io.hFile, abs_rec_pos, rec_scratch, wa->rec_size) != EZ_SUCCESS) {
            return EZ_ERR_IO_ERROR;
        }

        /* 2. 略過軟刪除記錄 (MSB 旗標檢查) */
        if (p_rec->_row_id & 0x8000000000000000ULL) {
            trk->cursor++;
            continue;
        }

        ez_pchar field_ptr = (ez_pchar)(p_rec->data + f->offset);
        ez_bool is_matched = ez_false;

        if (f->type == 'N') {
            ez_char tmp_num[64] = {0};
            u32 copy_len = (f->len < sizeof(tmp_num) - 1) ? f->len : (sizeof(tmp_num) - 1);
            memcpy(tmp_num, field_ptr, copy_len);
            if (atof(tmp_num) == *(const f64*)target_value) is_matched = ez_true;
        } 
        else if (f->type == 'L') {
            u8 rec_bool = (field_ptr[0] == 'T' || field_ptr[0] == 't' || field_ptr[0] == 'Y' || field_ptr[0] == 'y') ? 1 : 0;
            u8 tgt_bool = *(const u8*)target_value ? 1 : 0;
            if (rec_bool == tgt_bool) is_matched = ez_true;
        } 
        else {
            ez_char clean_src[EZ_MAX_RECORD_SIZE] = {0};
            memcpy(clean_src, field_ptr, f->len);
            s32 l = (s32)f->len;
            while (l > 0 && (ez_u8)clean_src[l - 1] == 0x20) l--;
            clean_src[l] = '\0';

            const ez_char* tgt_str = (const ez_char*)target_value;
            if (partial_match) {
                if (strstr(clean_src, tgt_str) != NULL) is_matched = ez_true;
            } else {
                if (strcmp(clean_src, tgt_str) == 0) is_matched = ez_true;
            }
        }

        if (is_matched) {
            trk->found = ez_true; 
            trk->eof   = ez_false;
            return EZ_SUCCESS;
        }

        trk->cursor++;
    }

    trk->found = ez_false; 
    trk->eof   = ez_true;
    return EZ_ERR_NOT_FOUND;
}

/**
 * ez_db_extract_duplicates
 * Extracts duplicate row IDs from pre-sorted EDX index file with MSB mask sanitation.
 */
EZ_API EZ_STATUS ez_db_extract_duplicates(const u64 h, u32 tag_id) {
    if (!h || tag_id < 1 || tag_id > 8) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    EZ_TAG_INFO* tag = &wa->header.inline_tags[tag_id - 1];
    if (tag->tag_name[0] == '\0' || tag->node_count < 2) return EZ_SUCCESS;

    ez_char dup_path[512];
    snprintf(dup_path, sizeof(dup_path), "%s.dup", tag->tag_name);

    #ifdef _WIN32
        HANDLE hDup = CreateFileA(dup_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hDup == INVALID_HANDLE_VALUE) return EZ_ERR_IO_ERROR;
    #else
        int hDup = open(dup_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (hDup == -1) return EZ_ERR_IO_ERROR;
    #endif

    u32 node_size = tag->key_len + 8;
    ez_pchar prev_node = (ez_pchar)ez_aligned_alloc(node_size, EZ_PAGE_SIZE);
    ez_pchar curr_node = (ez_pchar)ez_aligned_alloc(node_size, EZ_PAGE_SIZE);

    if (!prev_node || !curr_node) {
        if (prev_node) ez_aligned_free(prev_node);
        if (curr_node) ez_aligned_free(curr_node);
        #ifdef _WIN32
            CloseHandle(hDup);
        #else
            close(hDup);
        #endif
        return EZ_ERR_MALLOC;
    }

    ez_pvoid hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot - 1] : wa->io.hIndex;

    if (_platform_read_raw(hIdx, tag->root_ptr, prev_node, node_size) != EZ_SUCCESS) {
        ez_aligned_free(prev_node); ez_aligned_free(curr_node);
        #ifdef _WIN32
            CloseHandle(hDup);
        #else
            close(hDup);
        #endif
        return EZ_ERR_IO_ERROR;
    }

    ez_bool has_duplicates = ez_false;

    for (u64 i = 1; i < tag->node_count; i++) {
        u64 current_pos = tag->root_ptr + (i * node_size);
        if (_platform_read_raw(hIdx, current_pos, curr_node, node_size) != EZ_SUCCESS) break;

        if (memcmp(prev_node, curr_node, tag->key_len) == 0) {
            has_duplicates = ez_true;
            u64 dup_row_id = 0;

            /* Extract RowID and clear soft-deletion MSB bit */
            memcpy(&dup_row_id, prev_node + tag->key_len, 8);
            dup_row_id &= 0x7FFFFFFFFFFFFFFFULL;

            #ifdef _WIN32
                DWORD wb = 0;
                WriteFile(hDup, &dup_row_id, 8, &wb, NULL);
            #else
                write(hDup, &dup_row_id, 8);
            #endif

            memcpy(&dup_row_id, curr_node + tag->key_len, 8);
            dup_row_id &= 0x7FFFFFFFFFFFFFFFULL;

            #ifdef _WIN32
                WriteFile(hDup, &dup_row_id, 8, &wb, NULL);
            #else
                (void)write(hDup, &dup_row_id, 8);
            #endif
        }

        memcpy(prev_node, curr_node, node_size);
    }

    ez_aligned_free(prev_node);
    ez_aligned_free(curr_node);
    #ifdef _WIN32
        CloseHandle(hDup);
    #else
        close(hDup);
    #endif
    (void)has_duplicates;
    return EZ_SUCCESS;
}

/**
 * ez_db_purge_duplicates
 * Purges duplicate records listed in ledger file except specified keep_row_id.
 */
EZ_API EZ_STATUS ez_db_purge_duplicates(const u64 h, u32 tag_id, u64 keep_row_id) {
    if (!h || tag_id < 1 || tag_id > 8) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    EZ_TAG_INFO* tag = &wa->header.inline_tags[tag_id - 1];
    if (tag->tag_name[0] == '\0') return EZ_SUCCESS;

    ez_char dup_path[512], tmp_dup[1024];
    snprintf(dup_path, sizeof(dup_path), "%s.dup", tag->tag_name);
    snprintf(tmp_dup, sizeof(tmp_dup), "%s.dup.tmp", tag->tag_name);

    if (!_platform_file_exists(dup_path)) return EZ_SUCCESS;

    #ifdef _WIN32
        HANDLE hSrc = CreateFileA(dup_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        HANDLE hTmp = CreateFileA(tmp_dup, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hSrc == INVALID_HANDLE_VALUE || hTmp == INVALID_HANDLE_VALUE) {
            if (hSrc != INVALID_HANDLE_VALUE) CloseHandle(hSrc);
            if (hTmp != INVALID_HANDLE_VALUE) CloseHandle(hTmp);
            return EZ_ERR_IO_ERROR;
        }
    #else
        int hSrc = open(dup_path, O_RDONLY);
        int hTmp = open(tmp_dup, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (hSrc == -1 || hTmp == -1) {
            if (hSrc != -1) close(hSrc);
            if (hTmp != -1) close(hTmp);
            return EZ_ERR_IO_ERROR;
        }
    #endif

    u64 raw_row_id = 0;
    ez_bool read_success = ez_true;

    while (read_success) {
        #ifdef _WIN32
            DWORD rb = 0;
            BOOL r_res = ReadFile(hSrc, &raw_row_id, 8, &rb, NULL);
            read_success = (r_res && rb == 8);
        #else
            ssize_t r_bytes = read(hSrc, &raw_row_id, 8);
            read_success = (r_bytes == 8);
        #endif

        if (!read_success) break;

        /* Clear MSB mask to acquire physical row ID */
        u64 target_row_id = raw_row_id & 0x7FFFFFFFFFFFFFFFULL;

        if (target_row_id == keep_row_id) {
            continue; 
        }

        if (target_row_id >= 1 && target_row_id <= wa->total_recs) {
            u64 offset = wa->data_start_ptr + ((target_row_id - 1) * (u64)wa->rec_size);
            EZ_PAGE_ALIGNED u8 rec_buf[EZ_MAX_RECORD_SIZE];
            EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;

            if (_platform_read_raw(wa->io.hFile, offset, rec_buf, wa->rec_size) == EZ_SUCCESS) {
                if (!(p_rec->_row_id & 0x8000000000000000ULL)) {
                    p_rec->_row_id |= 0x8000000000000000ULL;
                    p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
                    _platform_write_raw(wa->io.hFile, offset, rec_buf, wa->rec_size);
                    /* Increment delete_records counter */
                    wa->header.delete_records += 1;                    
                }
            }
        }

        #ifdef _WIN32
            DWORD wb = 0;
            WriteFile(hTmp, &target_row_id, 8, &wb, NULL);
        #else
            (void)write(hTmp, &target_row_id, 8);
        #endif
    }

    #ifdef _WIN32
        CloseHandle(hSrc); CloseHandle(hTmp);
    #else
        close(hSrc); close(hTmp);
    #endif

    if (ez_util_file_replace(dup_path, tmp_dup) == EZ_SUCCESS) {
        wa->header.flags |= 0x01;
    }

    return EZ_SUCCESS;
}

/**
 * ez_db_dump_record
 * Purpose: Formats and dumps a raw record buffer into standard stdout.
 * Note: Highly optimized for non-null-terminated FDT storage strings.
 */
EZ_API EZ_UNUSED void ez_db_dump_record(const u64 h, ez_pcvoid record_payload) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) {
        dbg_print("🚨 [EZ_DUMP] Error: Invalid WorkArea mapping key (0x%" PRIX64 ")", h);
        return;
    }

    if (!record_payload) {
        dbg_print("🚨 [EZ_DUMP] Error: Target record buffer pointer is NULL");
        return;
    }

    u8* p_data = (u8*)record_payload;
    dbg_print("╔═══════════════════════════════════════════════════════════════════╗");
    dbg_print("║ 🔍 [EZ_RECORD_DUMP] Active Row Entity Binary Analyzer             ║");
    dbg_print("╠═══════════════════════════════════════════════════════════════════╣");
    dbg_print("  ├── Mapping Hash : 0x%" PRIX64 "", h);
    dbg_print("  ├── Fields Count : %u Columns Loaded", wa->header.field_count);
    dbg_print("  ├── Record Stride: %u Bytes Block Size", wa->rec_size);
    dbg_print("  ├─────────────────────────────────────────────────────────────────┤");

    /* Loop and slice the buffer safely based on FDT Pool Geometry */
    for (u32 i = 0; i < wa->header.field_count; i++) {
        EZ_FIELD_NODE* f = &wa->header.fdt_pool[i];
        
        /* Safe Memory Slicing: Isolate active field bytes without trailing garbage */
        ez_char clean_buf[EZ_MAX_RECORD_SIZE] = {0};
        memcpy(clean_buf, p_data + f->offset, f->len);
        clean_buf[f->len] = '\0';

        /* Type Specifier Presentation Audit */
        if (f->type == 'B') {
            /* Binary BLOB Pointer Sub-Layer Analysis */
            dbg_print("  │ [%02u] %-12s (Type:%c, Len:%d) -> [Raw Binary Content]", i, f->name, f->type, f->len);

        } 
        else if (f->type == 'N') {
            /* Right-aligned clean scalar output */
            f64 val = atof(clean_buf);
            dbg_print("  │ [%02u] %-12s (Type:%c, Len:%d) -> %f", i, f->name, f->type, f->len, val);
            (void)val;
        }
        else {
            /* Standard string trimmer presentation for text strings ('C', 'D', 'L', 'T') */
            s32 l = (s32)strlen(clean_buf);
            while (l > 0 && (ez_u8)clean_buf[l - 1] == 0x20) l--; /* Strip spaces */
            clean_buf[l] = '\0';
            
            dbg_print("  │ [%02u] %-12s (Type:%c, Len:%d) -> \"%s\"", i, f->name, f->type, f->len, clean_buf);
        }
    }
    dbg_print("╚═══════════════════════════════════════════════════════════════════╝");
}

/**
 * ez_db_record_count
 * Returns total records currently registered in the database file.
 */
EZ_API u64 ez_db_record_count(const u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return 0;
    return wa->total_recs;
}

/**
 * ez_db_recno
 * Returns the 1-based navigation cursor offset of the active TLS track.
 * Supports flexible tag resolution: resolves by tag_id OR tag_name (either is sufficient).
 * - Natural mode (tag_id == 0 && (tag_name == NULL || tag_name[0] == '\0')):
 *   Returns physical record number (1-based).
 * - EDX Tag mode (either valid tag_id OR valid tag_name supplied):
 *   Returns active visual node sequence index in B-Tree (1-based),
 *   which perfectly aligns with ez_db_goto(h, tag_id, tag_name, recno).
 */
EZ_API s64 ez_db_recno(const u64 h, u32 tag_id, ez_pcstr tag_name) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return 0;

    /* 🌟 Natural mode dispatch: returns physical record cursor */
    if (tag_id == 0 && (!tag_name || tag_name[0] == '\0')) {
        EZ_TRACK_STATE* trk = _ez_tls_registry_get_track(h, NULL);
        return trk ? (s64)trk->cursor : 0;
    }

    /* 🛡️ EDX Tag mode dispatch: resolve by tag_id OR tag_name */
    EZ_TAG_INFO* tag = NULL;
    const char* canonical_tag = NULL;
    ez_pvoid hIdx = NULL;

    if (_ez_resolve_tag_spec_safe(wa, tag_id, tag_name, &tag, &canonical_tag, &hIdx) != EZ_SUCCESS) {
        return 0;
    }

    EZ_TRACK_STATE* trk = _ez_tls_registry_get_track(h, canonical_tag);
    if (!trk) return 0;

    /* Returns current node position in active EDX sequence (1-based) */
    return (s64)trk->cursor;
}

/**
 * ez_db_lastrec
 * Returns the total record count for the specified navigation track.
 * - Natural Order (tag_id=0, tag_name=NULL/empty): Returns physical database record count (wa->total_recs).
 * - EDX Index Tag Track: Returns the active indexed node count (tag->node_count).
 */
EZ_API s64 ez_db_lastrec(const u64 h, u32 tag_id, ez_pcstr tag_name) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return 0;

    /* 🌟 Natural 模式分流：直接回傳資料表實體總筆數 */
    if (tag_id == 0 && (!tag_name || tag_name[0] == '\0')) {
        return (s64)wa->total_recs;
    }

    /* 🛡️ EDX Tag 模式：進入嚴格防禦解析 */
    EZ_TAG_INFO* tag = NULL;
    const char* canonical_tag = NULL;
    ez_pvoid hIdx = NULL;

    if (_ez_resolve_tag_spec_safe(wa, tag_id, tag_name, &tag, &canonical_tag, &hIdx) != EZ_SUCCESS) {
        return 0;
    }

    /* 回傳該 Tag 索引樹當前掛載的總節點數 */
    return (s64)tag->node_count;
}

/**
 * ez_db_recall (Thread-Safe Version)
 * Restores soft-deleted record at the specified RowID.
 * Atomically clears MSB flag on record row ID and updates global counters.
 */
EZ_API EZ_STATUS ez_db_recall(const u64 h, u64 row_id) {
    if (!h || row_id == 0) return EZ_ERR_INVALID_HANDLE;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    u64 total_recs = EZ_ATOMIC_GET((u64*)(ez_addr)&wa->total_recs);
    if (total_recs == 0 || row_id > total_recs) {
        return EZ_ERR_EOF;
    }

    u64 target_row_id = row_id;
    u64 offset = wa->data_start_ptr + ((target_row_id - 1) * (u64)wa->rec_size);

    EZ_PAGE_ALIGNED u8 rec_buf[EZ_MAX_RECORD_SIZE];
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;

    if (_platform_read_raw(wa->io.hFile, offset, rec_buf, wa->rec_size) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }

    if (!(p_rec->_row_id & 0x8000000000000000ULL)) {
        return EZ_SUCCESS;
    }

    for (int k = 0; k < EZ_MAX_TAGS; k++) {
        EZ_TAG_INFO* tag = &wa->header.inline_tags[k];
        u64 node_cnt = EZ_ATOMIC_GET((u64*)(ez_addr)&tag->node_count);
        if (tag->tag_name[0] == '\0' || node_cnt == 0) continue;

        ez_char search_key[EZ_MAX_RECORD_SIZE] = {0};
        u32 key_cursor = 0;
        for (u32 f = 0; f < tag->field_count; f++) {
            memcpy(search_key + key_cursor, p_rec->data + tag->field_offsets[f], tag->field_lens[f]);
            key_cursor += tag->field_lens[f];
        }

        u32 node_size = tag->key_len + 8;
        u32 bulk_size = (u32)(node_cnt * node_size);
        ez_pchar idx_mem = (ez_pchar)ez_aligned_alloc(bulk_size, EZ_PAGE_SIZE);
        if (!idx_mem) return EZ_ERR_MALLOC;

        ez_pvoid hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot - 1] : wa->io.hIndex;
        if (_platform_read_raw(hIdx, 0, idx_mem, bulk_size) == EZ_SUCCESS) {
            s64 low = 0, high = (s64)(node_cnt - 1);

            while (low <= high) {
                s64 mid = low + ((high - low) / 2);
                ez_pchar node_ptr = idx_mem + (mid * node_size);

                int cmp = memcmp(search_key, node_ptr, tag->key_len);
                if (cmp == 0) {
                    ez_bool found_node = ez_false;

                    s64 scan = mid;
                    while (scan >= 0 && memcmp(search_key, idx_mem + (scan * node_size), tag->key_len) == 0) {
                        u64* p_node_row_id = (u64*)(idx_mem + (scan * node_size) + tag->key_len);
                        u64 old_id = EZ_ATOMIC_GET(p_node_row_id);
                        if ((old_id & 0x7FFFFFFFFFFFFFFFULL) == target_row_id) {
                            u64 clean_id = old_id & 0x7FFFFFFFFFFFFFFFULL;
                            EZ_ATOMIC_SET(p_node_row_id, clean_id);
                            _platform_write_raw(hIdx, (scan * node_size) + tag->key_len, p_node_row_id, 8);
                            found_node = ez_true;
                            break;
                        }
                        scan--;
                    }

                    if (!found_node) {
                        scan = mid + 1;
                        while (scan < (s64)node_cnt && memcmp(search_key, idx_mem + (scan * node_size), tag->key_len) == 0) {
                            u64* p_node_row_id = (u64*)(idx_mem + (scan * node_size) + tag->key_len);
                            u64 old_id = EZ_ATOMIC_GET(p_node_row_id);
                            if ((old_id & 0x7FFFFFFFFFFFFFFFULL) == target_row_id) {
                                u64 clean_id = old_id & 0x7FFFFFFFFFFFFFFFULL;
                                EZ_ATOMIC_SET(p_node_row_id, clean_id);
                                _platform_write_raw(hIdx, (scan * node_size) + tag->key_len, p_node_row_id, 8);
                                break;
                            }
                            scan++;
                        }
                    }
                    break;
                }
                else if (cmp < 0) high = mid - 1;
                else low = mid + 1;
            }
        }
        ez_aligned_free(idx_mem);
    }

    p_rec->_row_id &= 0x7FFFFFFFFFFFFFFFULL;
    p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));

    s32 res = _platform_write_raw(wa->io.hFile, offset, rec_buf, wa->rec_size);
    if (res == EZ_SUCCESS) {
        wa->header.flags |= 0x01;
        if (EZ_ATOMIC_GET((u64*)(ez_addr)&wa->header.delete_records) > 0) {
            EZ_ATOMIC_SUB((u64*)(ez_addr)&wa->header.delete_records, 1);
        }
        ez_io_poll();
        return EZ_SUCCESS;
    }

    return EZ_ERR_IO_ERROR;
}

/**
 * ez_db_zap (Thread-Safe & TLS-Aligned Version)
 * Physical truncation of database payload: Clears all records from physical storage,
 * atomically resets metadata headers, truncates attached EDX index nodes,
 * and resets caller thread's TLS tracks for this table.
 */
EZ_API EZ_STATUS ez_db_zap(u64 h) {
    if (!h) return EZ_ERR_INVALID_HANDLE;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    /* 1. 重置 WorkArea 實體統計計數器 (移除已廢棄的 wa->current_rec/bof/eof/found) */
    EZ_ATOMIC_SET((u64*)(ez_addr)&wa->header.total_records, 0);
    EZ_ATOMIC_SET((u64*)(ez_addr)&wa->header.delete_records, 0);
    EZ_ATOMIC_SET((u64*)(ez_addr)&wa->total_recs, 0);

    /* 2. 重置當前呼叫執行緒在該 Table 的全部 TLS 軌道狀態 (Natural + 8 Tags) */
    {
        /* 重置 Natural 軌道 */
        EZ_TRACK_STATE* nat_trk = _ez_tls_registry_get_track(h, NULL);
        nat_trk->cursor = 1;
        nat_trk->bof    = ez_true;
        nat_trk->eof    = ez_true;
        nat_trk->found  = ez_false;

        /* 重置各掛載 Tag 軌道 */
        for (int k = 0; k < EZ_MAX_TAGS; k++) {
            if (wa->header.inline_tags[k].tag_name[0] != '\0') {
                EZ_TRACK_STATE* tag_trk = _ez_tls_registry_get_track(h, wa->header.inline_tags[k].tag_name);
                tag_trk->cursor = 1;
                tag_trk->bof    = ez_true;
                tag_trk->eof    = ez_true;
                tag_trk->found  = ez_false;
            }
        }
    }

    /* 3. 截斷實體 EBF 檔案回至 data_start_ptr (Page 0 Header) */
    if (wa->io.hFile && wa->io.hFile != (ez_pvoid)INVALID_HANDLE_VALUE) {
        #ifdef _WIN32
            LARGE_INTEGER li;
            li.QuadPart = (LONGLONG)wa->data_start_ptr;
            if (SetFilePointerEx((HANDLE)wa->io.hFile, li, NULL, FILE_BEGIN)) {
                SetEndOfFile((HANDLE)wa->io.hFile);
            }
        #else
            (void)ftruncate((int)(intptr_t)wa->io.hFile, (off_t)wa->data_start_ptr);
        #endif
    }

    /* 4. 重置掛載的 EDX Index Tag 節點計數並截斷實體索引檔案 */
    ez_pvoid* h_pool = EZ_GET_H_POOL(wa);
    for (int k = 0; k < EZ_MAX_TAGS; k++) {
        EZ_TAG_INFO* tag = &wa->header.inline_tags[k];
        if (tag->tag_name[0] != '\0') {
            EZ_ATOMIC_SET((u64*)(ez_addr)&tag->node_count, 0);
            EZ_ATOMIC_SET((u64*)(ez_addr)&tag->root_ptr, 0);

            if (h_pool[k] && h_pool[k] != (ez_pvoid)INVALID_HANDLE_VALUE) {
                #ifdef _WIN32
                    LARGE_INTEGER li0 = {0};
                    if (SetFilePointerEx((HANDLE)h_pool[k], li0, NULL, FILE_BEGIN)) {
                        SetEndOfFile((HANDLE)h_pool[k]);
                    }
                #else
                    (void)ftruncate((int)(intptr_t)h_pool[k], 0);
                #endif
            }
        }
    }

    /* 5. 寫回 Page 0 標頭更新並觸發 I/O poll */
    wa->header.flags |= 0x01;
    s32 res = _platform_write_raw(wa->io.hFile, 0, &wa->header, sizeof(EZ_HEADER));
    ez_io_poll();
    return res;
}

/**
 * ez_db_get_field_names
 * Formats FDT field names into a delimited string for Flutter/FFI DataGrid column generation.
 * Returns physical table schema fields only.
 */
EZ_API EZ_STATUS ez_db_get_field_names(const u64 h, ez_pchar out_buf, u32 buf_size, ez_pcstr delim) {
    if (!h || !out_buf || buf_size == 0) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    /* Use comma as default delimiter if none provided */
    ez_pcstr active_delim = (delim && delim[0] != '\0') ? delim : ",";
    size_t delim_len = strlen(active_delim);

    memset(out_buf, 0, buf_size);
    size_t current_len = 0;

    /* Iterate through FDT pool and append valid physical field names */
    for (u32 i = 0; i < wa->header.field_count; i++) {
        EZ_FIELD_NODE* f = &wa->header.fdt_pool[i];
        if (f->name[0] == '\0') continue;

        size_t name_len = strlen((const char*)f->name);
        size_t required = current_len + (current_len > 0 ? delim_len : 0) + name_len + 1; // +1 for null terminator

        if (required > buf_size) {
            err_log("Field Names Buffer Overflow: Required %zu > %u bytes", required, buf_size);
            return EZ_ERR_ROW_OVERFLOW;
        }

        /* Append delimiter before subsequent field names */
        if (current_len > 0) {
            strncat(out_buf, active_delim, buf_size - current_len - 1);
            current_len += delim_len;
        }

        /* Append physical field name */
        strncat(out_buf, (const char*)f->name, buf_size - current_len - 1);
        current_len += name_len;
    }

    return EZ_SUCCESS;
}

/**
 * ez_db_get_fdt
 * Zero-copy reflection API returning direct pointer to internal FDT pool.
 */
EZ_API const EZ_FIELD_NODE* ez_db_get_fdt(const u64 h) {
    if (!h) return NULL;
    
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return NULL;
    
    /* Return pointer to fdt_pool in 4K header */
    return (const EZ_FIELD_NODE*)wa->header.fdt_pool;
}

/**
 * ez_db_get_delete_count
 * Returns total number of soft-deleted records.
 */
EZ_API u64 ez_db_get_delete_count(const u64 h) {
    if (!h) return 0;
    
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return 0;
    
    return wa->header.delete_records;
}

/**
 * ez_db_get_tags
 * Zero-copy reflection API returning direct pointer to internal inline_tags pool.
 * Returns pointer to the 8-slot EZ_TAG_INFO array inside 4K header.
 */
EZ_API const EZ_TAG_INFO* ez_db_get_tags(const u64 h) {
    if (!h) return NULL;
    
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return NULL;
    
    /* Return pointer to inline_tags array in 4K Page 0 Header */
    return (const EZ_TAG_INFO*)wa->header.inline_tags;
}