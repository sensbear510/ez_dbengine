#ifndef _WIN32
    #ifndef _GNU_SOURCE
        /* 🌟 Must be the first line of the file to enable O_DIRECT and other GNU extensions */
        #define _GNU_SOURCE  
    #endif
    #include <pthread.h>
#endif

#define _CRT_SECURE_NO_WARNINGS
#define EZ_ENGINE_EXPORTS   
#define EZ_ENGINE_CORE_C    
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ez_engine.h"
#include "ez_debug.h"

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
extern s32 _ez_ioring_read(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len);
extern s32 _ez_uring_read(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len);
extern s32 _ez_event_read(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len);
extern u64 _ez_internal_compute_fdt_hash(EZ_WORKAREA* wa);
extern u64 _ez_internal_compute_fdt_hash_from_header(const EZ_HEADER* hdr);
extern void _ez_idx_bulk_insert(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcvoid buffer, u32 count);
extern EZ_STATUS io_safe_read(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size);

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
static s32 _platform_file_rename(ez_pcstr old_p, ez_pcstr new_p);

static s32 _platform_fsync_raw(ez_pvoid hFile);
static ez_bool _ez_db_field_auditor(ez_char* dest, const ez_char* src, u8 type, u8 len);
static s32 _ez_sys_field_audit(u8* field_ptr, EZ_FIELD_NODE* f);
static s32 _ez_is_valid_logical_char(u8 c);
static s32 _ez_is_valid_date_format(u8* ptr, u32 len);
static s32 _ez_contains_alpha(u8* ptr, u32 len);
EZ_API s32 _platform_read_raw(ez_pvoid hFile, u64 offset, ez_pvoid buf, u32 len);

/* --- [Global Data] --- */
EZ_WORKAREA g_workareas[MAX_WORKAREAS]; 
u32 g_current_area = 0;
FILE* g_debug_log_out = NULL;

/**
 * _ez_internal_build_key_va
 * Builds a physical composite key according to FDT definitions using va_list.
 * Ensures strict physical alignment for indexing operations.
 */
static EZ_STATUS _ez_internal_build_key_va(EZ_TAG_INFO* tag, ez_pchar out_buf, va_list args) {
    u32 offset = 0;
    for (u8 i = 0; i < tag->field_count; i++) {
        ez_pcvoid val = va_arg(args, ez_pcvoid);
        if (!val) return EZ_ERR_PARAM;
        
        /* Physical Alignment: Copying data based on field lengths defined in index */
        memcpy(out_buf + offset, val, tag->field_lens[i]);
        offset += tag->field_lens[i];
    }
    return (offset == tag->key_len) ? EZ_SUCCESS : EZ_ERR_KEY_MISMATCH;
}

/**
 * _ez_internal_parse_fields
 * Parses a field string (e.g., "FIELD1+FIELD2") and populates physical offsets in the Tag Info.
 */
static void _ez_internal_parse_fields(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcstr fields_str) {
    char buf[256];
    strncpy(buf, fields_str, 255);
    buf[255] = '\0';
    
    char* context = NULL;
    char* token = strtok_s(buf, "+", &context); /* Cross-platform safe strtok */
    
    u32 total_key_len = 0;
    tag->field_count = 0;

    while (token && tag->field_count < 8) {
        bool found = false;
        /* Search for field definition in wa->header.fdt_pool */
        for (u32 i = 0; i < wa->header.field_count; i++) {
            if (strcmp((const char*)wa->header.fdt_pool[i].name, token) == 0) {
                /* Record physical start and length within EZ_RECORD.data */
                tag->field_offsets[tag->field_count] = (u16)wa->header.fdt_pool[i].offset;
                tag->field_lens[tag->field_count] = wa->header.fdt_pool[i].len;
                
                total_key_len += wa->header.fdt_pool[i].len;
                tag->field_count++;
                found = true;
                break;
            }
        }
        token = strtok_s(NULL, "+", &context);
    }
    tag->key_len = total_key_len;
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

/**
 * _get_aligned_rec_size (V2: Physical Stride Evolution)
 * Logic:
 * 1. For records <= 4096: Aligns to the nearest power of 2 (64, 128, 256... 4096).
 * 2. For records > 4096: Aligns to the nearest multiple of 4096 (4K, 8K, 12K...).
 * * This ensures every record starts and ends on a physical memory boundary, 
 * optimizing the Jet-Stream I/O for SSD/UFS storage devices.
 */
static u32 _get_aligned_rec_size(u32 raw_data_len) {
    u32 req = raw_data_len + EZ_META_SIZE; /* Must include 24-byte Metadata */

    /* Case A: Under or equal to one physical page (4096 Bytes) */
    if (req <= 4096) {
        u32 stride = 64; 
        while (stride < req) {
            stride <<= 1; 
        }
        return stride;
    }

    /* Case B: Over one physical page - Apply Page Multiplication (4K Multiples) */
    /* Implementation: (req + 4095) / 4096 * 4096 */
    u32 page_count = (req + 4095) / 4096;
    u32 stride = page_count * 4096;

    /* Safety Intercept: Max record size defense (e.g., 64K or 1MB based on system needs) */
    if (stride > (1024 * 1024)) { 
        err_log("Physical Limit Exceeded: Record size %u is too large", stride);
        return 0; 
    }

    return stride;
}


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
 * _dispatch_io_read
 * Core I/O Dispatcher: Routes read requests to the optimal physical driver.
 * Implementation Details:
 * Mode 0: IORing (Win) / io_uring (Linux) - Ultra Jet Path
 * Mode 1: IOCP (Win) / epoll (Android/Linux) - High-speed Event Path
 * Mode 4: kqueue (Apple) / Event-driven Path
 * Default: Synchronous pread/ReadFile (Fallback)
 */
static s32 _dispatch_io_read(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len) {
    switch(wa->io.io_mode) {
        case 0: 
            return _ez_ioring_read(wa, offset, buf, len); 
        case 1: 
            /* 🚀 Critical Patch: Explicitly route to epoll/IOCP safe path */
            return io_safe_read(wa->io.hFile, offset, buf, len);
        case 2: 
            return _ez_uring_read(wa, offset, buf, len);  
        case 4: 
            return _ez_event_read(wa, offset, buf, len);  
        default: 
            /* Fallback to physical synchronous reading */
            return _platform_read_sync(wa, offset, buf, len);
    }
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
        if (io_safe_read(wa->io.hIndex, pos, cmp_buf, tag->key_len) != 0) break;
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

/* --- [Public API Implementation] --- */

/**
 * ez_dbcreate
 * Initializes a new EBF file with a 4K aligned header and serialized FDT.
 */
EZ_API EZ_STATUS ez_dbcreate(ez_pcstr path, EZ_FIELD_MAP* map) {
    EZ_HEADER head;
    memset(&head, 0, sizeof(EZ_HEADER));

    head.magic = 0x00464245;       
    head.data_start_ptr = EZ_DATA_START_PTR;    
    
    u32 total_data_len = 0;
    EZ_FIELD_NODE* fdt = (EZ_FIELD_NODE*)head.fdt_pool;
    u32 current_offset = 0;

    u32 f_idx = 0;
    for (f_idx = 0; f_idx < EZ_MAX_FDT_NODES && map[f_idx].name[0] != 0; f_idx++) {
        /* Gatekeeper: Combined Data + Header (24B) must not exceed 4K */
        if (current_offset + map[f_idx].len > 4072) {
            return EZ_ERR_ROW_OVERFLOW; 
        }        
        strncpy((ez_pchar)fdt[f_idx].name, map[f_idx].name, 16);
        fdt[f_idx].type = map[f_idx].type;
        fdt[f_idx].len  = map[f_idx].len;
        fdt[f_idx].dec  = map[f_idx].dec;
        fdt[f_idx].offset = (u16)current_offset;
        
        current_offset += map[f_idx].len;
        total_data_len += map[f_idx].len; 
    }
    head.field_count = f_idx;
    
    u32 optimal_size = _get_aligned_rec_size(total_data_len);
    if (optimal_size == 0) return EZ_ERR_ROW_OVERFLOW;     
    head.rec_size = (u16)optimal_size;               
    
    EZ_WORKAREA wa = {0};
    if (_platform_open(&wa, path, ez_false) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;
    s32 res = _platform_write_sync(&wa, 0, &head, EZ_HEADER_SIZE);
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
    EZ_HEADER tmp_hdr;
    u32 target_slot = 0xFF;

    /* Peek Header Fingerprint */
    if (_platform_open(&peek_wa, path, ez_true) != EZ_SUCCESS) return 0;
    _platform_read_sync(&peek_wa, 0, &tmp_hdr, sizeof(EZ_HEADER));
    _platform_close(&peek_wa); 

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
            g_current_area = i;
            final_h = h;
            break;
        }
    }
      
    if (final_h == 0) {
        /* Search for a free slot for new file handle */
        if (g_handle_map[g_current_area].m_fdthandle == 0) {
            target_slot = g_current_area; 
        } else {
            for (u32 i = 0; i < MAX_WORKAREAS; i++) {
                if (g_handle_map[i].m_fdthandle == 0) {
                    target_slot = i; 
                    break;
                }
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

        /* Load Main Header (EBF) */
        if (_platform_open(wa, path, ez_true) == 0) {
            if (_platform_read_sync(wa, 0, &wa->header, 4096) == 0) {
                
                /* 🔗 Automatic EDX Index Mounting */
                ez_pvoid* h_pool = EZ_GET_H_POOL(wa);
                memset(h_pool, 0, 64);
                for (int i = 0; i < 8; i++) {
                    if (wa->header.inline_tags[i].tag_name[0] != '\0') {
                        ez_char edx_path[512];
                        snprintf(edx_path, sizeof(edx_path), "%s_%s.edx", path, wa->header.inline_tags[i].tag_name);
                        if (_platform_file_exists(edx_path)) {
#ifdef _WIN32
                            wchar_t w_edx[512];
                            MultiByteToWideChar(CP_UTF8, 0, edx_path, -1, w_edx, 512);
                            h_pool[i] = (ez_pvoid)CreateFileW(w_edx, GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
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

                    g_current_area = target_slot;
                    final_h = h;

                    /* Re-indexing if dirty flags are set */
                    if (wa->header.flags & 0x02) {
                        for (int k = 1; k <= 8; k++) {
                            if (wa->header.inline_tags[k-1].tag_name[0] != '\0') {
                                wa->current_order = k; ez_dbreindex(h);
                            }
                        }
                        wa->header.flags &= ~0x02; ez_dbcommit(h);
                    }
                } else {
                    _platform_close(wa);
                    memset(wa, 0, sizeof(EZ_WORKAREA));
                }
            } else {
                _platform_close(wa);
            }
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
 * ez_dbclose
 * Decrements reference count and closes file handles if count reaches zero.
 */
EZ_API EZ_STATUS ez_dbclose(u64 h) {
    _ez_ensure_mgr_init();

#if defined(_WIN32)
    EnterCriticalSection(&g_mgr_cs);
#else
    pthread_mutex_lock(&g_mgr_mutex);
#endif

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
                /* [A] Close associated Index Files (EDX) */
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

                /* [B] Close Main Database File (EBF) */
                _platform_close(wa); 
                
                /* [C] Wipe Memory State */
                memset(wa, 0, sizeof(EZ_WORKAREA));
            }

            /* [D] Unregister from Handle Map to free the slot */
            g_handle_map[i].m_fdthandle = 0;
            g_handle_map[i].m_pwork     = NULL;

            closed_count++;
        }
    }
    g_current_area = 0;
    return closed_count; 
}

/**
 * ez_dbselect
 * Switches the active g_current_area using pointer arithmetic relative to the global array.
 */
EZ_API EZ_STATUS ez_dbselect(u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    g_current_area = (u32)(wa - g_workareas); 
    return EZ_SUCCESS;
}

/**
 * Navigation APIs: GoTop, GoBottom, Skip
 */
EZ_API EZ_STATUS ez_dbgotop(u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    wa->current_rec = 1;
    wa->bof = true; wa->eof = false;
    return EZ_SUCCESS;
}

EZ_API EZ_STATUS ez_dbgobottom(u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    wa->current_rec = wa->total_recs;
    wa->eof = (wa->total_recs == 0);
    return EZ_SUCCESS;
}

EZ_API EZ_STATUS ez_dbskip(u64 h, s32 n) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    s64 target = (s64)wa->current_rec + n;
    if (target < 1) { ez_dbgotop(h); return EZ_SUCCESS; }
    if (target > (s64)wa->total_recs) { ez_dbgobottom(h); wa->eof = true; return EZ_SUCCESS; }
    wa->current_rec = (u64)target;
    wa->eof = wa->bof = false;
    return EZ_SUCCESS;
}

/**
 * ez_dbseek
 * Executes a binary search on the current EDX index and positions the WorkArea on the matched RowID.
 * Respects logical deletion flags (MSB of RowID).
 */
EZ_API EZ_STATUS ez_dbseek(u64 h, ez_pcstr key) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    
    if (wa->header.magic != 0x00464245) return EZ_ERR_MAGIC;
    if (wa->current_order == 0 || wa->current_order > 8) return EZ_ERR_ORDER_NOT_SET;

    EZ_TAG_INFO* tag = &wa->header.inline_tags[wa->current_order - 1];
    if (tag->root_ptr == 0 && tag->node_count == 0) return EZ_ERR_NOT_FOUND;

    ez_char stack_buf[256]; 
    ez_char* cmp_ptr = stack_buf;
    if (tag->key_len > 256) {
        cmp_ptr = (ez_char*)malloc(tag->key_len);
        if (!cmp_ptr) return EZ_ERR_MALLOC;
    }

    /* 1. Perform binary search for the first matching node */
    s64 node_idx = _internal_find_first(wa, tag, key, cmp_ptr);

    if (node_idx != -1) {
        /* 2. Physical Alignment: Read 8-byte RowID from node tail */
        u64 target_row_id = 0;
        u32 node_size = tag->key_len + 8;
        u64 node_pos = tag->root_ptr + (node_idx * node_size) + tag->key_len;
        
        ez_pvoid hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot-1] : wa->io.hIndex;
        _platform_read_raw(hIdx, node_pos, &target_row_id, 8);

        /* 3. Logical Deletion Check: Intercept if MSB is set (0x8000...) */
        if (target_row_id & 0x8000000000000000ULL) {
            wa->found = ez_false;
            wa->eof = ez_true;
            if (tag->key_len > 256) free(cmp_ptr);
            return EZ_ERR_NOT_FOUND; 
        }

        wa->found = ez_true;
        wa->current_rec = target_row_id; 
        wa->eof = ez_false;
        if (tag->key_len > 256) free(cmp_ptr);
        return EZ_SUCCESS;
    }
    
    wa->found = ez_false;
    ez_dbgobottom(h); 
    wa->eof = ez_true;
    if (tag->key_len > 256) free(cmp_ptr);
    return EZ_ERR_NOT_FOUND;
}

/* --- [Status and State Accessors] --- */

EZ_API s64 ez_db_recno(u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return -1;
    return wa->current_rec; 
}

EZ_API s64 ez_db_lastrec(u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return -1;
    return wa->total_recs;
}

EZ_API ez_bool ez_db_eof(u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return ez_true;
    return wa->eof; 
}

EZ_API ez_bool ez_db_bof(u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return ez_true; 
    return wa->bof; 
}

EZ_API ez_bool ez_db_found(u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return ez_false; 
    return wa->found; 
}

EZ_API EZ_STATUS ez_dbgoto(u64 h, u64 recno) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return ez_false; 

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

EZ_API EZ_STATUS ez_db_recsiz(u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return 0; 
    return wa->rec_size; 
}

/**
 * ez_get_record
 * Secure physical record extraction with automated logical deletion scanning.
 * Implements digital fingerprinting (Hash Check) to ensure data integrity during transport.
 */
EZ_API EZ_STATUS ez_get_record(u64 h, ez_pvoid buffer, u32 buffer_size, ez_bool include_deleted) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;

    u32 payload_len = EZ_DATA_SIZE_BY(wa);
    u8 rec_buf[EZ_MAX_RECORD_SIZE]; 
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;

    /* Secure Scan: Loop until a valid record is found or EOF is reached */
    while (wa->current_rec <= wa->total_recs) {
        
        u64 offset = wa->data_start_ptr + ((wa->current_rec - 1) * (u64)wa->rec_size);

        if (_dispatch_io_read(wa, offset, rec_buf, wa->rec_size) != EZ_SUCCESS) {
            err_log("Disk IO Failure: Offset %llu, Length %u", offset, wa->rec_size);
            return EZ_ERR_IO_ERROR;
        }

        /* 🛡️ Logical Deletion Intercept */
        if (!include_deleted && (p_rec->_row_id & 0x8000000000000000ULL)) {
            wa->current_rec++; 
            continue; 
        }

        /* Boundary Defense */
        if (buffer_size < payload_len) {
            err_log("Buffer Overflow Intercept: Size %u < Payload %u (Rec: %llu)", 
                    buffer_size, payload_len, wa->current_rec);
            return EZ_ERR_MALLOC; 
        }

        /* Integrity Check: Compare fingerprint */
        u64 calc_hash = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
        if (calc_hash != p_rec->_hash_key) {
            err_log("Verification Failed! Index: %llu, Expected: %llx, Actual: %llx", 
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

/**
 * ez_dbappend
 * Atomic Record Append: Implements a 3-stage process (Audit, Assembly, Jet-Stream).
 * Ensures data integrity through shadow-flagging (0x02) to prevent corruption during power loss.
 */
EZ_API EZ_STATUS ez_dbappend(u64 h, ez_pcvoid data, u32 rec_count, ez_pstr delim) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    

    /**
     * 1. Physical Locking: 
     * Mark 0x02 (Index updating) and sync Page 0 before write to prevent corruption.
     */
    wa->header.flags |= (0x01 | 0x02); 
    _platform_write_raw(wa->io.hFile, 0, &wa->header, EZ_HEADER_SIZE);

    if (rec_count == 0 || data == NULL) return EZ_ERR_PARAM;

    /* --- Stage 1: Isolated Audit --- */
    u32 payload_size = EZ_DATA_SIZE_BY(wa); 
    u8* audit_pass_gate = (u8*)malloc(rec_count * payload_size);
    if (!audit_pass_gate) return EZ_ERR_MALLOC;

    ez_bool use_fixed_length = (delim == NULL || delim[0] == '\0');
    ez_pchar data_copy = NULL;
    ez_pchar token = NULL;
    ez_pchar saveptr = NULL;
    u64 data_cursor = 0;

    /* Create a copy of input data to prevent mutation of original string */
    if (!use_fixed_length) {
        data_copy = _strdup((ez_pcstr)data);
        if (!data_copy) { free(audit_pass_gate); return EZ_ERR_MALLOC; }
        token = strtok_s(data_copy, (ez_pcstr)delim, &saveptr);
    }

    for (u32 i = 0; i < rec_count; i++) {
        u8* current_payload = audit_pass_gate + (i * payload_size);
        for (u32 j = 0; j < wa->header.field_count; j++) {
            EZ_FIELD_NODE* f = &wa->header.fdt_pool[j];
            ez_char field_tmp[EZ_MAX_RECORD_SIZE] = {0};
            ez_pcstr current_token = NULL;

            if (use_fixed_length) {
                memcpy(field_tmp, (ez_pchar)data + data_cursor, f->len);
                data_cursor += f->len;
                current_token = field_tmp;
            } else {
                if (token == NULL) { /* Field mismatch intercept */
                    if (data_copy) { free(data_copy); } 
                    free(audit_pass_gate); 
                    return EZ_ERR_PARAM; 
                }
                current_token = token;
                token = strtok_s(NULL, (ez_pcstr)delim, &saveptr);
            }

            /* Gatekeeper Audit: Reject invalid data formats before writing to memory gate */
            if (!_ez_db_field_auditor((ez_char*)(current_payload + f->offset), current_token, f->type, f->len)) {
                if (data_copy) { free(data_copy); } 
                free(audit_pass_gate); 
                return EZ_ERR_PARAM; 
            }
        }
    }
    if (data_copy) free(data_copy);

    /* --- Stage 2: Physical Assembly --- */
    u32 stride = wa->rec_size;
    u8* stride_buf = (u8*)malloc(rec_count * stride);
    if (!stride_buf) { free(audit_pass_gate); return EZ_ERR_MALLOC; }

    for (u32 i = 0; i < rec_count; i++) {
        EZ_RECORD* p_rec = (EZ_RECORD*)(stride_buf + (i * stride));
        p_rec->_row_id = wa->total_recs + 1 + i;
        p_rec->_timestamp = (u64)time(NULL); 
        memcpy(p_rec->data, audit_pass_gate + (i * payload_size), payload_size);
        p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
    }

    /* --- Stage 3: Physical Jet-Stream (Write) --- */
    u64 start_offset = wa->data_start_ptr + (wa->total_recs * (u64)wa->rec_size);
    /* Bypasses C Runtime buffers to ensure direct physical storage */
    if (_platform_write_raw(wa->io.hFile, start_offset, stride_buf, rec_count * wa->rec_size) == EZ_SUCCESS) {
        for (int k = 0; k < 8; k++) {
            if (wa->header.inline_tags[k].tag_name[0] != '\0') {
                _ez_idx_bulk_insert(wa, &wa->header.inline_tags[k], stride_buf, rec_count);
            }
        }
        wa->total_recs += rec_count; 
        wa->header.total_records = wa->total_recs;
        
        free(audit_pass_gate); free(stride_buf);
        return ez_dbcommit(h); /* Clears 0x02 flag on successful transaction */
    }

    free(audit_pass_gate); free(stride_buf);
    return EZ_ERR_IO_ERROR;
}

EZ_API EZ_STATUS ez_dbinsert(u64 h, ez_pcvoid data, u32 rec_count, ez_pstr delim) {
    return ez_dbappend(h, data, rec_count, delim);
}

/**
 * ez_dbrowreplace
 * Atomic Row Update: Ensures complete row integrity using a staging area before physical flush.
 */
EZ_API EZ_STATUS ez_dbrowreplace(u64 h, ez_pcvoid data, ez_pcstr delim) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    

    if (wa->total_recs == 0 || wa->eof) return EZ_ERR_EOF;
    if (wa->current_rec < 1 || wa->current_rec > wa->total_recs) return EZ_ERR_EOF;

    /* Staging Area Assembly */
    u8 tmp_rec_buf[EZ_MAX_RECORD_SIZE];
    memset(tmp_rec_buf, 0x20, wa->rec_size); 
    EZ_RECORD* p_rec = (EZ_RECORD*)tmp_rec_buf;
    p_rec->_row_id = wa->current_rec; 
    p_rec->_timestamp = (u64)time(NULL);

    ez_bool use_fixed_length = (delim == NULL || delim[0] == '\0');
    ez_pchar data_copy = NULL, token = NULL, saveptr = NULL;
    u64 data_cursor = 0;

    if (!use_fixed_length) {
        data_copy = _strdup((ez_pcstr)data);
#if defined(_WIN32)
        token = strtok_s(data_copy, (ez_pcstr)delim, &saveptr);
#else
        token = strtok_r(data_copy, (ez_pcstr)delim, &saveptr);
#endif
    }

    /* Full row audit before any disk operation */
    for (u32 j = 0; j < wa->header.field_count; j++) {
        EZ_FIELD_NODE* f = &wa->header.fdt_pool[j];
        ez_char field_tmp[EZ_MAX_RECORD_SIZE] = {0};

        if (use_fixed_length) {
            memcpy(field_tmp, (u8*)data + data_cursor, f->len);
            data_cursor += f->len;
            token = field_tmp;
        }

        if (!_ez_db_field_auditor((ez_char*)(p_rec->data + f->offset), token, f->type, f->len)) {
            EZ_AUDIT_LOG(f, "RowReplace Audit Blocked %s", token);
            if (data_copy) { free(data_copy); }
            return EZ_ERR_PARAM;
        }

        if (!use_fixed_length) {
#if defined(_WIN32)
            token = strtok_s(NULL, (ez_pcstr)delim, &saveptr);
#else
            token = strtok_r(NULL, (ez_pcstr)delim, &saveptr);
#endif
        }
    }

    /* Recalculate fingerprint and flush to disk */
    p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
    u64 pos = wa->data_start_ptr + ((wa->current_rec - 1) * (u64)wa->rec_size);
    
    s32 res = _platform_write_sync(wa, pos, tmp_rec_buf, wa->rec_size);
    
    if (res == EZ_SUCCESS) {
        for (int k = 0; k < 8; k++) {
            if (wa->header.inline_tags[k].tag_name[0] != '\0') {
                _ez_idx_bulk_insert(wa, &wa->header.inline_tags[k], tmp_rec_buf, 1);
            }
        }
        wa->header.flags |= 0x01;
    }

    if (data_copy) free(data_copy);
    return res;
}

/**
 * ez_dbalter
 * Schema Evolution: Decides between Light-mode (header update) and Heavy-mode (physical reconstruction).
 */
EZ_API EZ_STATUS ez_dbalter(u64 h, ez_pcstr path, EZ_FIELD_MAP* new_map, EZ_MIGRATE_REPORT* report) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    
    if (wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_INVALID_WA;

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
        f->len  = new_map[i].len;
        f->dec  = new_map[i].dec;
        f->offset = (u16)auto_offset;
        auto_offset += new_map[i].len;
        final_data_len += new_map[i].len;        
    }
    wa->header.field_count = new_count;
    
    u32 new_stride = _get_aligned_rec_size(final_data_len);
    if (new_stride == 0) return EZ_ERR_ROW_OVERFLOW;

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
EZ_API s32 ez_db_reconstruct(u64 h, ez_pcstr path, EZ_MIGRATE_REPORT* report) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL || wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_INVALID_WA;    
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
        u8 old_buf[EZ_MAX_RECORD_SIZE]; 
        u64 old_offset = (u64)wa->data_start_ptr + (i - 1) * (u64)actual_old_stride; 
        if (_platform_read_sync(wa, old_offset, old_buf, actual_old_stride) != EZ_SUCCESS) {
            _platform_close(&tmp_wa); _platform_file_delete(tmp_path); return EZ_ERR_IO_ERROR;
        }
        EZ_RECORD* p_old = (EZ_RECORD*)old_buf;
        u8 new_buf[EZ_MAX_RECORD_SIZE]; memset(new_buf, 0x20, wa->header.rec_size); 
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
        /* Notification point for UI progress updates */
        if (g_ez_observer && (i % 100 == 0 || i == wa->total_recs)) {
            g_ez_observer(g_current_area, EZ_EV_READ_COMPLETE, i);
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
            if(wa->header.inline_tags[k-1].tag_name[0] != 0) { ez_dbsetorder(h, k); ez_dbreindex(h); }
        }
    }
    return EZ_SUCCESS;
}

EZ_API EZ_STATUS ez_dbcommit(u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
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

    return _platform_write_raw(wa->io.hFile, 0, &wa->header, EZ_HEADER_SIZE);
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
EZ_API ez_bool ez_dbdeleted(u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return ez_false;    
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
EZ_API EZ_STATUS ez_dbdelete(u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    if (wa->total_recs == 0 || wa->eof) return EZ_ERR_EOF;

    u64 offset = wa->data_start_ptr + ((wa->current_rec - 1) * (u64)wa->rec_size);
    u8 rec_buf[EZ_MAX_RECORD_SIZE];
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;
    
    if (_platform_read_sync(wa, offset, rec_buf, wa->rec_size) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;
    
    /* Set Logical Deletion Bit (MSB = 1) */
    p_rec->_row_id |= 0x8000000000000000ULL;
    p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
    
    s32 res = _platform_write_sync(wa, offset, rec_buf, wa->rec_size);
    if (res == EZ_SUCCESS) {
        for (int k = 0; k < 8; k++) {
            if (wa->header.inline_tags[k].tag_name[0] != '\0') {
                _ez_idx_bulk_insert(wa, &wa->header.inline_tags[k], rec_buf, 1);
            }
        }
    }
    return res;
}

EZ_API EZ_STATUS ez_dbpack(u64 h, ez_pcstr path) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    
    EZ_MIGRATE_REPORT report = {0};
    return ez_db_reconstruct(h, path, &report);
}

EZ_API EZ_STATUS ez_dbsetorder(u64 h, u32 order) {
    if (order > 8) return EZ_ERR_INVALID_WA;
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    
    wa->current_order = order;    
    return EZ_SUCCESS;
}

/**
 * Physical I/O Platform Layer
 */
static EZ_STATUS _platform_open(EZ_WORKAREA* wa, ez_pcstr path, ez_bool mount_schema) {
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
#ifdef _WIN32
    wchar_t wpath[MAX_PATH];
    MultiByteToWideChar(CP_UTF8, 0, (LPCSTR)path, -1, wpath, MAX_PATH); 
    DWORD dwCreation = mount_schema ? OPEN_EXISTING : CREATE_ALWAYS;

    /* System-wide Unified Overlapped Handle: Essential for non-blocking I/O dispatch */
    wa->io.hFile = (ez_pvoid)CreateFileW(
        wpath, 
        GENERIC_READ | GENERIC_WRITE, 
        FILE_SHARE_READ | FILE_SHARE_WRITE, 
        NULL, 
        dwCreation, 
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, 
        NULL
    );
    if (wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_NOT_FOUND;
#else
    /* Linux / Android: Direct I/O enabled for aligned physical writing */
    int flags = O_RDWR | O_DIRECT; 
    if (!mount_schema) flags |= (O_CREAT | O_TRUNC);
    
    wa->io.hFile = (ez_pvoid)(intptr_t)open((const char*)path, flags, 0644);    
    if ((intptr_t)wa->io.hFile == -1) {
        flags &= ~O_DIRECT;
        wa->io.hFile = (ez_pvoid)(intptr_t)open((const char*)path, flags, 0644);
        if ((intptr_t)wa->io.hFile == -1) return EZ_ERR_NOT_FOUND;
    }
#endif
    if (!mount_schema) return EZ_SUCCESS;
    return _ez_internal_verify(wa); 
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
EZ_API s32 ez_db_mount_index(ez_pcstr edx_path, u32 slot_id) {
    if (slot_id < 1 || slot_id > 8) return EZ_ERR_PARAM;
    
    EZ_WORKAREA* wa = CUR_WA;
    if (wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_INVALID_WA;

    ez_pvoid hIdx = NULL;

#ifdef _WIN32
    wchar_t wpath[MAX_PATH];
    MultiByteToWideChar(CP_UTF8, 0, (LPCSTR)edx_path, -1, wpath, MAX_PATH); 
    hIdx = (ez_pvoid)CreateFileW(wpath, GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ, 
                                 NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hIdx == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_IO_ERROR;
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
 * ez_db_get_record_vector
 * Vectorized data extraction: Populates a structured array with mapped database fields.
 * Handles type casting (Numeric/Boolean/Binary) and optional UTF-8 safe string stripping.
 */
EZ_API EZ_STATUS ez_db_get_record_vector(u64 h, ez_pvoid out_struct_array, u32* p_count, u32 struct_size, ez_bool strip_str) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    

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
                /* Binary: Direct byte transfer (No stripping allowed) */
                memcpy(current_ptr + struct_offset, payload_buf + f->offset, f->len);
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
 * _ez_db_field_auditor
 * Hard-core physical audit logic: Validates data against schema types (N, D, T, B, L).
 * Rejects non-compliant data before memory entry to maintain database integrity.
 */
static ez_bool _ez_db_field_auditor(ez_char* dest, const ez_char* src, u8 type, u8 len) {
    /* Null Defense: Populate with default space (0x20) or binary zero (0x00) */
    if (src == NULL) {
        memset(dest, (type == 'B') ? 0x00 : 0x20, len);
        return ez_true;
    }

    /* Boundary Defense: Absolute length interception */
    u32 src_len = (u32)strlen(src);
    if (src_len > len) {
        err_log("Audit Failed: Field Length Overflow (Type:%c, Max:%d, Got:%d)", type, len, src_len);
        return ez_false; 
    }

    if (type == 'B') {
        memcpy(dest, src, src_len);
        if (len > src_len) memset(dest + src_len, 0x00, len - src_len);
        return ez_true;
    }

    /* Type-specific Audits */
    if (type == 'N') {
        ez_bool has_dot = ez_false;
        for (u32 i = 0; i < src_len; i++) {
            ez_char c = src[i];
            if (!((c >= '0' && c <= '9') || (c == '.' && !has_dot) || (c == '-' && i == 0))) {
                err_log("Audit Failed: Invalid Numeric Char '%c' in Field Type N", c);
                return ez_false; 
            }
            if (c == '.') has_dot = ez_true;
        }
    } 
    else if (type == 'D') {
        /* Date Audit: ISO 8601 & Traditional support (YYYY/MM/DD or YYYY-MM-DD) */
        if (src_len < 8 || src_len > 10) {
            err_log("Audit Failed: Date length error (%d)", src_len);
            return ez_false;
        }

        /* Enforce separator consistency (No mixing of '-' and '/') */
        ez_char separator = 0;
        for (u32 i = 0; i < src_len; i++) {
            if (src[i] == '-' || src[i] == '/') {
                if (separator == 0) separator = src[i];
                else if (src[i] != separator) {
                    err_log("Audit Failed: Mixed separators '-' and '/' are forbidden");
                    return ez_false;
                }
            }
        }

        int y = 0, m = 0, d = 0;
        ez_char fmt[16];
        snprintf(fmt, sizeof(fmt), "%%d%c%%d%c%%d", separator, separator);
        
        if (sscanf(src, fmt, &y, &m, &d) != 3) {
            err_log("Audit Failed: Invalid date structure");
            return ez_false;
        }

        /* Traditional Year to Western Year conversion for leap year check */
        int western_year = (y < 1000) ? (y + 1911) : y;
        if (m < 1 || m > 12) return ez_false;

        int days_in_month[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        if ((western_year % 4 == 0 && western_year % 100 != 0) || (western_year % 400 == 0)) {
            days_in_month[1] = 29;
        }

        if (d < 1 || d > days_in_month[m - 1]) {
            err_log("Audit Failed: Invalid day %d for year %d", d, y);
            return ez_false;
        }
    } else if (type == 'T') { 
        /* Time Audit: Strict YYYY-MM-DD HH:MM:SS (Exactly 19 chars) */
        if (src_len != 19 || src[4] != '-' || src[7] != '-' || src[10] != ' ' || src[13] != ':' || src[16] != ':') {
            err_log("Audit Failed: Time format must be YYYY-MM-DD HH:MM:SS (19 chars)");
            return ez_false;
        }
    }

    /* Final Physical Formatting: Left-aligned with Space (0x20) padding */
    memset(dest, 0x20, len);
    memcpy(dest, src, src_len);
    return ez_true;
}

/**
 * _ez_get_workarea
 * Internal utility to retrieve a WorkArea pointer using a fingerprint handle.
 * Bypasses redundant hash calculations.
 */
EZ_WORKAREA* _ez_get_workarea(u64 h) {
    if (h == 0) return EZ_NULL;
    for (int i = 0; i < MAX_WORKAREAS; i++) {
        if (g_handle_map[i].m_fdthandle == h) {
            return g_handle_map[i].m_pwork;
        }
    }
    return EZ_NULL;
}

/**
 * ez_dbcreate_index
 * Generates an EDX index file using a customized Heapsort algorithm.
 * Operates on KeyLen + 8 (RowID) nodes.
 */
EZ_API EZ_STATUS ez_dbcreate_index(u64 h, ez_pcstr tag_name, ez_pcstr fields_str) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    s32 slot_idx = -1;
    for (s32 i = 0; i < EZ_MAX_TAGS; i++) {
        if (wa->header.inline_tags[i].tag_name[0] == 0) { slot_idx = i; break; }
    }
    if (slot_idx == -1) return EZ_ERR_WORKAREA_FULL;

    EZ_TAG_INFO* tag = &wa->header.inline_tags[slot_idx];
    memset(tag, 0, sizeof(EZ_TAG_INFO));
    strncpy(tag->tag_name, tag_name, 63);
    tag->h_slot = (u32)(slot_idx + 1);

    _ez_internal_parse_fields(wa, tag, fields_str);

    u32 node_size = tag->key_len + 8;
    u64 total_recs = wa->header.total_records;
    
    ez_pchar sort_buf = (ez_pchar)malloc(total_recs * node_size);
    if (!sort_buf) return EZ_ERR_MALLOC;

    for (u64 i = 1; i <= total_recs; i++) {
        EZ_RECORD temp_rec;
        io_safe_read(wa->io.hFile, EZ_RECORD_OFFSET(wa, i), &temp_rec, wa->header.rec_size);
        _internal_build_node(tag, &temp_rec, sort_buf + ((i - 1) * node_size));
    }

    ez_internal_heapsort(sort_buf, total_recs, node_size, tag->key_len);

    ez_pvoid hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot-1] : wa->io.hIndex;
    _platform_write_raw(hIdx, 0, sort_buf, (u32)(total_recs * node_size));

    tag->node_count = total_recs;
    tag->root_ptr = 0;
    
    free(sort_buf);
    return EZ_SUCCESS;
}

/**
 * ez_dbseek_by_tag
 * Atomic Seek by Tag Name: Automatically corrects WorkArea order and builds composite keys.
 */
EZ_API EZ_STATUS ez_dbseek_by_tag(u64 h, ez_pcstr tag_name, ...) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa || !tag_name) return EZ_ERR_INVALID_WA;

    u32 target_id = 0;
    for (u32 i = 0; i < EZ_MAX_TAGS; i++) {
        if (wa->header.inline_tags[i].tag_name[0] != '\0' &&
            strncmp(wa->header.inline_tags[i].tag_name, tag_name, 64) == 0) {
            target_id = i + 1;
            break;
        }
    }
    if (target_id == 0) return EZ_ERR_NOT_FOUND;

    /* Force calibration of current index order */
    wa->current_order = target_id;

    EZ_TAG_INFO* tag = &wa->header.inline_tags[target_id - 1];
    ez_char aligned_key[256] = {0};
    va_list args;
    va_start(args, tag_name);
    EZ_STATUS s = _ez_internal_build_key_va(tag, aligned_key, args);
    va_end(args);

    if (s != EZ_SUCCESS) return s;
    return ez_dbseek(h, aligned_key);
}

/**
 * ez_dbseek_by_tag_id_array
 * Atomic Seek by ID (FFI optimized): Re-calibrates WorkArea state and uses pointer arrays for key building.
 */
EZ_API EZ_STATUS ez_dbseek_by_tag_id_array(u64 h, u32 tag_id, ez_pcvoid* values) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;
    if (tag_id < 1 || tag_id > EZ_MAX_TAGS) return EZ_ERR_PARAM;

    /* Force state re-calibration */
    wa->current_order = tag_id;

    EZ_TAG_INFO* tag = &wa->header.inline_tags[tag_id - 1];
    if (tag->tag_name[0] == '\0') return EZ_ERR_NOT_FOUND;

    ez_char aligned_key[256] = {0};
    EZ_STATUS s = _ez_internal_build_key_array(tag, aligned_key, values);
    if (s != EZ_SUCCESS) return s;

    return ez_dbseek(h, aligned_key);
}

/**
 * ez_set_state_observer
 * Attaches a global callback for real-time monitoring of I/O completion and database states.
 */
EZ_API void ez_set_state_observer(EZ_STATE_OBSERVER cb) {
    g_ez_observer = cb;
}

/* --- [物理對位補齊區區塊] --- */

/* 1. 補齊 core.c:69 的實體 */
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

/* 2. 補齊 core.c:70 的實體：將同步讀取導向具備門禁的統一入口 */
static s32 _platform_read_sync(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len) {
    return io_safe_read(wa->io.hFile, offset, buf, len);
}

/* 3. 補齊 core.c:72 的實體：確保 open 時初始化 io 引擎 */
static s32 _platform_open(EZ_WORKAREA* wa, ez_pcstr path, ez_bool mount_schema) {
    if (ez_io_init(-1) != EZ_SUCCESS) return EZ_ERR_IO_INIT;
#ifdef _WIN32
    wchar_t wpath[MAX_PATH];
    MultiByteToWideChar(CP_UTF8, 0, (LPCSTR)path, -1, wpath, MAX_PATH); 
    DWORD cr = mount_schema ? OPEN_EXISTING : CREATE_ALWAYS;
    wa->io.hFile = (ez_pvoid)CreateFileW(wpath, GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ, NULL, cr, FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OVERLAPPED, NULL);
    return (wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) ? EZ_ERR_NOT_FOUND : EZ_SUCCESS;
#else
    int fl = O_RDWR | (mount_schema ? 0 : (O_CREAT|O_TRUNC));
    wa->io.hFile = (ez_pvoid)(intptr_t)open((const char*)path, fl, 0644);
    return ((intptr_t)wa->io.hFile == -1) ? EZ_ERR_NOT_FOUND : EZ_SUCCESS;
#endif
}