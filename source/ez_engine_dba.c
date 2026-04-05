#define EZ_ENGINE_EXPORTS 
#include "ez_engine.h" 
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

/* [1] 外部工具與 I/O 宣告 */
extern s32 io_safe_read(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size);
extern s32 _platform_write_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len);
extern EZ_WORKAREA* _ez_get_workarea(u64 h);
extern u64 ez_util_compute_hash(EZ_WORKAREA* wa, ez_pcvoid data, u32 len);
//extern void err_log(const char* fmt, ...);

/* --- [A] 內部拼接：產出完整的索引節點 (Key + RowID) --- */
static void _internal_build_node(EZ_TAG_INFO* tag, EZ_RECORD* p_rec, ez_pchar p_node) {
    u32 current_pos = 0;
    
    // 1. 依照 Tag 定義拼接複合鍵
    for (u8 f = 0; f < tag->field_count; f++) {
        memcpy(p_node + current_pos, 
               p_rec->data + tag->field_offsets[f], 
               tag->field_lens[f]);
        current_pos += tag->field_lens[f];
    }
    
    // 2. 在 Key 的末尾壓入 8-byte RowID
    memcpy(p_node + tag->key_len, &p_rec->_row_id, 8);
}

/* --- [B] 搜尋鍵助手：產出查詢專用的 Key (不含 RowID) --- */
EZ_API EZ_STATUS ez_build_search_key(u64 h, ez_pchar out_key_buf, ...) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa) return EZ_ERR_INVALID_WA;

    if (wa->current_order == 0 || wa->current_order > 8) return EZ_ERR_ORDER_NOT_SET;
    EZ_TAG_INFO* tag = &wa->header.inline_tags[wa->current_order - 1];

    va_list args;
    va_start(args, out_key_buf);
    u32 current_pos = 0;
    for (u8 i = 0; i < tag->field_count; i++) {
        ez_pcvoid field_ptr = va_arg(args, ez_pcvoid);
        if (!field_ptr) { va_end(args); return EZ_ERR_PARAM; }
        
        memcpy(out_key_buf + current_pos, field_ptr, tag->field_lens[i]);
        current_pos += tag->field_lens[i];
    }
    va_end(args);
    return (current_pos == tag->key_len) ? EZ_SUCCESS : EZ_ERR_KEY_MISMATCH;
}

/* --- [C] 內部搜尋：在索引檔 (.edx) 中執行二分搜尋 --- */
static s64 _internal_find_first(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcvoid key, ez_pchar cmp_buf) {
    ez_pvoid hIdx = wa->io.hIndex;
    if (tag->h_slot > 0 && tag->h_slot <= 8) {
        ez_pvoid* h_pool = (ez_pvoid*)wa->_runtime_res;
        hIdx = h_pool[tag->h_slot - 1];
    }
    if (!hIdx || hIdx == (ez_pvoid)INVALID_HANDLE_VALUE) return -1;

    u32 node_size = tag->key_len + 8;
    s64 low = 0, high = (s64)tag->node_count - 1, res_idx = -1;    
    if (tag->node_count == 0) return -1; 

    while (low <= high) {
        s64 mid = low + (high - low) / 2;
        u64 offset = tag->root_ptr + (mid * node_size);
        
        if (io_safe_read(hIdx, offset, cmp_buf, tag->key_len) != EZ_SUCCESS) return -1;
        
        int cmp = memcmp(key, cmp_buf, tag->key_len);
        if (cmp == 0) { 
            res_idx = mid; 
            high = mid - 1; 
        } 
        else if (cmp < 0) high = mid - 1;
        else low = mid + 1;
    }
    return res_idx;
}

/* --- [D] 批量提貨 API：向量化掃描、提貨與 1/100 Hash 校驗 --- */
EZ_API EZ_STATUS ez_dbget_batch_alloc(u64 h, EZ_RESULT_SET* out_set, ez_pcvoid key) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (!wa || wa->io.hFile == NULL) return EZ_ERR_INVALID_WA;

    if (wa->current_order == 0) return EZ_ERR_ORDER_NOT_SET;
    EZ_TAG_INFO* tag = &wa->header.inline_tags[wa->current_order - 1];
    
    if (!key || tag->key_len == 0) return EZ_ERR_KEY_MISMATCH;

    u32 node_size = tag->key_len + 8;    
    ez_pchar cmp_buf = (ez_pchar)malloc(tag->key_len);
    if (!cmp_buf) return EZ_ERR_MALLOC;

    // 1. 定位起點
    s64 first_idx = _internal_find_first(wa, tag, key, cmp_buf);
    free(cmp_buf);
    if (first_idx == -1) return EZ_ERR_NOT_FOUND;

    // 2. 第一階段：遍歷索引計算匹配總筆數
    u32 count = 0;
    u32 batch_nodes = 128;
    ez_pchar batch_idx_buf = (ez_pchar)malloc(node_size * batch_nodes);
    bool stop_scan = false;
    ez_pvoid hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot-1] : wa->io.hIndex;

    for (u64 i = (u64)first_idx; i < tag->node_count; i += batch_nodes) {
        u32 nodes_to_read = (tag->node_count - i) > batch_nodes ? batch_nodes : (u32)(tag->node_count - i);
        if (io_safe_read(hIdx, tag->root_ptr + (i * node_size), batch_idx_buf, node_size * nodes_to_read) != EZ_SUCCESS) {
            stop_scan = true; break;
        }
        for (u32 k = 0; k < nodes_to_read; k++) {
            if (memcmp(key, batch_idx_buf + (k * node_size), tag->key_len) != 0) { 
                stop_scan = true; break; 
            }
            count++;
        }
        if (stop_scan) break;
    }

    // 3. 第二階段：分配結果空間
    u32 total_bytes = count * EZ_DATA_SIZE_BY(wa); 
    ez_pchar result_mem = (ez_pchar)malloc(total_bytes);
    if (!result_mem) { free(batch_idx_buf); return EZ_ERR_MALLOC; }

    // 4. 第三階段：批量提貨與抽樣物理校驗
    u64 rec_cache[EZ_BATCH_CACHE]; // 8192 Bytes 對齊
    u32 processed = 0;
    while (processed < count) {
        u32 current_batch = (count - processed) > EZ_BATCH_CACHE ? EZ_BATCH_CACHE : (count - processed);
        
        // 從索引檔批量提取 RecNo
        for (u32 m = 0; m < current_batch; m++) {
            u64 rec_pos = tag->root_ptr + ((u64)(first_idx + processed + m) * node_size) + tag->key_len;
            io_safe_read(hIdx, rec_pos, &rec_cache[m], 8);
        }
        
        // 從資料檔批量灌入數據
        for (u32 n = 0; n < current_batch; n++) {
            if (rec_cache[n] == 0) continue;
            
            u64 data_pos = EZ_RECORD_OFFSET(wa, rec_cache[n]);
            ez_pchar target_ptr = result_mem + ((u64)(processed + n) * EZ_DATA_SIZE_BY(wa));
            
            // 提取純淨數據區 (跳過 24B Meta)
            io_safe_read(wa->io.hFile, data_pos + EZ_META_SIZE, target_ptr, EZ_DATA_SIZE_BY(wa));

            // 每 100 筆執行一次物理指紋校驗
            if ((processed + n) % 100 == 0) { 
                EZ_RECORD temp_rec;
                io_safe_read(wa->io.hFile, data_pos, &temp_rec, EZ_RECORD_SIZE_BY(wa));
                if (ez_util_compute_hash(wa, &temp_rec._row_id, EZ_FINGERPRINT_SIZE_BY(wa)) != temp_rec._hash_key) {
                    err_log("CRITICAL: Data Corruption at RecNo %llu", rec_cache[n]);
                    free(result_mem); free(batch_idx_buf); return EZ_ERR_VERIFY;
                }
            }
        }
        processed += current_batch;
    }

    // 封裝提貨單
    out_set->data_ptr = result_mem;
    out_set->actual_count = count;
    out_set->total_bytes = total_bytes;
    
    free(batch_idx_buf);
    return EZ_SUCCESS;
}

/* --- [E] 寫入同步：利用拼接核心產出 Node 並更新索引 --- */
void _ez_idx_bulk_insert(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcvoid buffer, u32 count) {
    if (!wa || !tag || !buffer || count == 0) return;
    
    ez_pvoid hIdx = (tag->h_slot > 0) ? ((ez_pvoid*)wa->_runtime_res)[tag->h_slot-1] : wa->io.hIndex;
    if (!hIdx || hIdx == (ez_pvoid)-1) return;

    u32 node_size = tag->key_len + 8;
    ez_pchar idx_batch = (ez_pchar)malloc(count * node_size);
    if (!idx_batch) return;

    for (u32 i = 0; i < count; i++) {
        EZ_RECORD* p_rec = (EZ_RECORD*)((u8*)buffer + (i * wa->rec_size));
        ez_pchar p_node = idx_batch + (i * node_size);
        
        // 核心拼接邏輯 (含複合鍵抓取與 RowID 壓入)
        _internal_build_node(tag, p_rec, p_node);
    }

    _platform_write_raw(hIdx, tag->root_ptr + (tag->node_count * node_size), idx_batch, count * node_size);
    tag->node_count += count;
    free(idx_batch);
}

/* --- [F] 檔案驗證：校對 Magic 與 Schema Hash --- */
EZ_API EZ_STATUS ez_db_verify_schema(EZ_WORKAREA* wa, u32 expected_hash) {
    if (io_safe_read(wa->io.hFile, 0, &wa->header, EZ_HEADER_SIZE) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;
    if (wa->header.magic != 0x00464245) return EZ_ERR_MAGIC;
    if (wa->header.schema_hash != expected_hash) return EZ_ERR_SCHEMA;
    return EZ_SUCCESS;
}

/* [G] 釋放結果集：清空指標與計數器 --- */
EZ_API ez_void ez_free_result(EZ_RESULT_SET* set) {
    if (set && set->data_ptr) { 
        free(set->data_ptr); 
        set->data_ptr = NULL; 
        set->actual_count = 0;
        set->total_bytes = 0; 
    } 
}