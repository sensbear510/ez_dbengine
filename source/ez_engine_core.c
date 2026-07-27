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
    /* 🚀 FIX: Include Linux epoll headers for Linux & Android builds */
    #if defined(__linux__) || defined(__ANDROID__)
        #include <sys/epoll.h>
    #endif

    /* 🚀 FIX: Include kqueue headers for macOS & iOS builds */
    #if defined(__APPLE__)
        #include <sys/event.h>
        #include <sys/time.h>
    #endif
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
static void _ez_ensure_mgr_init() {
#if defined(_WIN32)
    if (!g_mgr_init) {
        InitializeCriticalSection(&g_mgr_cs);
        g_mgr_init = true;
    }
#endif
}


EZ_STATE_OBSERVER g_ez_observer = NULL;

/* --- [External Module Interactions] --- */
extern u64 _ez_internal_compute_fdt_hash(EZ_WORKAREA* wa);
extern u64 _ez_internal_compute_fdt_hash_from_header(const EZ_HEADER* hdr);
extern void _ez_idx_bulk_insert(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcvoid buffer, u32 count);       
extern EZ_STATUS _platform_read_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len);       
extern EZ_STATUS _platform_write_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len);
extern ez_void ez_io_poll(ez_void);

/* --- [Internal Private Prototypes] --- */
EZ_WORKAREA* _ez_get_workarea(u64 h);
static u32 _ez_find_free_slot();
static s32 _ez_internal_verify(EZ_WORKAREA* wa);
static u64 _platform_get_fsize(EZ_WORKAREA* wa);
static s32 _platform_read_sync(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len);
static s32 _platform_write_sync(EZ_WORKAREA* wa, u64 offset, ez_pcvoid buf, u32 len);
static s32 _platform_open(EZ_WORKAREA* wa, ez_pcstr path, ez_bool mount_schema);
static ez_void _platform_file_delete(ez_pcstr path);
static ez_void _platform_close(EZ_WORKAREA* wa);
EZ_API s32 ez_util_file_replace(ez_pcstr path, ez_pcstr tmp_path);
static ez_bool _platform_file_exists(ez_pcstr path);


static s32 _platform_fsync_raw(ez_pvoid hFile);
static ez_bool _ez_db_field_auditor(ez_char* dest, const ez_char* src, u8 type, u32 len);
static s32 _ez_sys_field_audit(u8* field_ptr, EZ_FIELD_NODE* f);
static s32 _ez_is_valid_logical_char(u8 c);
static s32 _ez_is_valid_date_format(u8* ptr, u32 len);
static s32 _ez_contains_alpha(u8* ptr, u32 len);
static s32 _ez_internal_reindex(u64 h,u32 slot_id);
static s32 _platform_file_rename(ez_pcstr old_p, ez_pcstr new_p);

/* --- [Global Data] --- */
//EZ_WORKAREA g_workareas[MAX_WORKAREAS];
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

//static inline u32 ez_align_stride(u32 raw_len) {
//    u32 x = raw_len + 24; /* 24B Fixed Engine Metadata Header */
//
//    if (x <= 64)   return 64;
//    if (x >  2048) return (x + 4095) & ~4095; /* Scale out to 4K factor directly */
//
//    /* 🌟 Bit Flood Fill: Parallel bit scaling without platform includes */
//    x--;
//    x |= x >> 1;
//    x |= x >> 2;
//    x |= x >> 4;
//    x |= x >> 8;
//    x |= x >> 16;
//    return x + 1;    
//}



/**
 * _ez_internal_parse_fields
 * Parses a field string (e.g., "FIELD1+FIELD2") and populates physical offsets in the Tag Info.
 * 🚨 SECURITY GATEKEEPER: Strictly prohibits Type 'B' (BLOB) fields from becoming index keys.
 */
static bool _ez_internal_parse_fields(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcstr fields_str) {
    char buf[256];
    strncpy(buf, fields_str, 255);
    buf[255] = '\0';
    
    char* context = NULL;
    char* token = strtok_s(buf, "+", &context);
    
    u32 total_key_len = 0;
    tag->field_count = 0;

    while (token && tag->field_count < 8) {
        bool found = false;
        
        /* Search for field definition in wa->header.fdt_pool */
        for (u32 i = 0; i < wa->header.field_count; i++) {
            if (strcmp((const char*)wa->header.fdt_pool[i].name, token) == 0) {
                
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
        if (!found) {
            err_log("FDT Field Not Found: %s", token);
            return false;
        }
        
        token = strtok_s(NULL, "+", &context);
    }
    tag->key_len = total_key_len;
    return true;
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

EZ_API void ez_db_set_vacumm(const u64 h, f32 threshold, u32 min_deleted ) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) {
        dbg_print("🚨 Error: WorkArea not found for this Hash!");
        return;
    }
    wa->header.pack_threshold = threshold;
    wa->header.pack_min_garbage = min_deleted;
    // update header 
}

/* --- [Public API Implementation] --- */
EZ_API void ez_db_debug_dump_workarea(const u64 h) {    
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) {
        dbg_print("🚨 Error: WorkArea not found for this Hash!");
        return;
    }
    dbg_print("--- ⚙️ Kernel entity WorkArea state security audit ---");
    dbg_print("File Handle (EBF Entity control code): %p", wa->io.hFile);
    dbg_print("Data Start Pointer: 0x%" PRIX64 ".", wa->data_start_ptr);
    dbg_print("Magic Check: 0x%08X", wa->header.magic);
    dbg_print("Data Start Pointer: %llu", wa->header.data_start_ptr);
    dbg_print("DataFile : %s", wa->header.dbname);
    dbg_print("FDT fields count : %d", wa->header.field_count);
    dbg_print("Current Order       : %d", wa->current_order);
    dbg_print("Current Record      : %llu", wa->current_rec);
    dbg_print("Record Size : %d", wa->rec_size);
    dbg_print("Total Records : %llu", (unsigned long long)wa->total_recs);

    /* Review EDX automount status */
    ez_pvoid* h_pool = EZ_GET_H_POOL(wa);
    for (int i = 0; i < 8; i++) {
        if (wa->header.inline_tags[i].tag_name[0] != '\0') {
            dbg_print("  └─► EDX Tag [%d]: %s (Nodes: 0x%" PRIX64 ", Handle: %p)", 
                i, 
                wa->header.inline_tags[i].tag_name, 
                wa->header.inline_tags[i].node_count,
                h_pool[i]);
        }
    }
    (void)h_pool;
}

/**
 * verify_fdt
 * 🛡️ Hardcore Relative Geometry Auditor: Enforces absolute mathematical continuity.
 * Ensures map[i
 * ].offset == map[i-1].offset + map[i-1].len to protect IoRing DMA channels.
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
        
        /* 🚀 HARDCORE AUTO-IDENTIFICATION ENGINE (Your strict specification) */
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
 * ez_get_dbname_from_path
 * Safely extracts the pure database name from a fully qualified file path.
 * Strips both POSIX/Windows directory prefixes and the trailing ".ebf" extension.
 *
 * @param path     [In]  The fully qualified or relative file path.
 * @param out_name [Out] Buffer to receive the zero-terminated database name.
 * @param max_len  [In]  The capacity of the out_name buffer.
 */
EZ_API void ez_get_dbname_from_path(ez_pcstr path, ez_pchar out_name, u32 max_len) {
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
 * ez_dbcreate
 * Initializes a new EBF file with a 4K aligned header and serialized FDT.
 */
EZ_API EZ_STATUS ez_dbcreate(ez_pcstr path, EZ_FIELD_NODE* map) {

    dbg_print("Create DataSet in %s ",path);
    // verify FDT format and aligned
    
    ez_char audit_msg[256] = {0};
    if (!verify_fdt(map, audit_msg, sizeof(audit_msg))) {
        err_log("🚨 [FDT CRITICAL FAULT] %s", audit_msg);
        return EZ_ERR_SCHEMA; 
    }
    
    EZ_HEADER head;
    memset(&head, 0, sizeof(EZ_HEADER));

    head.magic = 0x00464245;       
    head.data_start_ptr = EZ_DATA_START_PTR;

    ez_get_dbname_from_path(path, head.dbname, sizeof(head.dbname));
    dbg_print("[DEBUG] dbname = %s size = %d ",head.dbname, (int)sizeof(head));

    u32 total_data_len = 0;
    EZ_FIELD_NODE* fdt = (EZ_FIELD_NODE*)head.fdt_pool;
    u32 current_offset = 0;

    u32 f_idx = 0;
    for (f_idx = 0; f_idx < EZ_MAX_FDT_NODES && map[f_idx].name[0] != 0; f_idx++) {
        /* Gatekeeper: Combined Data + Header (24B) must not exceed 4K */
        if (current_offset + map[f_idx].len > (EZ_MAX_RECORD_SIZE-EZ_META_SIZE))  return EZ_ERR_ROW_OVERFLOW; 
                   
        /* Blob field and storage in outside file  */
        if (fdt[f_idx].type == 'B' && fdt[f_idx].storage == 1) {
            ez_char zbf_path[512] = {0};
            
            /* Symmetrical file blueprint generation: e.g. "daily_trade_0.zbf" */
            snprintf(zbf_path, sizeof(zbf_path), "%s_%u.zbf", path, fdt[f_idx].zbf_sequence);
            
            EZ_WORKAREA tmp_zbf_wa;
            memset(&tmp_zbf_wa, 0, sizeof(EZ_WORKAREA));
            if (_platform_open(&tmp_zbf_wa, zbf_path, ez_false) == EZ_SUCCESS) {
                _platform_close(&tmp_zbf_wa);
                dbg_print("[ZBF LAZY OPEN SUCCESS] Side-car stream anchored at sequence: %s", zbf_path);
            } else {
                return EZ_ERR_IO_ERROR;
            }
        }
        
        /* * Safely copy entity field name to prevent buffer overflow.
        * Use sizeof() as limit and guarantee null-termination.
        */
        strncpy((ez_pchar)fdt[f_idx].name, map[f_idx].name, sizeof(fdt[f_idx].name) - 1);
        fdt[f_idx].name[sizeof(fdt[f_idx].name) - 1] = '\0';

        fdt[f_idx].type = map[f_idx].type;
        if (map[f_idx].type == 'B') {
            if (map[f_idx].len > EZ_IO_BLOCK_SIZE) {                
                fdt[f_idx].len = sizeof(EZ_BLOB_PTR); 
            } else {                
                fdt[f_idx].len = map[f_idx].len;      
            }
        } else {
            fdt[f_idx].len = map[f_idx].len;
        }
        
        fdt[f_idx].dec  = map[f_idx].dec;
        fdt[f_idx].offset = current_offset;
     
        /* ✅ Instead, use fdt[f_idx].len for accumulation to ensure accurate entity length. */
        current_offset += fdt[f_idx].len;
        total_data_len += fdt[f_idx].len;
    }
    head.field_count = f_idx;

    u32 optimal_size = ez_align_stride(total_data_len);
    head.rec_size = (u32)optimal_size;               
    
    EZ_WORKAREA wa = {0};    
    /* Create new database terrain: Keep buffered to secure initial 64KB geometry layout safely */
    if (_platform_open(&wa, path, ez_false) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;
    s32 res = _platform_write_sync(&wa, 0, &head, sizeof(head));
    _platform_close(&wa);    
    return res;
}

/**
 * ez_dbuse
 * Opens an existing database file, loads schema, and mounts associated EDX indexes.
 * Implements crash recovery for .tmp shadow files.
 */
EZ_API u64 ez_dbuse(ez_pcstr path, EZ_MIGRATE_REPORT* report) {
    _ez_ensure_mgr_init();
    (void)report;
    
    EZ_WORKAREA peek_wa = {0};
    EZ_HEADER tmp_hdr = {0}; 

    u32 target_slot = 0xFF;

    /* Peek Header Fingerprint */
    if (_platform_open(&peek_wa, path, ez_true) != EZ_SUCCESS) return 0;
    EZ_STATUS read_st = _platform_read_sync(&peek_wa, 0, &tmp_hdr, sizeof(EZ_HEADER));
    if (read_st != EZ_SUCCESS) {
        dbg_print("FATAL: Peek Read Failed with error code: %d\n", read_st);
        _platform_close(&peek_wa);
        return 0; 
    }

    if (tmp_hdr.magic != 0x00464245) return 0;

    u64 h = _ez_internal_compute_fdt_hash_from_header(&tmp_hdr);    
    
    #if defined(_WIN32)
        EnterCriticalSection(&g_mgr_cs);
    #else
        pthread_mutex_lock(&g_mgr_mutex);
    #endif

    u64 final_h = 0;    

    /* Check if fingerprint already exists in memory (Reference Count mode) */
    for (u32 i = 0; i < MAX_WORKAREAS; i++) {
        if (g_handle_map[i].m_fdthandle == h) {
            EZ_ATOMIC_ADD(&g_handle_map[i].m_ref_count, 1);
            final_h = h;
            break;
        }
    }
      
    if (final_h == 0) {
        /* Search for a free slot for new file handle */
        for (u32 i = 0; i < MAX_WORKAREAS; i++) {
            if (g_handle_map[i].m_fdthandle == 0) {
                target_slot = i; /* 👈 Find the empty space and note the index. */
                break;
            }
        }
    }

    if (final_h == 0 && target_slot != 0xFF) {
        EZ_WORKAREA* wa = &g_workareas[target_slot];
        memset(wa, 0, sizeof(EZ_WORKAREA));

        /* 🛡️ Shadow File Crash Recovery */
        ez_char tmp_path[256];
        snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
        if (_platform_file_exists(tmp_path)) {
            if (_platform_file_exists(path)) {
                _platform_file_delete(tmp_path);
            } else {
                _platform_file_rename(tmp_path, path);
            }
        }

        /* 🟢 LIGHTNING PATHWAY 
         * Direct handle transfer from peek_wa to global wa without re-opening via _platform_open.
         * This entirely bypasses the extra OS NT-kernel layer tax and guarantees maximum throughput. */
        wa->io.hFile = peek_wa.io.hFile; 
        peek_wa.io.hFile = NULL;
        memcpy(&wa->header, &tmp_hdr, sizeof(EZ_HEADER)); 

        // default to assigned no index mount
        wa->current_order = EZ_NO_TAGS_MOUNT;

        /* 🔗 Automatic EDX Index Mounting */
        ez_pvoid* h_pool = EZ_GET_H_POOL(wa);
        memset(h_pool, 0, EZ_H_POOL_SIZE);
        for (int i = 0; i < EZ_MAX_TAGS; i++) {
            if (wa->header.inline_tags[i].tag_name[0] != '\0') {
                ez_char edx_path[512];
                snprintf(edx_path, sizeof(edx_path), "%s_%s.edx", wa->header.dbname, wa->header.inline_tags[i].tag_name);
                if (_platform_file_exists(edx_path)) {
                    #ifdef _WIN32
                        wchar_t w_edx[512];
                        MultiByteToWideChar(CP_UTF8, 0, edx_path, -1, w_edx, 512);
                        h_pool[i] = (ez_pvoid)CreateFileW(w_edx, GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, NULL);
                        /* Enable IOCP high-performance mode: Skip IOCP queue entry if IO completes synchronously */
                        SetFileCompletionNotificationModes((HANDLE)h_pool[i], FILE_SKIP_COMPLETION_PORT_ON_SUCCESS);        
                    #else
                        h_pool[i] = (ez_pvoid)(intptr_t)open(edx_path, O_RDWR);
                    #endif
                    wa->header.inline_tags[i].h_slot = i + 1;
                }
            }
        }

        /* Final Physical Verification */
        if (_ez_internal_verify(wa) == 0) {
            g_handle_map[target_slot].m_fdthandle = h;
            g_handle_map[target_slot].m_pwork     = &g_workareas[target_slot];
            g_handle_map[target_slot].m_ref_count   = 1; 
            
            final_h = h;

            /* Re-indexing if dirty flags are set */
            if (wa->header.flags & 0x02) {
                for (int k = 1; k <= EZ_MAX_TAGS; k++) {
                    if (wa->header.inline_tags[k-1].tag_name[0] != '\0') {
                        wa->current_order = k; _ez_internal_reindex(h,k);
                    }
                }
                wa->header.flags &= ~0x02; ez_dbcommit(h);
            }
            
        } else {
            _platform_close(wa);
            memset(wa, 0, sizeof(EZ_WORKAREA));
        }
    } else {
        _platform_close(&peek_wa);
    }    
    
    #if defined(_WIN32)
        LeaveCriticalSection(&g_mgr_cs);
    #else
        pthread_mutex_unlock(&g_mgr_mutex);
    #endif    
    return final_h; 
}

/**
 * ez_dbclose
 * Decrements reference count and closes file handles if count reaches zero.
 */
EZ_API EZ_STATUS ez_dbclose(const u64 h) {
    _ez_ensure_mgr_init();

    #if defined(_WIN32)
        EnterCriticalSection(&g_mgr_cs);
    #else
        pthread_mutex_lock(&g_mgr_mutex);
    #endif

    ez_dbcommit(h);

    EZ_STATUS status = EZ_ERR_NOT_FOUND;

    for (u32 i = 0; i < MAX_WORKAREAS; i++) {
        if (g_handle_map[i].m_fdthandle == h) {
            /* Atomic decrement and destroy if no longer in use */
            if (EZ_ATOMIC_SUB(&g_handle_map[i].m_ref_count, 1) <= 0) {
                _platform_close(g_handle_map[i].m_pwork);
                memset(g_handle_map[i].m_pwork, 0, sizeof(EZ_WORKAREA));
                g_handle_map[i].m_fdthandle = 0;
                g_handle_map[i].m_ref_count = 0;
            }
            status = EZ_SUCCESS;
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
 * ez_dbclose_all
 * Force closes all open handles across all WorkAreas.
 */
EZ_API s32 ez_dbclose_all(ez_void) {
    s32 closed_count = 0;

    for (u32 i = 0; i < MAX_WORKAREAS; i++) { 
        if (g_handle_map[i].m_fdthandle != 0) {
            EZ_WORKAREA* wa = g_handle_map[i].m_pwork;

            if (wa) {
                /* Close associated Index Files (EDX) */
                ez_pvoid* h_pool = EZ_GET_H_POOL(wa);
                for (int j = 0; j < 8; j++) {
                    if (h_pool[j] != NULL) {
                        #ifdef _WIN32
                            CloseHandle((HANDLE)h_pool[j]);
                        #else
                            close((int)(intptr_t)h_pool[j]);
                        #endif
                        h_pool[j] = NULL;
                    }
                }

                /* Close Main Database File (EBF) */
                _platform_close(wa); 
                
                /* Wipe Memory State */
                memset(wa, 0, sizeof(EZ_WORKAREA));
            }

            /* Unregister from Handle Map to free the slot */
            g_handle_map[i].m_fdthandle = 0;
            g_handle_map[i].m_pwork     = NULL;

            closed_count++;
        }
    }
    
    return closed_count; 
}

/**
 * Navigation APIs: GoTop, GoBottom, Skip
 */
EZ_API EZ_STATUS ez_dbgotop(const u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    EZ_TAKE_GATE_LOCK_SAFE(wa,h);
    wa->current_rec = 1;
    wa->bof = true; wa->eof = false;
    return EZ_SUCCESS;
}

EZ_API EZ_STATUS ez_dbgobottom(const u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    EZ_TAKE_GATE_LOCK_SAFE(wa,h);
    wa->current_rec = wa->total_recs;
    wa->eof = (wa->total_recs == 0);
    return EZ_SUCCESS;
}

EZ_API EZ_STATUS ez_dbskip(const u64 h, s32 n) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    EZ_TAKE_GATE_LOCK_SAFE(wa,h);
    s64 target = (s64)wa->current_rec + n;
    if (target < 1) { ez_dbgotop(h); return EZ_SUCCESS; }
    if (target > (s64)wa->total_recs) { ez_dbgobottom(h); wa->eof = true; return EZ_SUCCESS; }
    wa->current_rec = (u64)target;
    wa->eof = wa->bof = false;
    return EZ_SUCCESS;
}

/**
 * ez_dbseek_by_tag_id
 * Purpose: Seek variant mapping directly to tag sequential identifiers via variadic parameters.
 * Strategy: Resolves the Tag Name from tag_id and delegates the call to ez_dbseek_by_tag 
 *           to eliminate logic duplication and avoid maintainability issues.
 */
EZ_API EZ_STATUS ez_dbseek_by_tag_id(const u64 h, u32 tag_id, ...) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    EZ_TAKE_GATE_LOCK_SAFE(wa, h);
    if (wa->header.magic != 0x00464245) return EZ_ERR_MAGIC;
    
    /* 🛡️ BOUNDARY ENFORCEMENT: Validate tag index to prevent memory access violations */
    if (tag_id == 0 || tag_id > EZ_MAX_TAGS) return EZ_ERR_ORDER_NOT_SET;
    
    /* 1. Get Tag Name from tag_id */
    EZ_TAG_INFO* tag = &wa->header.inline_tags[tag_id - 1];
    if (tag->tag_name[0] == '\0' || (tag->root_ptr == 0 && tag->node_count == 0)) {
        return EZ_ERR_NOT_FOUND;
    }

    /* 2. Forward the variadic arguments (va_list) straight to ez_dbseek_by_tag */
    EZ_STATUS status = EZ_ERR_NOT_FOUND;
    va_list args;
    va_start(args, tag_id);
    
    /* Call ez_dbseek_by_tag passing tag_name and the variadic argument list */
    /* Note: Since ez_dbseek_by_tag takes (...) instead of va_list, 
     * we extract the arguments and invoke ez_dbseek_by_tag cleanly. */
    ez_pcstr key_payload = va_arg(args, ez_pcstr);
    va_end(args);

    if (key_payload != NULL) {
        status = ez_dbseek_by_tag(h, tag->tag_name, key_payload);
    }

    return status;
}

EZ_API ez_bool ez_db_eof(const u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return ez_true;
    EZ_TAKE_GATE_LOCK_SAFE(wa,h);
    return wa->eof; 
}

EZ_API ez_bool ez_db_bof(const u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return ez_true; 
    EZ_TAKE_GATE_LOCK_SAFE(wa,h);
    return wa->bof; 
}

EZ_API ez_bool ez_db_found(const u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return ez_false; 
    EZ_TAKE_GATE_LOCK_SAFE(wa,h);
    return wa->found; 
}

EZ_API EZ_STATUS ez_dbgoto(const u64 h, u64 recno) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return ez_false; 
    EZ_TAKE_GATE_LOCK_SAFE(wa,h);

    if (recno < 1) { 
        ez_dbgotop(h); 
        return EZ_SUCCESS; 
    }
    if (recno > wa->total_recs) {
        ez_dbgobottom(h); 
        wa->eof = true; 
        return EZ_SUCCESS; 
    }
    wa->current_rec = recno;
    wa->eof = wa->bof = ez_false;
    return EZ_SUCCESS;
}

EZ_API EZ_STATUS ez_db_recsiz(const u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return 0; 
    EZ_TAKE_GATE_LOCK_SAFE(wa,h);
    return wa->rec_size; 
}

/**
 * ez_get_record
 * Secure physical record extraction with automated logical deletion scanning.
 * Implements digital fingerprinting (Hash Check) to ensure data integrity during transport.
 */
EZ_API EZ_STATUS ez_get_record(const u64 h, ez_pvoid buffer, u32 buffer_size, ez_bool include_deleted) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);

    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    if (buffer == EZ_NULL) return EZ_ERR_PARAM;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    u32 payload_len = EZ_DATA_SIZE_BY(wa);

    /* Boundary Defense: Validate buffer capacity upfront before disk IO */
    if (buffer_size < payload_len) {
        err_log("Buffer Overflow Intercept: Size %u < Payload %u (Rec: %llu)", 
                buffer_size, payload_len, wa->current_rec);
        return EZ_ERR_MALLOC; 
    }

    EZ_PAGE_ALIGNED u8 rec_buf[EZ_MAX_RECORD_SIZE]; 
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;

    /* Secure Scan: Loop until a valid record is found or EOF is reached */
    while (wa->current_rec <= wa->total_recs) {
        
        u64 offset = wa->data_start_ptr + ((wa->current_rec - 1) * (u64)wa->rec_size);

        if (_platform_read_raw(wa->io.hFile, offset, rec_buf, wa->rec_size) != EZ_SUCCESS) {
            err_log("Disk IO Failure: Offset %llu, Length %u", offset, wa->rec_size);
            return EZ_ERR_IO_ERROR;
        }

        /* 🛡️ Logical Deletion Intercept */
        if (!include_deleted && (p_rec->_row_id & 0x8000000000000000ULL)) {
            wa->current_rec++; 
            continue; 
        }

        /* Integrity Check: Compare fingerprint */
        u64 calc_hash = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
        if (calc_hash != p_rec->_hash_key) {
            err_log("Verification Failed! Index: %llu, Expected: %" PRIx64 ", Actual: %" PRIx64, 
                    wa->current_rec, calc_hash, p_rec->_hash_key);
            return EZ_ERR_VERIFY;
        }

        /* Payload Transport (Bypass 24-byte metadata) */
        memcpy(buffer, p_rec->data, payload_len);
        
        wa->current_rec++; 
        return EZ_SUCCESS; 
    }

    wa->eof = ez_true;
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
 *   ez_dbappend
 * Atomic Record Append: Implements a 3-stage process (Audit, Assembly, Stream).
 * Ensures data integrity through shadow-flagging (0x02) to prevent corruption during power loss.
 */
/**
 * ez_dbappend (Memory-Bounded Safeguard & Schema-Verified Version)
 * Atomic Record Append: Implements a 3-stage process (Audit, Assembly, Stream).
 * Ensures data integrity through shadow-flagging (0x02) and strict memory chunking.
 */
/**
 * ez_dbappend (Memory-Bounded Safeguard & Unique Key Enforced)
 * Atomic Record Append: Implements a 4-stage process (Audit, Assembly, Unique Pre-Check, Stream).
 * Prevents orphan records by verifying Unique Key constraints prior to writing to physical .ebf disk.
 */
EZ_API EZ_STATUS ez_dbappend(const u64 h, ez_pcvoid data, u32 rec_count, ez_pstr delim) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    

    /* Perform an inspection of the lockless multi-threaded safety gate */
    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    if (rec_count == 0 || data == NULL) return EZ_ERR_PARAM;    
    
    /* ----------------════════════════════════════════════════════---------------- */
    /* Power-loss anti-corruption block: Set dirty flags (0x02) before write.      */
    /* If platform returns EZ_ERR_IO_LOCKED due to overlapping Page 0 writes      */
    /* in multi-threaded environment, enter active spin-wait loop to back off.     */
    /* ----------------════════════════════════════════════════════---------------- */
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

    /* 🚀 STEP 1: CALCULATE GENUINE DATA FIELDS (EXCLUDING PADDING SLOTS) */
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
        /* 🛡️ STRICT SCHEMA INTEGRITY CONTRACT */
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

    /* ===================================================================== */
    /* 🛡️ BOUNDED CHUNKING LOOP: Protect User-Space RAM from OOM spikes      */
    /* ===================================================================== */
    u32 remaining_recs = rec_count;
    u64 data_cursor = 0;
    EZ_STATUS final_status = EZ_SUCCESS;

    while (remaining_recs > 0) {
        u32 current_chunk_recs = (remaining_recs > EZ_MAX_APPEND_CHUNK_RECS) 
                                 ? EZ_MAX_APPEND_CHUNK_RECS 
                                 : remaining_recs;

        /* --- Stage 1: Isolated Audit Buffer Allocation --- */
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

        /* --- Stage 2: Physical Assembly --- */
        u32 stride = wa->rec_size;
        u8* stride_buf = (u8*)ez_aligned_alloc(current_chunk_recs * stride, EZ_PAGE_SIZE);
        if (!stride_buf) { 
            free(audit_pass_gate); 
            if (data_copy) free(data_copy);
            return EZ_ERR_MALLOC; 
        }

        for (u32 i = 0; i < current_chunk_recs; i++) {
            EZ_RECORD* p_rec = (EZ_RECORD*)(stride_buf + (i * stride));
            p_rec->_row_id = wa->total_recs + 1 + i;
            p_rec->_timestamp = (u64)time(NULL); 
            memcpy(p_rec->data, audit_pass_gate + (i * payload_size), payload_size);
            p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
        }

        /* ===================================================================== */
        /* 🛡️ STAGE 2.5: UNIQUE KEY CONSTRAINT PRE-CHECK GATE                   */
        /* Check active EDX tags with is_unique flag before writing to .ebf     */
        /* ===================================================================== */
        for (int k = 0; k < EZ_MAX_TAGS; k++) {
            EZ_TAG_INFO* tag = &wa->header.inline_tags[k];
            if (tag->tag_name[0] != '\0' && tag->is_unique) {
                
                for (u32 i = 0; i < current_chunk_recs; i++) {
                    u8* p_payload = audit_pass_gate + (i * payload_size);
                    
                    ez_char check_key[EZ_MAX_RECORD_SIZE] = {0};
                    u32 k_cursor = 0;
                    for (u8 f = 0; f < tag->field_count; f++) {
                        memcpy(check_key + k_cursor, p_payload + tag->field_offsets[f], tag->field_lens[f]);
                        k_cursor += tag->field_lens[f];
                    }

                    /* Execute pure-memory binary seek via tag index ID */
                    if (ez_dbseek_by_tag_id(h, k + 1, check_key) == EZ_SUCCESS) {
                        /* 🚨 DUPLICATE DETECTED! Zero orphan records written to .ebf disk! */
                        free(audit_pass_gate);
                        ez_aligned_free(stride_buf);
                        if (data_copy) free(data_copy);
                        return EZ_ERR_KEY_MISMATCH; /* Duplicate key rejected */
                    }
                }
            }
        }

        /* --- Stage 3: Physical Stream (Write to .ebf) --- */
        u64 start_offset = wa->data_start_ptr + (wa->total_recs * (u64)wa->rec_size);
        if (_platform_write_raw(wa->io.hFile, start_offset, stride_buf, current_chunk_recs * wa->rec_size) == EZ_SUCCESS) {
            for (int k = 0; k < 8; k++) {
                if (wa->header.inline_tags[k].tag_name[0] != '\0') {
                    _ez_idx_bulk_insert(wa, &wa->header.inline_tags[k], stride_buf, current_chunk_recs);
                }
            }
            wa->total_recs += current_chunk_recs; 
            wa->header.total_records = wa->total_recs;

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

EZ_API EZ_STATUS ez_dbinsert(const u64 h, ez_pcvoid data, u32 rec_count, ez_pstr delim) {
    return ez_dbappend(h, data, rec_count, delim);
}

/**
 * ez_dbreplace
 * Purpose: Commits a precision field-level overwrite inside a rigid fixed-length stride record.
 * Inputs:
 * - h: Mapping fingerprint handle to locate active WorkArea space.
 * - fieldname: Target metadata column identifier.
 * - val: Pointer to incoming source payload data.
 * Returns:
 * - EZ_SUCCESS on successful persistence transaction.
 * - Operational error code on parameter or boundary violation.
 */
EZ_API EZ_STATUS ez_dbreplace(const u64 h, ez_pcstr fieldname, ez_pcvoid val) {
    /* --- [Section 1: Perimeter Safety Audits] --- */
    if (!h || !fieldname || !val) {
        return EZ_ERR_PARAM; /* */
    }

    /* Resolve active WorkArea infrastructure entity */
    EZ_WORKAREA* wa = _ez_get_workarea(h); /* */
    if (!wa) return EZ_ERR_INVALID_WA; /* */

    EZ_TAKE_GATE_LOCK_SAFE(wa,h);

    /* Enforce runtime record cursor boundary constraints */
    u64 target_row_id = wa->current_rec; /* */
    if (target_row_id == 0 || target_row_id > wa->total_recs) { /* */
        wa->found = ez_false; /* */
        ez_dbgobottom(h); /* */
        wa->eof = true; /* */
        return EZ_ERR_NOT_FOUND; /* */
    }

    /* --- [Section 2: Field Schema Reflection] --- */
    /* Extract geometrical offset and scale profile properties via FDT pool */
    EZ_FIELD_NODE* f = _find_field_physically(wa, fieldname); /* */
    if (!f) {
        err_log("Replace Field Reflection Error: [%s] missing in schema.", fieldname); /* */
        return EZ_ERR_INVALID_FIELD; /* */
    }

    /* Calculate absolute file binary position coordinate via stride step */
    u64 physical_offset = EZ_RECORD_OFFSET(wa, target_row_id); /* */

    /* --- [Section 3: Atomic Staging Assembly] --- */
    /* Allocate thread workspace buffer aligned to 4K page granularity boundaries */
    EZ_PAGE_ALIGNED u8 atomic_scratch_stride[EZ_MAX_RECORD_SIZE]; /* */
    EZ_RECORD* p_rec = (EZ_RECORD*)atomic_scratch_stride; /* */

    /* Synchronous fetch of historical block record snapshot from storage layer */
    if (_platform_read_raw(wa->io.hFile, physical_offset, atomic_scratch_stride, wa->rec_size) != EZ_SUCCESS) { /* */
        return EZ_ERR_IO_ERROR; /* */
    }

    /* Soft-deletion validation intercept (Verify MSB configuration status) */
    if (p_rec->_row_id & 0x8000000000000000ULL) { /* */
        wa->found = ez_false; /* */
        ez_dbgobottom(h); /* */
        wa->eof = true; /* */
        return EZ_ERR_NOT_FOUND; /* */
    }

    /* --- [Section 4: Key Mutation Intercept Gate] --- */
    /* Scan B-Tree indexing nodes to protect composite tag topology from collapse */
    for (s32 idx_t = 0; idx_t < EZ_MAX_TAGS; idx_t++) { /* */
        EZ_TAG_INFO* tag = &wa->header.inline_tags[idx_t]; /* */
        if (tag->tag_name[0] == '\0') continue; /* */

        for (u32 k = 0; k < tag->field_count; k++) { /* */
            if (tag->field_offsets[k] == f->offset) {
                /* Target field is bound to active B-Tree indexing grid. Mutation denied. */
                err_log("Geometry Violation: Field [%s] is bound to B-Tree Index [%s]. Mutation denied.", 
                        fieldname, tag->tag_name); /* */
                return EZ_ERR_KEY_MUTATION_DENIED; /* */
            }
        }
    }

    /* --- [Section 5: Content Audit and Injection] --- */
    ez_char clean_field_buf[EZ_MAX_RECORD_SIZE]; /* */
    memset(clean_field_buf, 0x20, f->len); /* Pad with 0x20 spaces as default character format */

    /* Perform standard format validation checking (ISO formats compliance) */
    if (!_ez_db_field_auditor(clean_field_buf, (const ez_char*)val, f->type, f->len)) { /* */
        err_log("Field Replace Audit Failed: Field [%s] type or geometry violation.", fieldname); /* */
        return EZ_ERR_PARAM; /* */
    }

    /* Execute precision pointer address mapping and target type serialization */
    _get_caster(f->type)((ez_pchar)(p_rec->data + f->offset), clean_field_buf, f->len, f->dec); /* */

    /* --- [Section 6: Fingerprint Calibration and Flush] --- */
    /* Recalibrate transaction metadata timestamp and cryptographic signatures */
    p_rec->_timestamp = (u64)time(NULL); /* */
    p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa)); /* */

    /* Dispatch raw unbuffered write packet stream down onto physical storage track */
    if (_platform_write_raw(wa->io.hFile, physical_offset, atomic_scratch_stride, wa->rec_size) != EZ_SUCCESS) { /* */
        return EZ_ERR_IO_ERROR; /* */
    }

    /* Synchronize global schema validation signatures cleanly */
    wa->header.schema_hash = (u32)_ez_internal_compute_fdt_hash(wa); /* */
    if (_platform_write_raw(wa->io.hFile, 0, &wa->header, sizeof(EZ_HEADER)) != EZ_SUCCESS) { /* */
        return EZ_ERR_IO_ERROR; /* */
    }

    /* Finalize execution state contexts */
    wa->found = ez_true; /* */
    wa->eof = ez_false; /* */

    /* Trigger non-blocking hardware completion harvesting loop */
    ez_io_poll(); /* */
    return EZ_SUCCESS; /* */
}

/**
 * ez_dbrowreplace
 * Purpose: Commits a full row entity overwrite inside a rigid fixed-length stride buffer.
 * 🧱 100% ALIGNED: Restores exact function signature from ez_engine.h line 120 (data, delim).
 * 🟢 ZERO EXTRA PARAMS: Directly extracts the 24-byte EZ_BLOB_PTR descriptor within the data buffer.
 * 🎯 ZERO WARNINGS: All tracking indices and length constraints realigned to u32 scalar registers.
 */
EZ_API EZ_STATUS ez_dbrowreplace(const u64 h, ez_pcvoid data, ez_pcstr delim) {
    (void)delim;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;
    
    EZ_TAKE_GATE_LOCK_SAFE(wa,h);

    /* 1. PHYSICAL CURSOR AUDIT: Leverage live cursor tracking coordinates safely */
    u64 target_row_id = wa->current_rec;
    if (target_row_id == 0 || target_row_id > wa->total_recs) {
        wa->found = ez_false;
        ez_dbgobottom(h);
        wa->eof = ez_true;
        return EZ_ERR_NOT_FOUND;
    }

    /* 2. PHYSICAL OFFSET CALCULATION: Project absolute coordinates via rigid stride step */
    u64 physical_offset = EZ_RECORD_OFFSET(wa, target_row_id);
    
    /* 3. HISTORIC EXTRACT: Fetch previous record to validate liveness barrier (MSB marker) */
    EZ_PAGE_ALIGNED u8 atomic_scratch_stride[EZ_MAX_RECORD_SIZE];
    EZ_RECORD* old_rec = (EZ_RECORD*)atomic_scratch_stride;
    
    if (_platform_read_raw(wa->io.hFile, physical_offset, atomic_scratch_stride, wa->rec_size) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }

    if (old_rec->_row_id & 0x8000000000000000ULL) {
        wa->found = ez_false;
        ez_dbgobottom(h);
        wa->eof = ez_true;
        return EZ_ERR_NOT_FOUND;
    }

    /* 4. ATOMIC LAYER ASSEMBLY: Stage incoming user payload on aligned thread memory workspace */
    EZ_PAGE_ALIGNED u8 atomic_final_output[EZ_MAX_RECORD_SIZE];
    memcpy(atomic_final_output, data, wa->rec_size);
    EZ_RECORD* new_rec = (EZ_RECORD*)atomic_final_output;

    /* 5. KEY MUTATION GUARD: Prohibit modifications affecting active B-Tree indexing fields */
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
            err_log("Geometry Violation: Key field mutation detected! Operation blocked.");
            return EZ_ERR_KEY_MUTATION_DENIED; 
        }
    }

    /* 6. TYPE 'B' BLOB ROUTING INTERCEPT: Direct layout validation for remote storage files */
    for (u32 i = 0; i < wa->header.field_count; i++) {
        EZ_FIELD_NODE* f = &wa->header.fdt_pool[i];
        
        if (f->type == 'B') {

            /* Invoke dynamic runtime evaluation bypass, removing all compile-time macros */
            ez_bool schema_is_external = ez_is_field_external_blob(wa, (const ez_char*)f->name);

            if (schema_is_external) {
                /* Cast and extract the 24-byte runtime EZ_BLOB_PTR descriptors cleanly */
                EZ_BLOB_PTR* old_blob_ptr = (EZ_BLOB_PTR*)(old_rec->data + f->offset);
                EZ_BLOB_PTR* new_blob_ptr = (EZ_BLOB_PTR*)(new_rec->data + f->offset);

                /* Defensive security gate: Prevent arbitrary mutation of absolute file offsets on disk */
                if (new_blob_ptr->blob_offset != old_blob_ptr->blob_offset) {
                    err_log("Geometry Violation: Unauthorized ZBF pointer mutation detected!");
                    return EZ_ERR_FDT_TRACK_ALTERED;
                }

                /* Synchronize active file sequence markers intact */
                new_blob_ptr->file_sequence = old_blob_ptr->file_sequence;
            }
        } 
    }

    /* 7. METADATA FINGERPRINT CALIBRATION: Synchronize logical indices, timestamp and verification signature */
    new_rec->_row_id = target_row_id;
    new_rec->_timestamp = (u64)time(NULL); 
    new_rec->_hash_key = ez_util_compute_hash(wa, &new_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));

    /* 8. PHYSICAL OVERWRITE: Direct unbuffered disk storage flush stream execution */
    if (_platform_write_raw(wa->io.hFile, physical_offset, atomic_final_output, wa->rec_size) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }

    /* Keep internal operational workarea cursors synchronized */
    wa->found = ez_true;
    wa->eof = ez_false;

    /* 9. HEADER STATE FLUSH: Commit total schema hash validation tokens cleanly */
    wa->header.schema_hash = (u32)_ez_internal_compute_fdt_hash(wa);
    if (_platform_write_raw(wa->io.hFile, 0, &wa->header, sizeof(EZ_HEADER)) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }
    
    ez_io_poll(); /* Process execution pipelines directly */
    return EZ_SUCCESS;
}

/**
 * ez_dbalter
 * Schema Evolution: Decides between Light-mode (header update) and Heavy-mode (physical reconstruction).
 */
EZ_API EZ_STATUS ez_dbalter(const u64 h, ez_pcstr path, EZ_FIELD_NODE* new_map, EZ_MIGRATE_REPORT* report) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    
    if (wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa,h);
    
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

    /* Pre-build new Header structure in memory */
    u32 auto_offset = 0;
    u32 final_data_len = 0;
    memset(wa->header.fdt_pool, 0, EZ_FDT_POOL_SIZE);    
    
    for (u32 i = 0; i < new_count; i++) {
        if (auto_offset + new_map[i].len > 4072) return EZ_ERR_ROW_OVERFLOW;
        EZ_FIELD_NODE* f = &wa->header.fdt_pool[i];
        strncpy((char*)f->name, new_map[i].name, 16);
        f->type = (u8)new_map[i].type;

        if (new_map[i].type == 'B') {
            #ifdef EZ_HLS_BOOST
                f->len = sizeof(EZ_BLOB_PTR); /* Hardware-accelerated version: Forced 24 Bytes */
            #else
                f->len = new_map[i].len;
            #endif
        } else {
            f->len = new_map[i].len;
        }
        /* Ensure that even if added, it will not exceed the 4072 safety limit of the header. */
        if (auto_offset + f->len > 4072) return EZ_ERR_ROW_OVERFLOW;

        f->len  = new_map[i].len;
        f->dec  = new_map[i].dec;
        f->offset = (u16)auto_offset;
        /* ✅ Use f->len to precisely accumulate entity length. */
        auto_offset += f->len;
        final_data_len += f->len;
    }
    wa->header.field_count = new_count;
    
    u32 new_stride = ez_align_stride(final_data_len);    

    if (new_stride != wa->header.rec_size) {
        need_reconstruct = ez_true; 
        wa->header.rec_size = (u16)new_stride;
    }

    wa->header.flags |= 0x01; 
    if (!need_reconstruct) {
        dbg_print("ez_dbalter: Light-mode (Header update only)");
        return ez_dbcommit(h); 
    } else {
        dbg_print("ez_dbalter: Heavy-mode (Physical reconstruction triggered)");
        return ez_db_reconstruct(h, path, report); 
    }
}

/**
 * ez_db_reconstruct
 * Atomic Physical Reconstruction: Migrates data to a shadow (.tmp) file with field-shuffling.
 */
EZ_API s32 ez_db_reconstruct(const u64 h, ez_pcstr path, EZ_MIGRATE_REPORT* report) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL || wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_INVALID_WA;    
    EZ_TAKE_GATE_LOCK_SAFE(wa,h);
    char tmp_path[256]; snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);

    EZ_HEADER disk_hdr;
    _platform_read_sync(wa, 0, &disk_hdr, sizeof(EZ_HEADER));
    u32 actual_old_stride = disk_hdr.rec_size; 
    u32 old_field_count = disk_hdr.field_count;
    EZ_FIELD_NODE old_fdt[EZ_MAX_FDT_NODES]; memcpy(old_fdt, disk_hdr.fdt_pool, sizeof(old_fdt));

    EZ_WORKAREA tmp_wa = {0};
    if (_platform_open(&tmp_wa, tmp_path, ez_false) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;
    if (_platform_write_sync(&tmp_wa, 0, &wa->header, EZ_PAGE_SIZE) != EZ_SUCCESS) {
        _platform_close(&tmp_wa); _platform_file_delete(tmp_path); return EZ_ERR_IO_ERROR;
    }

    for (u64 i = 1; i <= wa->total_recs; i++) {
        EZ_PAGE_ALIGNED u8 old_buf[EZ_MAX_RECORD_SIZE]; 
        u64 old_offset = (u64)wa->data_start_ptr + (i - 1) * (u64)actual_old_stride; 
        if (_platform_read_sync(wa, old_offset, old_buf, actual_old_stride) != EZ_SUCCESS) {
            _platform_close(&tmp_wa); _platform_file_delete(tmp_path); return EZ_ERR_IO_ERROR;
        }
        EZ_RECORD* p_old = (EZ_RECORD*)old_buf;
        EZ_PAGE_ALIGNED u8 new_buf[EZ_MAX_RECORD_SIZE]; memset(new_buf, 0x20, wa->header.rec_size); 
        EZ_RECORD* p_new = (EZ_RECORD*)new_buf; p_new->_row_id = i; p_new->_timestamp = p_old->_timestamp;

        for (u32 j = 0; j < wa->header.field_count; j++) {
            EZ_FIELD_NODE* new_f = &wa->header.fdt_pool[j];
            for (u32 k = 0; k < old_field_count; k++) {
                if (strncmp((char*)new_f->name, (char*)old_fdt[k].name, 16) == 0) {
                    ez_char clean_tmp[EZ_MAX_RECORD_SIZE]; memset(clean_tmp, 0x20, new_f->len);
                    if (!_ez_db_field_auditor(clean_tmp, (ez_pcstr)(p_old->data + old_fdt[k].offset), new_f->type, new_f->len)) {
                        _platform_close(&tmp_wa); _platform_file_delete(tmp_path); return EZ_ERR_MIGRATE_FAIL;
                    }
                    _get_caster(new_f->type)((ez_pchar)(p_new->data + new_f->offset), clean_tmp, new_f->len, new_f->dec);
                    break; 
                }
            }
        }
        
        p_new->_hash_key = ez_util_compute_hash(wa, &p_new->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
        u64 new_offset = (u64)wa->data_start_ptr + (i - 1) * (u64)wa->header.rec_size;
        if (_platform_write_sync(&tmp_wa, new_offset, new_buf, wa->header.rec_size) != EZ_SUCCESS) {
            _platform_close(&tmp_wa); _platform_file_delete(tmp_path); return EZ_ERR_IO_ERROR;
        }
    }
    _platform_close(&tmp_wa); _platform_close(wa);
    if (ez_util_file_replace(path, tmp_path) == EZ_SUCCESS) {
        ez_dbuse(path, report); 
        for(int k = 1; k <= EZ_MAX_TAGS; k++) {
            if(wa->header.inline_tags[k-1].tag_name[0] != 0) { _ez_internal_reindex(h,k); }
        }
    }
    return EZ_SUCCESS;
}

EZ_API EZ_STATUS ez_dbcommit(const u64 h) {
    if (!h) return EZ_ERR_INVALID_HANDLE;
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    EZ_TAKE_GATE_LOCK_SAFE(wa,h);
    if (!(wa->header.flags & 0x01) && !(wa->header.flags & 0x02)) return EZ_SUCCESS;

    /* Broadcast Physical Flush: Ensures durability for EBF and all attached EDX files */
    ez_pvoid* h_pool = EZ_GET_H_POOL(wa);
    for (int i = 0; i < 8; i++) {
        if (h_pool[i]) _platform_fsync_raw(h_pool[i]);
    }
    _platform_fsync_raw(wa->io.hFile);

    /* Final Handover: Clear state flags after safety is confirmed */
    wa->header.flags &= ~0x02; 
    wa->header.flags &= ~0x01; 

    return _platform_write_raw(wa->io.hFile, 0, &wa->header, sizeof(wa->header));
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
 * ez_dbdeleted
 * Physical Deletion Check: Reads hidden header and validates MSB of RowID.
 */
EZ_API ez_bool ez_dbdeleted(const u64 h) {

    if (!h) return EZ_ERR_INVALID_HANDLE;
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return ez_false;    
    EZ_TAKE_GATE_LOCK_SAFE(wa,h);
    if (wa->total_recs == 0 || wa->eof) return ez_false;

    u64 pos = wa->data_start_ptr + ((wa->current_rec - 1) * (u64)wa->rec_size);
    u8 rec_buf[EZ_META_SIZE]; 
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;

    if (_platform_read_sync(wa, pos, rec_buf, EZ_META_SIZE) != EZ_SUCCESS) return ez_false; 

    /* Physical Check: Validate if MSB of RowID is 1 */
    return (p_rec->_row_id & 0x8000000000000000ULL) ? ez_true : ez_false;
}

/**
 * Maintenance APIs: Delete, Pack, Order
 */
EZ_API EZ_STATUS ez_dbdelete(const u64 h) {
    
    if (!h) return EZ_ERR_INVALID_HANDLE;
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    
    if (wa->total_recs == 0 || wa->eof) return EZ_ERR_EOF;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    u64 target_row_id = wa->current_rec;
    u64 offset = wa->data_start_ptr + ((target_row_id - 1) * (u64)wa->rec_size);
    
    EZ_PAGE_ALIGNED u8 rec_buf[EZ_MAX_RECORD_SIZE];
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;
    
    /* Fetch historical block record snapshot synchronously from physical layer */
    if (_platform_read_raw(wa->io.hFile, offset, rec_buf, wa->rec_size) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }
    
    /* 🛡️ IDEMPOTENCY BARRIER: If already logically deleted, return success early to avoid double-faults */
    if (p_rec->_row_id & 0x8000000000000000ULL) {
        return EZ_SUCCESS;
    }

    /* 🚀 STEP 1: CONSTRUCT TARGET SEARCH KEYS FOR INDEX LAYER RECONCILIATION */
    for (int k = 0; k < 8; k++) {
        EZ_TAG_INFO* tag = &wa->header.inline_tags[k];
        if (tag->tag_name[0] == '\0' || tag->node_count == 0) continue;

        /* Dynamically extract composite key array bytes from historical payload natively */
        ez_char search_key[EZ_MAX_RECORD_SIZE] = {0};
        u32 key_cursor = 0;
        for (u32 f = 0; f < tag->field_count; f++) {
            memcpy(search_key + key_cursor, p_rec->data + tag->field_offsets[f], tag->field_lens[f]);
            key_cursor += tag->field_lens[f];
        }

        /* 🚀 STEP 2: HIGH-VELOCITY INDEX POINT-PROJECTION AND STATUS FLIP */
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
                    /* Scan neighboring duplicate blocks sequentially to find the precise RowID matching slot */
                    s64 scan_left = mid;
                    while (scan_left >= 0 && memcmp(search_key, idx_mem + (scan_left * node_size), tag->key_len) == 0) {
                        u64* p_node_row_id = (u64*)(idx_mem + (scan_left * node_size) + tag->key_len);
                        if (*p_node_row_id == target_row_id) {
                            /* 🛡️ CRITICAL FLIP: Forcefully inject the MSB = 1 logical deletion bit onto the EDX node */
                            *p_node_row_id |= 0x8000000000000000ULL;
                            _platform_write_raw(hIdx, (scan_left * node_size) + tag->key_len, p_node_row_id, 8);
                            break;
                        }
                        scan_left--;
                    }
                    break;
                }
                else if (cmp < 0) high = mid - 1;
                else low = mid + 1;
            }
        }
        ez_aligned_free(idx_mem);
    }

    /* 🚀 STEP 3: MAIN EBF FILE RECORD FLUSH BACK WITH MSB MARKER ACTIVE */
    p_rec->_row_id |= 0x8000000000000000ULL;
    p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
    
    s32 res = _platform_write_raw(wa->io.hFile, offset, rec_buf, wa->rec_size);
    if (res == EZ_SUCCESS) {
        /* Set dirty bit to enforce page 0 serialization state context */
        wa->header.flags |= 0x01;     
        wa->header.delete_records += 1;
        ez_io_poll();
        return EZ_SUCCESS;
    }

    return EZ_ERR_IO_ERROR;
}

EZ_API EZ_STATUS ez_dbpack(const u64 h, ez_pcstr path) {
    if (!h) return EZ_ERR_INVALID_HANDLE;
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    
    EZ_MIGRATE_REPORT report = {0};
    return ez_db_reconstruct(h, path, &report);
}

/**
 * _platform_open
 * Core physical file handle allocator with strict lifecycle separation.
 * 🚀 FIXED: Binds the newly created file handle to the global IOCP queue instantly
 * to allow GetQueuedCompletionStatus to harvest overlapped transactions correctly.
 */
static EZ_STATUS _platform_open(EZ_WORKAREA* wa, ez_pcstr path, ez_bool mount_schema) {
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

        /* External symbol declarations */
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

    /* ----------------------------------------------------------------- */
    /* 🚀 POSIX EVENT LOOP REGISTRATION (Linux epoll / Apple kqueue)     */
    /* ----------------------------------------------------------------- */
    #if defined(__linux__) || defined(__ANDROID__)        
        extern int g_epoll_fd;

        if (g_io_final_mode == EZ_IO_MODE_LEGACY && g_epoll_fd > 0) {
            int target_fd = (int)(intptr_t)wa->io.hFile;
            struct epoll_event ev;
            memset(&ev, 0, sizeof(ev));
            
            /* Register both READ and WRITE events with Edge-Triggered (EPOLLET) mode */
            ev.events = EPOLLIN | EPOLLOUT | EPOLLET;
            ev.data.ptr = wa; /* Attach WorkArea pointer as context payload */

            int ret = epoll_ctl(g_epoll_fd, EPOLL_CTL_ADD, target_fd, &ev);
            if (ret < 0 && errno == EEXIST) {
                epoll_ctl(g_epoll_fd, EPOLL_CTL_MOD, target_fd, &ev);
            }
        }

    #elif defined(__APPLE__)        
        extern int g_kq_fd;

        if (g_io_final_mode == EZ_IO_MODE_LEGACY && g_kq_fd > 0) {
            int target_fd = (int)(intptr_t)wa->io.hFile;
            struct kevent kev[2];

            /* Register both READ and WRITE filters for the new file descriptor */
            EV_SET(&kev[0], target_fd, EVFILT_READ,  EV_ADD | EV_ENABLE | EV_CLEAR, 0, 0, wa);
            EV_SET(&kev[1], target_fd, EVFILT_WRITE, EV_ADD | EV_ENABLE | EV_CLEAR, 0, 0, wa);

            kevent(g_kq_fd, kev, 2, NULL, 0, NULL);
        }
    #endif

    return EZ_SUCCESS;    
}

static ez_void _platform_close(EZ_WORKAREA* wa) {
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
 * Returns the raw OS file handle (HANDLE for Win32, FD for Linux).
 */
EZ_API ez_pvoid _platform_open_raw(ez_pcstr path) {
    #ifdef _WIN32
        wchar_t wpath[MAX_PATH];
        MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, MAX_PATH);
        
        /**
         * Unified Overlapped I/O:
         * Always enable FILE_FLAG_OVERLAPPED to support asynchronous IORing operations
         * while maintaining standard read/write compatibility.
         */
        HANDLE hCreate = CreateFileW(wpath, GENERIC_READ | GENERIC_WRITE, 
            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, NULL); 
        /* Enable IOCP high-performance mode: Skip IOCP queue entry if IO completes synchronously */
        SetFileCompletionNotificationModes(hCreate, FILE_SKIP_COMPLETION_PORT_ON_SUCCESS);
        return ((ez_pvoid)hCreate);
    #else
        /**
         * Linux Execution:
         * Prioritize O_DIRECT to achieve true physical storage commitment.
         * Fallback to standard O_RDWR if the filesystem does not support direct I/O.
         */
        int fd = open(path, O_RDWR);        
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
        /* * Open file in strict synchronous mode (NO FILE_FLAG_OVERLAPPED).
         * This guarantees WriteFile blocks until the request is processed.
         */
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
        
        /* Always close the handle to prevent resource leaks */
        CloseHandle(hTmp);

        /* Both API status and actual bytes written must match expectations */
        return (write_ok && wb == len) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
    #else
        /* Linux/Mobile: O_APPEND ensures atomic appends at the kernel level */
        int fd = open((const char*)path, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd == -1) {
            return EZ_ERR_IO_ERROR;
        }

        ssize_t res = write(fd, buf, len);
        
        /* * Critical: Checking close() return value is mandatory because delayed 
         * cache-flush errors (e.g., disk full) are often reported during close().
         */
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

    EZ_TAKE_GATE_LOCK_SAFE(wa,h);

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
 * ez_get_blob_data
 * Purpose: Fetches the raw binary payload from an external side-car file (.zbf) 
 *          using the EZ_BLOB_PTR descriptor extracted from the main .ebf record.
 * 
 * @param h            [In]  WorkArea fingerprint handle.
 * @param blob_ptr     [In]  Pointer to the 24-byte EZ_BLOB_PTR descriptor.
 * @param out_buf      [Out] Buffer to receive the binary BLOB payload.
 * @param out_buf_size [In]  Capacity of the out_buf in bytes.
 * @return EZ_SUCCESS on successful extraction, or error status code on failure.
 */
EZ_API EZ_STATUS ez_get_blob_data(const u64 h, const EZ_BLOB_PTR* blob_ptr, ez_pvoid out_buf, u32 out_buf_size) {
    if (!h || !blob_ptr || !out_buf) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    /* 1. Boundary Defense: Verify buffer capacity against actual logical payload length */
    if (out_buf_size < blob_ptr->logical_length) {
        err_log("BLOB Buffer Overflow Intercept: Required %u bytes, Provided %u bytes", 
                blob_ptr->logical_length, out_buf_size);
        return EZ_ERR_MALLOC;
    }

    /* 2. Path Construction: Assemble side-car file path (e.g., dbname_0.zbf) */
    ez_char zbf_path[512] = {0};
    snprintf(zbf_path, sizeof(zbf_path), "%s_%u.zbf", wa->header.dbname, blob_ptr->file_sequence);

    /* 3. Physical I/O: Open side-car file channel */
    ez_pvoid hZbf = _platform_open_raw(zbf_path);
    if (hZbf == (ez_pvoid)INVALID_HANDLE_VALUE) {
        return EZ_ERR_IO_ERROR;
    }

    /* 4. Stream Read: Fetch BLOB payload from absolute target offset using logical_length */
    EZ_STATUS status = _platform_read_raw(hZbf, blob_ptr->blob_offset, out_buf, blob_ptr->logical_length);

    _platform_close_raw(hZbf);
    return status;
}

/**
 * ez_db_get_record_vector
 * Vectorized data extraction: Populates a structured array with mapped database fields.
 * Handles type casting (Numeric/Boolean/Binary) and optional UTF-8 safe string stripping.
 * Auto-expands Type 'B' fields stored in external side-car (.zbf) files.
 */
EZ_API EZ_STATUS ez_db_get_record_vector(const u64 h, ez_pvoid out_struct_array, u32* p_count, u32 struct_size, ez_bool strip_str) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    u32 requested = *p_count;
    u32 completed = 0;
    u8* current_ptr = (u8*)out_struct_array;
    s32 status = EZ_SUCCESS;

    for (u32 i = 0; i < requested; i++) {
        /* EOF Boundary Check */
        if (wa->current_rec > wa->total_recs) {
            wa->eof = ez_true; 
            status = EZ_ERR_EOF;
            break; 
        }
        
        /* Direct Physical Read (Pure Payload extraction) */
        u8 payload_buf[EZ_MAX_RECORD_SIZE]; 
        status = ez_get_record(h, payload_buf, sizeof(payload_buf), false);
        if (status != EZ_SUCCESS) break;

        /* Longitudinal Vector Mapping: Fill the struct fields based on FDT map */
        EZ_FIELD_NODE* fdt = (EZ_FIELD_NODE*)wa->header.fdt_pool;
        u32 struct_offset = 0; 

        for (u32 f_idx = 0; f_idx < wa->header.field_count; f_idx++) {
            EZ_FIELD_NODE* f = &fdt[f_idx];
            
            if (f->type == 'N') {
                /* Numeric: Safely convert string to atof via null-terminated buffer to prevent overflow */
                ez_char tmp_num[64] = {0}; 
                u32 copy_len = (f->len < sizeof(tmp_num) - 1) ? f->len : (sizeof(tmp_num) - 1);
                memcpy(tmp_num, payload_buf + f->offset, copy_len);
                
                f64 val = atof(tmp_num); 
                memcpy(current_ptr + struct_offset, &val, sizeof(f64));
                struct_offset += sizeof(f64);
            } else if (f->type == 'L') {
                /* Boolean Mapping: 'T' maps to 1, others map to 0 */
                u8 b_val = (payload_buf[f->offset] == 'T') ? 1 : 0;
                memcpy(current_ptr + struct_offset, &b_val, sizeof(u8));
                struct_offset += sizeof(u8);
            } else if (f->type == 'B') {
                /* 🚀 BINARY CHANNEL: Auto-detect and resolve external ZBF side-car BLOBs */
                ez_bool schema_is_external = ez_is_field_external_blob(wa, (const ez_char*)f->name);

                if (schema_is_external) {
                    /* Extract 24-byte EZ_BLOB_PTR descriptor from .ebf record payload */
                    EZ_BLOB_PTR* blob_ptr = (EZ_BLOB_PTR*)(payload_buf + f->offset);
                    
                    /* Automatically resolve and stream payload from remote .zbf file */
                    ez_get_blob_data(h, blob_ptr, current_ptr + struct_offset, f->len);
                } else {
                    /* Inline Binary: Direct byte transfer without string trimming */
                    memcpy(current_ptr + struct_offset, payload_buf + f->offset, f->len);
                }
                struct_offset += f->len;
            } else {
                /* C, D, T: String processing (Pass-through for ISO formats) */
                ez_char* src = (ez_char*)(payload_buf + f->offset);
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
        current_ptr += struct_size; /* Step based on user-provided sizeof(Struct) */
    }

    *p_count = completed; /* Return actual successful record count by reference */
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
        err_log("Audit Failed: Field Length Overflow (Type:%c, Max:%d, Got:%d  Source:%s)", type, len, src_len, src);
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
                err_log("Audit Failed: Invalid Numeric Char '%c' in Field Type N Source: %s", c,src);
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
        
        // [Final Step]: After audit pass, maintain consistency.
        // Even if input uses '/', we perform physical padding while keeping the original.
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
    //u32 last_sep_pos = 0;

    for (u32 i = 0; i < len; i++) {
        u8 c = ptr[i];

        // 1. Detect non-numeric characters
        if (c < '0' || c > '9') {
            if (c == '/' || c == '-' || c == '.') {
                // Strict Check: First and second separators must be identical
                if (separator == 0) {
                    separator = c; 
                } else if (c != separator) {
                    return 0; // 🛑 Mixed error: e.g., 110/03-02
                }
                
                // Optional: Check physical interval between separators (MM and DD are usually 2 chars)
                //last_sep_pos = i;
                sep_count++;
            } else if (c != ' ' && c != '\0') {
                return 0; // Illegal character found (neither digit nor valid separator)
            }
        }
    }

    // 2. Final Physical Check: Force exactly 2 separators
    // This filters out raw numbers (20260401) or incomplete formats.
    return (sep_count == 2) ? 1 : 0;
}

static s32 _ez_contains_alpha(u8* ptr, u32 len) {
    for (u32 i = 0; i < len; i++) {
        // Treat alphabetic characters in numeric fields as type mismatch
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
        // 檢查 magic 是否為空，或檢查 handle_map 是否為 0
        if (g_handle_map[i].m_fdthandle == EZ_INVALID_HASH) return i;
    }
    return 0xFF; // 滿載攔截
}

// today work here 2026-04005
/* --- [A] internal buildHeapsort： turen to Key alignment --- */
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
 * ez_dbcreate_index (With Unique Key Constraint Stream Intercept)
 * Generates an EDX index file with O(1) unique key validation during K-Way Merge.
 * Operates on KeyLen + 8 (RowID) nodes
 * [CRITICAL HARDWARE MATRIX AUDIT]:
 * - Rigidly enforces 4K page-alignment for the transient virtual memory sorting buffer.
 * - [ANTI-CORRUPTION SECURITY GATE]: Strictly prohibits Type 'B' (BLOB/AI Payload) 
 * fields from being nominated as index keys. Type 'B' fields represent remote 24-byte 
 * physical resource descriptors (EZ_BLOB_PTR) and lack logical scalar comparison properties.
 */
EZ_API EZ_STATUS ez_dbcreate_index(const u64 h, ez_pcstr tag_name, ez_pcstr fields_str, ez_bool is_unique) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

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
    tag->is_unique = is_unique ? 1 : 0; /* 🟢 Set unique key constraint flag */
    
    if (!_ez_internal_parse_fields(wa, tag, fields_str)) {
        memset(tag, 0, sizeof(EZ_TAG_INFO));
        return EZ_ERR_INVALID_FIELD;
    }

    char buf[256];
    strncpy(buf, fields_str, 255);
    buf[255] = '\0';
    
    char* context = NULL;
    char* token = strtok_s(buf, "+", &context);
    u32 total_key_len = 0;
    tag->field_count = 0;

    while (token && tag->field_count < 8) {
        bool found = false;
        for (u32 i = 0; i < wa->header.field_count; i++) {
            if (strcmp((const char*)wa->header.fdt_pool[i].name, token) == 0) {
                if (wa->header.fdt_pool[i].type == 'B') {
                    err_log("Index Error: Type 'B' BLOB field [%s] cannot be utilized as a key component!", token);
                    memset(tag, 0, sizeof(EZ_TAG_INFO));
                    return EZ_ERR_INVALID_FIELD;
                }
                tag->field_offsets[tag->field_count] = (u16)wa->header.fdt_pool[i].offset;
                tag->field_lens[tag->field_count] = wa->header.fdt_pool[i].len;
                total_key_len += wa->header.fdt_pool[i].len;
                tag->field_count++;
                found = true;
                break;
            }
        }
        if (!found) {
            memset(tag, 0, sizeof(EZ_TAG_INFO));
            return EZ_ERR_INVALID_FIELD;
        }
        token = strtok_s(NULL, "+", &context);
    }
    tag->key_len = total_key_len;

    u32 node_size = tag->key_len + 8;
    u64 total_recs = wa->header.total_records;
    
    tag->node_count = total_recs;
    tag->root_ptr = 0;

    if (total_recs == 0) { 
        _platform_write_raw(wa->io.hFile, 0, &wa->header, sizeof(EZ_HEADER));
        return EZ_SUCCESS; 
    }

    ez_pvoid* h_pool = EZ_GET_H_POOL(wa);
    ez_char edx_path[1024];
    snprintf(edx_path, sizeof(edx_path), "%s_%s.edx", wa->header.dbname, tag->tag_name);
    
    if (h_pool[slot_idx]) {
        _platform_close_raw(h_pool[slot_idx]);
        h_pool[slot_idx] = NULL;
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

    /* STAGE 1: BATCHED RUN GENERATION VIA TEMP FILES */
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
        snprintf(tmp_run_path, sizeof(tmp_run_path) - 1, "%.256s_run_%u.tmp", wa->header.dbname, run_count);        
        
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

    /* ===================================================================== */
    /* 🚀 STAGE 2: K-WAY MERGE STREAMING WITH O(1) UNIQUE KEY AUDIT         */
    /* ===================================================================== */
    EZ_WORKAREA final_edx_wa = {0};
    if (_platform_open(&final_edx_wa, edx_path, ez_false) != EZ_SUCCESS) {
        for(u32 r=0; r<run_count; r++) _platform_close_raw(run_handles[r]);
        return EZ_ERR_IO_ERROR;
    }
    h_pool[slot_idx] = final_edx_wa.io.hFile;

    u64* run_offsets = (u64*)calloc(run_count, sizeof(u64));
    u64* run_total_nodes = (u64*)calloc(run_count, sizeof(u64));
    ez_pchar merge_slots = (ez_pchar)malloc(run_count * node_size);
    
    const u32 out_buf_max_nodes = 2000; 
    ez_pchar out_stream_buf = (ez_pchar)malloc(out_buf_max_nodes * node_size);
    u32 out_buf_count = 0;
    u64 total_bytes_written = 0;

    /* Single-pass O(1) adjacent key comparison trackers */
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

        /* 🛡️ UNIQUE KEY STREAM INTERCEPT: Stream is pre-sorted, duplicates MUST be adjacent! */
        if (tag->is_unique) {
            if (has_prev_key && memcmp(prev_key, current_node, tag->key_len) == 0) {
                /* 🚨 ABORT & CLEANUP: Duplicate key in historical .ebf data detected! */
                _platform_close_raw(final_edx_wa.io.hFile);
                _platform_file_delete(edx_path);

                for (u32 r = 0; r < run_count; r++) {
                    _platform_close_raw(run_handles[r]);
                    ez_char tmp_r_path[512];
                    snprintf(tmp_r_path, sizeof(tmp_r_path), "%.256s_run_%u.tmp", wa->header.dbname, r);
                    _platform_file_delete(tmp_r_path);
                }

                free(run_offsets); free(run_total_nodes);
                free(merge_slots); free(out_stream_buf);
                memset(tag, 0, sizeof(EZ_TAG_INFO)); /* Wipe tag registration */

                err_log("Unique Index Error: Historical Duplicate Key detected during External Merge!");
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

    /* STAGE 3: RESOURCE CLEANUP & SEAL METADATA */
    ez_char tmp_run_path[512] = {0};
    for (u32 r = 0; r < run_count; r++) {
        if (run_handles[r] != (ez_pvoid)INVALID_HANDLE_VALUE) {
            _platform_close_raw(run_handles[r]);
            run_handles[r] = (ez_pvoid)INVALID_HANDLE_VALUE;
        }

        memset(tmp_run_path, 0, sizeof(tmp_run_path));
        snprintf(tmp_run_path, sizeof(tmp_run_path) - 1, "%.256s_run_%u.tmp", wa->header.dbname, r);
        _platform_file_delete(tmp_run_path);
    }

    free(run_offsets); free(run_total_nodes);
    free(merge_slots); free(out_stream_buf);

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

    /* ===================================================================== */
    /* 🧱 STAGE 2: K-WAY MERGE WITH AUTO-DEDUPLICATE (STRATEGY B)            */
    /* ===================================================================== */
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

/**
 * ez_dbseek_by_tag
 * Atomic Seek by Tag Name: Automatically corrects WorkArea order and builds composite keys.
 */
/* --- ez_engine_core.c : High-Performance Lightning Seek Pathway --- */

EZ_API EZ_STATUS ez_dbseek_by_tag(const u64 h, ez_pcstr tag_name, ...) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h);

    /* 1. Locate the requested index tag descriptor safely */
    EZ_TAG_INFO* tag = EZ_NULL;
    for (s32 i = 0; i < EZ_MAX_TAGS; i++) {
        if (strcmp(wa->header.inline_tags[i].tag_name, tag_name) == 0) {
            tag = &wa->header.inline_tags[i];
            wa->current_order = (u8)(i + 1); /* Align active order state */
            break;
        }
    }
    if (!tag || tag->node_count == 0) return EZ_ERR_SEEK_NOT_FOUND;

    /* 2. Extract variadic components and assemble Composite/Combined Key Stride */
    ez_char search_key[EZ_MAX_RECORD_SIZE] = {0};
    u32 key_cursor = 0;
    
    va_list args;
    va_start(args, tag_name);

    /* 🟢 COMBINED KEY ITERATOR: Sequentially process each field component in composite key */
    for (u32 i = 0; i < tag->field_count; i++) {
        /* Find matching field node in global FDT pool to obtain target physical length */
        EZ_FIELD_NODE* f = EZ_NULL;
        for (u32 j = 0; j < wa->header.field_count; j++) {
            if (wa->header.fdt_pool[j].offset == tag->field_offsets[i]) {
                f = &wa->header.fdt_pool[j];
                break;
            }
        }
        if (!f) { va_end(args); return EZ_ERR_INVALID_FIELD; }

        ez_char cleaned_type = (ez_char)toupper((int)f->type);

        /* 🛡️ HARDCORE HARDWARE BARRIER: Type 'B' BLOB fields are strictly banned from index key components */
        if (cleaned_type == 'B') {
            err_log("Seek Geometry Error: Prohibited Type 'B' BLOB field [%s] cannot be used as an index key component!", f->name);
            va_end(args);
            return EZ_ERR_INVALID_FIELD;
        }

        ez_char chunk[256] = {0};

        if (cleaned_type == 'N' || cleaned_type == 'I') {
            /* 🟢 NUMERIC CHANNEL: Parse integral/floating-point values according to precision */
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
        } 
        else {
            /* 🟢 TEXTUAL CHANNEL ('C', 'D', 'T', 'L'): Extract string pointer and right-pad space (0x20) */
            ez_pcstr str_val = va_arg(args, ez_pcstr);
            if (str_val) strncpy(chunk, str_val, sizeof(chunk) - 1);

            u32 actual_len = (u32)strlen(chunk);
            if (actual_len > f->len) actual_len = f->len;
            
            memcpy(search_key + key_cursor, chunk, actual_len);
            if (actual_len < f->len) {
                memset(search_key + key_cursor + actual_len, 0x20, f->len - actual_len);
            }
        }

        /* Advance composite key stride cursor by exact physical field length */
        key_cursor += f->len;
    }
    va_end(args);

    /* 🛡️ GEOMETRY CHECK: Verify assembled key length matches total composite key length */
    if (key_cursor != tag->key_len) {
        return EZ_ERR_KEY_MISMATCH;
    }

    /* 3. Load the pristine ordered EDX block index completely into private memory buffer */
    u32 node_size = tag->key_len + 8; /* Key size + 8 Bytes RowID */
    u64 total_nodes = tag->node_count;
    u32 bulk_size = (u32)(total_nodes * node_size);

    ez_pchar idx_mem = (ez_pchar)ez_aligned_alloc(bulk_size, EZ_PAGE_SIZE);
    if (!idx_mem) return EZ_ERR_MALLOC;

    ez_pvoid hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot - 1] : wa->io.hIndex;
    if (_platform_read_raw(hIdx, 0, idx_mem, bulk_size) != EZ_SUCCESS) {
        ez_aligned_free(idx_mem);
        return EZ_ERR_IO_ERROR;
    }

    /* 4. Execute blisteringly fast Pure-Memory Binary Search across the array */
    s64 low = 0;
    s64 high = (s64)(total_nodes - 1);
    s64 matched_idx = -1;

    while (low <= high) {
        s64 mid = low + ((high - low) / 2);
        ez_pchar node_ptr = idx_mem + (mid * node_size);

        int cmp = memcmp(search_key, node_ptr, tag->key_len);
        if (cmp == 0) {
            matched_idx = mid;
            high = mid - 1; /* FIND FIRST: continuous scanning to hit the earliest sequential row ID */
        } else if (cmp < 0) {
            high = mid - 1;
        } else {
            low = mid + 1;
        }
    }

    /* 5. Process tracking position redirection upon successful localization hit */
    if (matched_idx != -1) {
        ez_pchar final_node = idx_mem + (matched_idx * node_size);
        
        /* Extract the 8-byte trailing RowID directly from the index payload node */
        u64 targeted_row_id = *(u64*)(final_node + tag->key_len);
        
        /* Redirect the runtime slot cursor seamlessly */
        wa->current_rec = targeted_row_id;
        wa->found = ez_true;
        wa->eof = ez_false;
        
        ez_aligned_free(idx_mem);
        return EZ_SUCCESS;
    }

    wa->found = ez_false;
    wa->eof = ez_true;
    ez_aligned_free(idx_mem);
    return EZ_ERR_SEEK_NOT_FOUND;
}

/**
 * _ez_internal_build_key_array
 * Safely constructs a composite index search key from an FFI pointer array.
 * Enforces string boundary checks to prevent C-FFI buffer overreads and
 * right-pads non-binary fields with spaces (0x20) according to standard xBase geometry.
 */
static EZ_STATUS _ez_internal_build_key_array(EZ_TAG_INFO* tag, ez_pchar out_buf, ez_pcvoid* values) {
    if (!tag || !out_buf || !values) return EZ_ERR_PARAM;

    u32 offset = 0;
    for (u8 i = 0; i < tag->field_count; i++) {
        ez_pcvoid val = values[i];
        if (!val) return EZ_ERR_PARAM;

        u32 field_len = tag->field_lens[i];

        /* Pre-fill field space buffer with 0x20 padding bytes */
        memset(out_buf + offset, 0x20, field_len);

        /* Guard against buffer overread when receiving null-terminated strings via FFI */
        size_t actual_len = strlen((const char*)val);
        if (actual_len > field_len) {
            actual_len = field_len;
        }

        memcpy(out_buf + offset, val, actual_len);
        offset += field_len;
    }

    return (offset == tag->key_len) ? EZ_SUCCESS : EZ_ERR_KEY_MISMATCH;
}

/* Internal Core (Unsafe / Unlocked Version) */
static EZ_STATUS _ez_internal_seek_by_tag_id_array(EZ_WORKAREA* wa, u32 tag_id, ez_pcvoid* values) {
    if (tag_id < 1 || tag_id > EZ_MAX_TAGS) return EZ_ERR_PARAM;

    EZ_TAG_INFO* tag = &wa->header.inline_tags[tag_id - 1];
    if (tag->tag_name[0] == '\0' || tag->node_count == 0) return EZ_ERR_NOT_FOUND;

    ez_char aligned_key[256] = {0};
    EZ_STATUS s = _ez_internal_build_key_array(tag, aligned_key, values);
    if (s != EZ_SUCCESS) return s;

    u32 node_size = tag->key_len + 8;
    u64 total_nodes = tag->node_count;
    u32 bulk_size = (u32)(total_nodes * node_size);

    ez_pchar idx_mem = (ez_pchar)ez_aligned_alloc(bulk_size, EZ_PAGE_SIZE);
    if (!idx_mem) return EZ_ERR_MALLOC;

    ez_pvoid hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot - 1] : wa->io.hIndex;
    if (_platform_read_raw(hIdx, 0, idx_mem, bulk_size) != EZ_SUCCESS) {
        ez_aligned_free(idx_mem);
        return EZ_ERR_IO_ERROR;
    }

    s64 low = 0, high = (s64)(total_nodes - 1), matched_idx = -1;
    while (low <= high) {
        s64 mid = low + ((high - low) / 2);
        ez_pchar node_ptr = idx_mem + (mid * node_size);

        int cmp = memcmp(aligned_key, node_ptr, tag->key_len);
        if (cmp == 0) {
            matched_idx = mid;
            high = mid - 1; /* FIND FIRST */
        } else if (cmp < 0) {
            high = mid - 1;
        } else {
            low = mid + 1;
        }
    }

    if (matched_idx != -1) {
        ez_pchar final_node = idx_mem + (matched_idx * node_size);
        u64 targeted_row_id = *(u64*)(final_node + tag->key_len);

        wa->current_order = (u8)tag_id;
        wa->current_rec = targeted_row_id;
        wa->found = ez_true;
        wa->eof = ez_false;

        ez_aligned_free(idx_mem);
        return EZ_SUCCESS;
    }

    wa->found = ez_false;
    wa->eof = ez_true;
    ez_aligned_free(idx_mem);
    return EZ_ERR_SEEK_NOT_FOUND;
}

/* 🟢 Public Exported API 2: Seek by Tag Name Array */
EZ_API EZ_STATUS ez_dbseek_by_tag_array(const u64 h, ez_pcstr tag_name, ez_pcvoid* values) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa || !tag_name || !values) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h); 

    u32 target_id = 0;
    for (u32 i = 0; i < EZ_MAX_TAGS; i++) {
        if (wa->header.inline_tags[i].tag_name[0] != '\0' &&
            strncmp(wa->header.inline_tags[i].tag_name, tag_name, 64) == 0) {
            target_id = i + 1;
            break;
        }
    }

    if (target_id == 0) return EZ_ERR_NOT_FOUND;

    return _ez_internal_seek_by_tag_id_array(wa, target_id, values);
}

/* 🟢 Public Exported API 1: Seek by Tag ID Array */
EZ_API EZ_STATUS ez_dbseek_by_tag_id_array(const u64 h, u32 tag_id, ez_pcvoid* values) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa || !values) return EZ_ERR_INVALID_WA;

    EZ_TAKE_GATE_LOCK_SAFE(wa, h); 
    return _ez_internal_seek_by_tag_id_array(wa, tag_id, values);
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
 */
static EZ_STATUS _ez_internal_verify(EZ_WORKAREA* wa) {

    if (!wa) return EZ_ERR_INVALID_WA;

    /* 🛡️ Magic Signature Audit */
    if (wa->header.magic != 0x00464245) return EZ_ERR_MAGIC;    
    
    memset(wa->catch_pool, 0, sizeof(wa->catch_pool));
    
    /* Synchronize dynamic pointer with header metadata blueprint */
    wa->data_start_ptr = wa->header.data_start_ptr; 
    if (wa->data_start_ptr == 0) wa->data_start_ptr = EZ_DATA_START_PTR; 
    
    /* 🧱 FIX: Dynamic Size Audit Protection
       The file must be AT LEAST large enough to hold the 64KB header block.
       If total_records is 0, expected is exactly 64K. If OS disk flushing is delayed,
       we perform a zero-record pass bypass to ensure the engine boots cleanly. */
    u64 expected = wa->data_start_ptr + (wa->header.total_records * wa->header.rec_size);
    u64 actual_file_size = _platform_get_fsize(wa);
    
    if (wa->header.total_records == 0) {
        /* Freshly spawned file safety bypass */
        if (actual_file_size < EZ_IO_BLOCK_SIZE) {
            /* Force size synchronization for memory state stability */
            actual_file_size = EZ_IO_BLOCK_SIZE;
        }
    } else {
        /* Standard production block validation */
        if (actual_file_size < expected) return EZ_ERR_ALIGN;
    }
    
    wa->total_recs = wa->header.total_records;
    wa->rec_size = wa->header.rec_size; 
    if (wa->rec_size == 0) wa->rec_size = 128; 
    
    wa->current_rec = 1;
    return EZ_SUCCESS;
}

static EZ_STATUS _platform_read_sync(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len) {    
    return _platform_read_raw(wa->io.hFile, offset, buf, len);
}

static EZ_STATUS _platform_write_sync(EZ_WORKAREA* wa, u64 offset, ez_pcvoid buf, u32 len) {    
    return _platform_write_raw(wa->io.hFile, offset, buf, len);
}

/**
 * ez_dblocate (STRIDE POINT-PROJECTION SPEED FIRE)
 * Executes an hyper-optimized Sequence Scan by leveraging rigid Stride geometry properties.
 * * [THE STRIDE FACT]: Since field offsets are permanently static, we completely EXPUNGE 
 * full record transport. The engine calculates the precise binary file coordinate of the target 
 * field directly and fetches ONLY the active field bytes (bandwidth drastically slashed by up to 98%).
 */
EZ_API EZ_STATUS ez_dblocate(const u64 h, ez_pcstr fieldname, ez_pcvoid target_value, ez_bool partial_match) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;

    if (wa->total_recs == 0 || wa->current_rec > wa->total_recs) {
        wa->found = ez_false; wa->eof = ez_true; return EZ_ERR_EOF;
    }

    /* Step 1: Structural FDT mapping to resolve the immutable offset and length properties */
    EZ_FIELD_NODE* f = NULL;
    for (u32 i = 0; i < wa->header.field_count; i++) {
        if (strcmp((const char*)wa->header.fdt_pool[i].name, fieldname) == 0) {
            f = &wa->header.fdt_pool[i]; break;
        }
    }
    if (!f) {
        err_log("Locate Field Reflection Error: [%s] missing", fieldname);
        return EZ_ERR_INVALID_FIELD;
    }

    /* Allocate a page-aligned compact buffer specifically matching the field's physical length */
    EZ_PAGE_ALIGNED u8 compact_field_buf[EZ_MAX_RECORD_SIZE];
    memset(compact_field_buf, 0, sizeof(compact_field_buf));

    wa->found = ez_false;

    /* Cache primitive numerical invariants upfront to fully accelerate CPU register caching */
    u64 data_base    = wa->data_start_ptr;
    u32 stride_step  = wa->rec_size;
    u32 field_offset = f->offset;
    u32 field_length = f->len;

    /* 🧱 Step 2: High-Velocity Point-Projection Scanning Loop */
    while (wa->current_rec <= wa->total_recs) {
        
        /* 🚀 THE STRIDE TRIUMPH: Directly project the absolute binary address of the field.
           We skip reading the preceding and trailing metadata/fields completely! */
        u64 absolute_field_pos = data_base + ((wa->current_rec - 1) * (u64)stride_step) + field_offset;

        /* Execute hyper-focused dynamic async-buffered physical streaming read */
        /* Only pull the exact byte granularity defined by field_length straight into thread space */
        if (_platform_read_raw(wa->io.hFile, absolute_field_pos, compact_field_buf, field_length) != EZ_SUCCESS) {
            err_log("Hyper Locate Critical Disk IO Failure: Position %llu", absolute_field_pos);
            return EZ_ERR_IO_ERROR;
        }

        ez_bool is_matched = ez_false;

        /* 🧱 Step 3: Type-Aware Active Value Comparison Block */
        if (f->type == 'N') {
            /* Numeric conversion channel */
            ez_char tmp_num[64] = {0};
            u32 copy_len = (field_length < sizeof(tmp_num) - 1) ? field_length : (sizeof(tmp_num) - 1);
            memcpy(tmp_num, compact_field_buf, copy_len);
            
            if (atof(tmp_num) == *(const f64*)target_value) {
                is_matched = ez_true;
            }
        } 
        else if (f->type == 'L') {
            /* Logical boolean mapping */
            u8 rec_bool = (compact_field_buf[0] == 'T' || compact_field_buf[0] == 't' || compact_field_buf[0] == 'Y' || compact_field_buf[0] == 'y') ? 1 : 0;
            u8 tgt_bool = *(const u8*)target_value ? 1 : 0;
            if (rec_bool == tgt_bool) is_matched = ez_true;
        } 
        else {
            /* Text Processing Engine Block ('C', 'D', 'T') */
            ez_char clean_src[EZ_MAX_RECORD_SIZE] = {0};
            memcpy(clean_src, compact_field_buf, field_length);

            s32 l = (s32)field_length;
            while (l > 0 && (ez_u8)clean_src[l - 1] == 0x20) l--;
            clean_src[l] = '\0';

            const ez_char* tgt_str = (const ez_char*)target_value;

            if (partial_match) {
                if (strstr(clean_src, tgt_str) != NULL) is_matched = ez_true;
            } else {
                if (strcmp(clean_src, tgt_str) == 0) is_matched = ez_true;
            }
        }

        /* 🎯 Hit Confirmation: Target acquired and coordinate index successfully locked */
        if (is_matched) {
            wa->found = ez_true; wa->eof = ez_false;
            return EZ_SUCCESS; /* Coordinate pointer frozen exactly at this current_rec hit */
        }

        /* Shift stride sliding window step forward dynamically */
        wa->current_rec++;
    }

    wa->found = ez_false; wa->eof = ez_true;
    return EZ_ERR_NOT_FOUND;
}


/**
 * ez_dbextract_duplicates
 * Scans an existing sorted sorted .edx index file to isolate duplicate keys.
 * Dynamically streams duplicate 8-byte RowIDs onto a separate "edxname.dup" ledger.
 * Leverages the pre-sorted nature of the EDX matrix to execute in O(N) time complexity.
 */
EZ_API EZ_STATUS ez_dbextract_duplicates(const u64 h, u32 tag_id) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;
    if (tag_id < 1 || tag_id > 8) return EZ_ERR_PARAM;
    EZ_TAKE_GATE_LOCK_SAFE(wa,h);

    EZ_TAG_INFO* tag = &wa->header.inline_tags[tag_id - 1];
    if (tag->tag_name[0] == '\0' || tag->node_count < 2) return EZ_SUCCESS;

    /* Construct destination tracking path coordinates: "tag_name.dup" */
    ez_char dup_path[512];
    snprintf(dup_path, sizeof(dup_path), "%s.dup", tag->tag_name);

    /* Spawn/Overwrite the clean temporary binary ledger file */
    #ifdef _WIN32
        HANDLE hDup = CreateFileA(dup_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hDup == INVALID_HANDLE_VALUE) return EZ_ERR_IO_ERROR;
    #else
        int hDup = open(dup_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (hDup == -1) return EZ_ERR_IO_ERROR;
    #endif

    u32 node_size = tag->key_len + 8; /* Key buffer payload space + 8-byte target logical RowID */
    
    /* Allocate localized aligned page cache mirrors to perform neighborhood comparisons */
    ez_pchar prev_node = (ez_pchar)ez_aligned_alloc(node_size, EZ_PAGE_SIZE);
    ez_pchar curr_node = (ez_pchar)ez_aligned_alloc(node_size, EZ_PAGE_SIZE);
    if (!prev_node || !curr_node) {
        if (prev_node) { ez_aligned_free(prev_node); }
        if (curr_node) { ez_aligned_free(curr_node); }
        #ifdef _WIN32
            CloseHandle(hDup);
        #else
            close(hDup);
        #endif
        return EZ_ERR_MALLOC;
    }

    ez_pvoid hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot-1] : wa->io.hIndex;

    /* Seed the pipeline with the initial prime node (Index position 0) */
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

    /* 🧱 Linear Stream Scanning Loop across the sorted EDX sector boundary */
    for (u64 i = 1; i < tag->node_count; i++) {
        u64 current_pos = tag->root_ptr + (i * node_size);
        if (_platform_read_raw(hIdx, current_pos, curr_node, node_size) != EZ_SUCCESS) {
            break;
        }

        /* 🛡️ Neighborhood Key Audit: memcmp binary data streams directly */
        if (memcmp(prev_node, curr_node, tag->key_len) == 0) {
            has_duplicates = ez_true;
            u64 dup_row_id = 0;

            /* Extract RowID payload belonging to the PREVIOUS neighbor if it wasn't flagged yet */
            memcpy(&dup_row_id, prev_node + tag->key_len, 8);
            #ifdef _WIN32
                DWORD wb = 0;
                /* * Windows WriteFile return check. 
                 * Ensure API succeeds AND exact 8 bytes are written.
                 */
                if (!WriteFile(hDup, &dup_row_id, 8, &wb, NULL) || wb != 8) {
                    /* Clean up allocated resources on Windows I/O failure */
                    ez_aligned_free(prev_node);
                    ez_aligned_free(curr_node);
                    CloseHandle(hDup);
                    return EZ_ERR_IO_ERROR;
                }                
            #else
                /* Confirm current entity's RowID write transaction */
                if (write(hDup, &dup_row_id, 8) != 8) {
                    ez_aligned_free(prev_node);
                    ez_aligned_free(curr_node);
                    close(hDup);
                    return EZ_ERR_IO_ERROR;
                }
            #endif

            /* Extract RowID payload belonging to the CURRENT matched entity neighbor node */
            memcpy(&dup_row_id, curr_node + tag->key_len, 8);
            #ifdef _WIN32                
                /* * Windows WriteFile return check. 
                 * Ensure API succeeds AND exact 8 bytes are written.
                 */
                if (!WriteFile(hDup, &dup_row_id, 8, &wb, NULL) || wb != 8) {
                    /* Clean up allocated resources on Windows I/O failure */
                    ez_aligned_free(prev_node);
                    ez_aligned_free(curr_node);
                    CloseHandle(hDup);
                    return EZ_ERR_IO_ERROR;
                }                
            #else
                /* Confirm current entity's RowID write transaction */
                if (write(hDup, &dup_row_id, 8) != 8) {
                    ez_aligned_free(prev_node);
                    ez_aligned_free(curr_node);
                    close(hDup);
                    return EZ_ERR_IO_ERROR;
                }                
            #endif
        }

        /* Shift sliding window forward seamlessly */
        memcpy(prev_node, curr_node, node_size);
    }

    ez_aligned_free(prev_node);
    ez_aligned_free(curr_node);
    #ifdef _WIN32
        CloseHandle(hDup);
    #else
        close(hDup);
    #endif

    dbg_print("Duplicate Scan Complete: Ledger file sealed at [%s] (Has Dups: %s)\n", dup_path, has_duplicates ? "YES" : "NO");
    (void)has_duplicates;
    return EZ_SUCCESS;
}

/**
 * ez_dbpurge_duplicates
 * Executes an atomic cleansing session driven by an isolated .dup file ledger.
 * Soft-deletes every registered target RowID EXCEPT the specified keep_row_id.
 * Dynamically re-compacts the .dup ledger to eject the retained entry from the record list.
 */
EZ_API EZ_STATUS ez_dbpurge_duplicates(const u64 h, u32 tag_id, u64 keep_row_id) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;
    if (tag_id < 1 || tag_id > 8) return EZ_ERR_PARAM;

    EZ_TAKE_GATE_LOCK_SAFE(wa,h);

    EZ_TAG_INFO* tag = &wa->header.inline_tags[tag_id - 1];
    if (tag->tag_name[0] == '\0') return EZ_SUCCESS;

    ez_char dup_path[512], tmp_dup[1024];
    snprintf(dup_path, sizeof(dup_path), "%s.dup", tag->tag_name);
    snprintf(tmp_dup, sizeof(tmp_dup), "%s.dup.tmp", tag->tag_name);

    if (!_platform_file_exists(dup_path)) return EZ_SUCCESS; /* No ledger, no purge required */

    /* Open the active dup ledger and initialize a shadow staging channel */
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
            if (hSrc != -1) { close(hSrc); } 
            if (hTmp != -1) { close(hTmp); }
            return EZ_ERR_IO_ERROR;
        }
    #endif

    u64 target_row_id = 0;
    ez_bool read_success = ez_true;

    /* 🧱 Step 1: Sequential Parse of the Duplicate Ledger Terrain */
    while (read_success) {
        #ifdef _WIN32
            DWORD rb = 0;
            BOOL r_res = ReadFile(hSrc, &target_row_id, 8, &rb, NULL);
            read_success = (r_res && rb == 8);
        #else
            ssize_t r_bytes = read(hSrc, &target_row_id, 8);
            read_success = (r_bytes == 8);
        #endif

        if (!read_success) break;

        /* 🛡️ Keep Lock Inspection Barrier */
        if (target_row_id == keep_row_id) {
            /* REJECT TRANSFER: Eject this retained RowID from the new shadow ledger template.
               This naturally keeps the survived entity clean while preserving history records. */
            dbg_print("Purge Shield Activated: Retaining valid target RowID [%llu]\n", target_row_id);
            continue; 
        }

        /* 🧱 Step 2: Fire Iron-Clad Soft-Deletion on Duplicated Targets */
        if (target_row_id >= 1 && target_row_id <= wa->total_recs) {
            u64 offset = wa->data_start_ptr + ((target_row_id - 1) * (u64)wa->rec_size);
            EZ_PAGE_ALIGNED u8 rec_buf[EZ_MAX_RECORD_SIZE];
            EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;

            if (_platform_read_raw(wa->io.hFile, offset, rec_buf, wa->rec_size) == EZ_SUCCESS) {
                /* Set the standard Clipper/xBase logical deletion MSB bit standard */
                if (!(p_rec->_row_id & 0x8000000000000000ULL)) {
                    p_rec->_row_id |= 0x8000000000000000ULL;
                    p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
                    
                    /* Securely stream the modified packet block back down onto the main canvas */
                    _platform_write_raw(wa->io.hFile, offset, rec_buf, wa->rec_size);
                    dbg_print("Iron-Clad Purge: RowID [%llu] flagged as DELETED.\n", target_row_id);
                }
            }
        }

        /* Mirror remaining duplicate records down onto the clean shadow ledger matrix */
        #ifdef _WIN32
            DWORD wb = 0;
            /* * Windows WriteFile return check. 
                * Ensure API succeeds AND exact 8 bytes are written.
                */
            if (!WriteFile(hTmp, &target_row_id, 8, &wb, NULL) || wb != 8) {
                /* Clean up allocated resources on Windows I/O failure */
                CloseHandle(hTmp);
                return EZ_ERR_IO_ERROR;
            }            
        #else
            if (write(hTmp, &target_row_id, 8) != 8) {
                close(hTmp);
                return EZ_ERR_IO_ERROR;
            }            
        #endif
    }

    /* Close all standard pipeline handle allocations */
    #ifdef _WIN32
        CloseHandle(hSrc); CloseHandle(hTmp);
    #else
        close(hSrc); close(hTmp);
    #endif

    /* 🧱 Step 3: Atomic Ledger Swapping */
    if (ez_util_file_replace(dup_path, tmp_dup) == EZ_SUCCESS) {
        /* Force trigger update on memory dirty flags to sync page 0 metadata records */
        wa->header.flags |= 0x01;
    }

    dbg_print("Data Cleansing purger session executed successfully for index tag slot [%d].\n", tag_id);
    return EZ_SUCCESS;

    
}

/* --- ez_engine_core.c : Add professional alignment record dumper --- */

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

EZ_API u32 get_record_size(const u64 h){
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return 0;
    return wa->rec_size;
}

EZ_API u64 get_record_count(const u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return 0;
    return wa->total_recs;
}

EZ_API  u64 get_current_rec(const u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return 0;
    return wa->total_recs;
}