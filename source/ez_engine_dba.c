#define EZ_ENGINE_EXPORTS 
#include "ez_engine.h" 
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

/* --- [1] External Utility and I/O Declarations --- */
extern s32 _platform_read_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buffer, u32 len);
extern s32 _platform_write_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len);
extern EZ_WORKAREA* _ez_get_workarea(const u64 h);
extern u64 ez_util_compute_hash(EZ_WORKAREA* wa, ez_pcvoid data, u32 len);
extern void ez_io_poll(void);

/* ===================================================================== */
/* 🛡️ INTERNAL TAG RESOLUTION HELPER                                      */
/* ===================================================================== */
static EZ_STATUS _ez_resolve_tag_spec_local(
    EZ_WORKAREA* wa, 
    u32 tag_id, 
    ez_pcstr tag_name, 
    EZ_TAG_INFO** out_tag,
    ez_pvoid* out_hIdx
) {
    if (!wa) return EZ_ERR_INVALID_WA;

    /* 情況 1：指定 tag_id (1 ~ 8) */
    if (tag_id != 0) {
        if (tag_id > EZ_MAX_TAGS) {
            err_log("Tag Defense Error: tag_id [%u] exceeds limit (1~%d)", tag_id, EZ_MAX_TAGS);
            return EZ_ERR_PARAM;
        }

        EZ_TAG_INFO* tag = &wa->header.inline_tags[tag_id - 1];
        if (tag->tag_name[0] == '\0') {
            err_log("Tag Defense Error: Slot [%u] contains no active tag definition", tag_id);
            return EZ_ERR_NOT_FOUND;
        }

        if (out_tag)  *out_tag = tag;
        if (out_hIdx) *out_hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot - 1] : wa->io.hIndex;
        return EZ_SUCCESS;
    }

    /* 情況 2：tag_id == 0 但指定了 tag_name */
    if (tag_name && tag_name[0] != '\0') {
        for (int i = 0; i < EZ_MAX_TAGS; i++) {
            if (wa->header.inline_tags[i].tag_name[0] != '\0' &&
                strcmp(wa->header.inline_tags[i].tag_name, tag_name) == 0) {
                
                EZ_TAG_INFO* tag = &wa->header.inline_tags[i];
                if (out_tag)  *out_tag = tag;
                if (out_hIdx) *out_hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot - 1] : wa->io.hIndex;
                return EZ_SUCCESS;
            }
        }
        err_log("Tag Defense Error: Tag name [%s] not found in WorkArea", tag_name);
        return EZ_ERR_NOT_FOUND;
    }

    /* 情況 3：未指定任何 Tag (Key 相關操作不允許 Natural 模式) */
    return EZ_ERR_ORDER_NOT_SET;
}

/**
 * ez_build_search_key
 * Search Key Helper: Constructs a query-specific Key (excluding RowID) 
 * based on the specified index tag definition (supports tag_id or tag_name).
 */
EZ_API EZ_STATUS ez_db_build_search_key(const u64 h, u32 tag_id, ez_pcstr tag_name, ez_pchar out_key_buf, ...) {
    if (!h || !out_key_buf) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    EZ_TAG_INFO* tag = NULL;
    EZ_STATUS st = _ez_resolve_tag_spec_local(wa, tag_id, tag_name, &tag, NULL);
    if (st != EZ_SUCCESS) return st;

    va_list args;
    va_start(args, out_key_buf);
    u32 current_pos = 0;
    for (u8 i = 0; i < tag->field_count; i++) {
        ez_pcvoid field_ptr = va_arg(args, ez_pcvoid);
        if (!field_ptr) { 
            va_end(args); 
            return EZ_ERR_PARAM; 
        }
        
        /* Physical Alignment: Copy field data according to index metadata */
        memcpy(out_key_buf + current_pos, field_ptr, tag->field_lens[i]);
        current_pos += tag->field_lens[i];
    }
    va_end(args);
    return (current_pos == tag->key_len) ? EZ_SUCCESS : EZ_ERR_KEY_MISMATCH;
}

/**
 * _internal_find_first
 * Internal Index Search: Executes a binary search within the .edx index file.
 * Returns the index of the first matching node.
 */
static s64 _internal_find_first(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pvoid hIdx, ez_pcvoid key, ez_pchar cmp_buf) {
    (void)wa;
    if (!hIdx || hIdx == (ez_pvoid)INVALID_HANDLE_VALUE) return -1;

    u32 node_size = tag->key_len + 8;
    s64 low = 0, high = (s64)tag->node_count - 1, res_idx = -1;    
    if (tag->node_count == 0) return -1; 

    while (low <= high) {
        s64 mid = low + (high - low) / 2;
        u64 offset = tag->root_ptr + (mid * node_size);
        
        /* Fetch Key from disk for comparison */
        if (_platform_read_raw(hIdx, offset, cmp_buf, tag->key_len) != EZ_SUCCESS) return -1;
        
        int cmp = memcmp(key, cmp_buf, tag->key_len);
        if (cmp == 0) { 
            res_idx = mid; 
            high = mid - 1; /* Continue searching left to find the absolute first entry */
        } 
        else if (cmp < 0) high = mid - 1;
        else low = mid + 1;
    }
    return res_idx;
}

/**
 * ez_dbget_batch_alloc
 * Batch Delivery API: Implements a 3-stage vectorized scan and extraction process.
 * Features a 1/100 sampling hash verification to ensure physical data integrity.
 * Upgraded to explicitly identify the target Tag (via tag_id or tag_name).
 */
EZ_API EZ_STATUS ez_db_get_batch_alloc(const u64 h, u32 tag_id, ez_pcstr tag_name, EZ_RESULT_SET* out_set, ez_pcvoid key) {
    if (!h || !out_set || !key) return EZ_ERR_PARAM;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa || wa->io.hFile == NULL) return EZ_ERR_INVALID_WA;

    EZ_TAG_INFO* tag = NULL;
    ez_pvoid hIdx = NULL;
    EZ_STATUS st = _ez_resolve_tag_spec_local(wa, tag_id, tag_name, &tag, &hIdx);
    if (st != EZ_SUCCESS) return st;
    
    if (tag->key_len == 0) return EZ_ERR_KEY_MISMATCH;

    u32 node_size = tag->key_len + 8;    
    ez_pchar cmp_buf = (ez_pchar)malloc(tag->key_len);
    if (!cmp_buf) return EZ_ERR_MALLOC;

    /* Stage 1: Locate the starting point in the index */
    s64 first_idx = _internal_find_first(wa, tag, hIdx, key, cmp_buf);
    free(cmp_buf);
    if (first_idx == -1) return EZ_ERR_NOT_FOUND;

    /* Stage 2: Scan index to calculate total matching records */
    u32 count = 0;
    u32 batch_nodes = 128;
    ez_pchar batch_idx_buf = (ez_pchar)malloc(node_size * batch_nodes);
    if (!batch_idx_buf) return EZ_ERR_MALLOC;

    bool stop_scan = false;

    for (u64 i = (u64)first_idx; i < tag->node_count; i += batch_nodes) {
        u32 nodes_to_read = (tag->node_count - i) > batch_nodes ? batch_nodes : (u32)(tag->node_count - i);
        if (_platform_read_raw(hIdx, tag->root_ptr + (i * node_size), batch_idx_buf, node_size * nodes_to_read) != EZ_SUCCESS) {
            stop_scan = true; 
            break;
        }
        for (u32 k = 0; k < nodes_to_read; k++) {
            if (memcmp(key, batch_idx_buf + (k * node_size), tag->key_len) != 0) { 
                stop_scan = true; 
                break; 
            }
            count++;
        }
        if (stop_scan) break;
    }

    /* Stage 3: Allocate memory for the result set */
    if (count == 0) {
        free(batch_idx_buf);
        out_set->data_ptr = NULL;
        out_set->actual_count = 0;
        out_set->total_bytes = 0;
        return EZ_ERR_NOT_FOUND;
    }
    u32 total_bytes = count * EZ_DATA_SIZE_BY(wa);     
    ez_pchar result_mem = (ez_pchar)malloc(total_bytes);
    if (!result_mem) { 
        free(batch_idx_buf); 
        return EZ_ERR_MALLOC; 
    }

    /* Stage 4: Vectorized data extraction and sampling integrity check */
    u64 rec_cache[EZ_BATCH_CACHE]; /* 8192-byte aligned buffer */
    u32 processed = 0;
    while (processed < count) {
        u32 current_batch = (count - processed) > EZ_BATCH_CACHE ? EZ_BATCH_CACHE : (count - processed);
        
        /* Batch extract RecNos from the index file */
        for (u32 m = 0; m < current_batch; m++) {
            u64 rec_pos = tag->root_ptr + ((u64)(first_idx + processed + m) * node_size) + tag->key_len;
            _platform_read_raw(hIdx, rec_pos, &rec_cache[m], 8);
            /* 🛡️ 清除 MSB 軟刪除遮罩，取得乾淨的物理 RowID */
            rec_cache[m] &= 0x7FFFFFFFFFFFFFFFULL;
        }
        
        /* Batch pull pure data payload from the main file */
        for (u32 n = 0; n < current_batch; n++) {
            if (rec_cache[n] == 0) continue;
            
            u64 data_pos = EZ_RECORD_OFFSET(wa, rec_cache[n]);
            ez_pchar target_ptr = result_mem + ((u64)(processed + n) * EZ_DATA_SIZE_BY(wa));
            
            /* Extract data payload (Bypassing 24-byte Meta hidden header) */
            _platform_read_raw(wa->io.hFile, data_pos + EZ_META_SIZE, target_ptr, EZ_DATA_SIZE_BY(wa));

            /* Physical Integrity Check: Perform digital fingerprinting every 100 records */
            if ((processed + n) % 100 == 0) { 
                EZ_RECORD temp_rec = {0};
                _platform_read_raw(wa->io.hFile, data_pos, &temp_rec, EZ_RECORD_SIZE_BY(wa));
                if (ez_util_compute_hash(wa, &temp_rec._row_id, EZ_FINGERPRINT_SIZE_BY(wa)) != temp_rec._hash_key) {
                    err_log("CRITICAL: Data Corruption at RecNo %llu", rec_cache[n]);
                    free(result_mem); 
                    free(batch_idx_buf); 
                    return EZ_ERR_VERIFY;
                }
            }
        }
        processed += current_batch;
    }

    /* Finalize Result Set encapsulation */
    out_set->data_ptr = result_mem;
    out_set->actual_count = count;
    out_set->total_bytes = total_bytes;
    
    free(batch_idx_buf);
    return EZ_SUCCESS;
}

/**
 * _ez_idx_bulk_insert
 * Synchronized Index Update: Appends new nodes to the index file during batch record additions.
 * 🚀 DEFENSIVE UPGRADE: Filters out logically deleted rows (MSB set) and compresses layout
 * before streaming data down onto the physical EDX ring tracking nodes.
 */
void _ez_idx_bulk_insert(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcvoid buffer, u32 count) {
    if (!wa || !tag || !buffer || count == 0) return;
    
    ez_pvoid hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot-1] : wa->io.hIndex;
    if (!hIdx || hIdx == (ez_pvoid)INVALID_HANDLE_VALUE) return;

    u32 node_size = tag->key_len + 8;
    
    /* 🚀 MEMORY CHASSIS BUFFER: Aligned allocation to accommodate full block transaction */
    ez_pchar idx_batch = (ez_pchar)malloc(count * node_size);
    if (!idx_batch) {
        err_log("Critical: OOM allocating %u bytes in _ez_idx_bulk_insert for tag %s", count * node_size, tag->tag_name);
        return;
    }    

    u32 valid_count = 0;

    for (u32 i = 0; i < count; i++) {
        /* Byte-granular stride calculation to map incoming batch sequence pointers */
        EZ_RECORD* p_rec = (EZ_RECORD*)((u8*)buffer + (i * wa->rec_size));
        
        /* 🛡️ HARDCORE LOGICAL VALVE: Inspect the MSB bit configuration standard.
         * If the row carries a Clipper/xBase soft-deletion signature, drop it instantly from indexing. */
        if (p_rec->_row_id & 0x8000000000000000ULL) {
            dbg_print("[INDEX_GUARD] Dropped logically deleted RowID: %llu from tag: %s", 
                      (p_rec->_row_id & ~0x8000000000000000ULL), tag->tag_name);
            continue; 
        }

        /* 🚀 IN-PLACE COMPACTION: Stream clean keys into the dense compacted matrix layout */
        ez_pchar p_node = idx_batch + (valid_count * node_size);
        _internal_build_node(tag, p_rec, p_node);
        valid_count++;
    }

    /* 🚀 ATOMIC STREAM ENGINE: Only dispatch disk transaction if active surviving rows exist */
    if (valid_count > 0) {
        u64 append_offset = tag->root_ptr + ((u64)tag->node_count * node_size);
        
        if (_platform_write_raw(hIdx, append_offset, idx_batch, valid_count * node_size) == EZ_SUCCESS) {
            /* Rigid accounting update aligned precisely with flashed hardware transactions */
            tag->node_count += valid_count;
        } else {
            err_log("🚨 Critical EDX Index Flush Denied on Tag: %s", tag->tag_name);
        }
        
        /* 🚀 COMPLETION BARRIER: Harvest completion slots before liberating batch memory context */
        ez_io_poll(); 
    }
        
    free(idx_batch);
}

/**
 * ez_db_verify_schema
 * File Validation: Verifies file magic signature and schema hash consistency.
 */
EZ_API EZ_STATUS ez_db_verify_schema(EZ_WORKAREA* wa, u32 expected_hash) {
    if (_platform_read_raw(wa->io.hFile, 0, &wa->header, sizeof(wa->header)) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;
    if (wa->header.magic != 0x00464245) return EZ_ERR_MAGIC;
    if (wa->header.schema_hash != expected_hash) return EZ_ERR_SCHEMA;
    return EZ_SUCCESS;
}

/**
 * ez_free_result
 * Result Set Cleanup: Safely releases memory and resets counters.
 */
EZ_API ez_void ez_free_result(EZ_RESULT_SET* set) {
    if (set && set->data_ptr) { 
        free(set->data_ptr); 
        set->data_ptr = NULL; 
        set->actual_count = 0;
        set->total_bytes = 0; 
    } 
}