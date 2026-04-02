#define EZ_ENGINE_EXPORTS 
#include "ez_engine.h" 
#include <stdlib.h>
#include <string.h>

/* [1] 外部 I/O 與工具宣告 */
extern s32 io_safe_read(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size);
extern s32 _platform_write_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len);
extern EZ_WORKAREA* _ez_get_workarea(u64 h);

/* [2] 內部搜尋：在索引檔 (.edx) 中定位第一個匹配項  */
static s64 _internal_find_first(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcvoid key, ez_pchar cmp_buf) {
    if (!wa || !tag || wa->io.hIndex == (ez_pvoid)INVALID_HANDLE_VALUE) return -1;
    
    u32 node_size = tag->key_len + 8; // Key + 8B RecNo
    s64 low = 0, high = (s64)tag->node_count - 1, res_idx = -1;    
    if (tag->node_count == 0) return -1; 

    while (low <= high) {
        s64 mid = low + (high - low) / 2;
        u64 offset = tag->root_ptr + (mid * node_size);
        
        // 索引檔直接讀取 Key 進行比對
        if (io_safe_read(wa->io.hIndex, offset, cmp_buf, tag->key_len) != EZ_SUCCESS) return -1;
        
        int cmp = memcmp(key, cmp_buf, tag->key_len);
        if (cmp == 0) { 
            res_idx = mid; 
            high = mid - 1; // 繼續往左找，確保是第一個匹配項 
        } 
        else if (cmp < 0) high = mid - 1;
        else low = mid + 1;
    }
    return res_idx;
}

/* [3] 批量提貨 API：向量化交割純淨 112B 用戶數據  */
EZ_API EZ_STATUS ez_dbget_batch_alloc(u64 h, EZ_RESULT_SET* out_set, ez_pcvoid key) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;

    if (wa->io.hFile == NULL || wa->current_order == 0) return EZ_ERR_INVALID_WA;    
    
    // 從 8K WA 的 Header 抓取目前 Order 的索引標籤 
    EZ_TAG_INFO* tag = &wa->header.inline_tags[wa->current_order - 1];
    u32 node_size = tag->key_len + 8;    
    ez_pchar cmp_buf = (ez_pchar)malloc(tag->key_len);

    // 定位起點
    s64 first_idx = _internal_find_first(wa, tag, key, cmp_buf);
    if (first_idx == -1) { 
        free(cmp_buf); 
        return EZ_ERR_NOT_FOUND; 
    }

    // 第一階段：計算匹配總筆數 (向量化掃描索引)
    u32 count = 0; 
    u32 batch_nodes = 128; // 索引掃描緩衝大小
    ez_pchar batch_idx_buf = (ez_pchar)malloc(node_size * batch_nodes);
    bool stop_scan = false;

    for (u64 i = (u64)first_idx; i < tag->node_count; i += batch_nodes) {
        u32 nodes_to_read = (tag->node_count - i) > batch_nodes ? batch_nodes : (u32)(tag->node_count - i);
        if (io_safe_read(wa->io.hIndex, tag->root_ptr + (i * node_size), batch_idx_buf, node_size * nodes_to_read) != EZ_SUCCESS) {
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

    // 第二階段：分配交割緩衝區 (對齊 EZ_DATA_SIZE) 
    u32 total_bytes = count * EZ_DATA_SIZE_BY(wa); 
    ez_pchar result_mem = (ez_pchar)malloc(total_bytes);
    if (!result_mem) { 
        free(cmp_buf); 
        free(batch_idx_buf); 
        return EZ_ERR_MALLOC; 
    }

    // 第三階段：批量提貨與抽樣物理校驗
    u64 rec_cache[EZ_BATCH_CACHE]; // 對齊 8192 
    u32 processed = 0;

    while (processed < count) {
        u32 current_batch = (count - processed) > EZ_BATCH_CACHE ? EZ_BATCH_CACHE : (count - processed);
        
        // 1. 批量抓取 RecNo (從索引檔提取)
        for (u32 m = 0; m < current_batch; m++) {
            u64 rec_pos = tag->root_ptr + ((u64)(first_idx + processed + m) * node_size) + tag->key_len;
            io_safe_read(wa->io.hIndex, rec_pos, &rec_cache[m], 8);
        }

        // 2. 批量灌入資料：對齊 .ebf 物理位移與校驗 
        for (u32 n = 0; n < current_batch; n++) {
            if (rec_cache[n] == 0) continue;             
                        
            u64 data_pos = EZ_RECORD_OFFSET(wa, rec_cache[n]);
            // 計算結果緩衝區寫入點 (EZ_DATA_SIZE = 112)
            ez_pchar target_ptr = result_mem + ((u64)(processed + n) * EZ_DATA_SIZE_BY(wa));

            // [物理提貨]：跳過 EZ_META_SIZE (16B)，提取純淨數據 
            io_safe_read(wa->io.hFile, data_pos + EZ_META_SIZE, target_ptr, EZ_DATA_SIZE_BY(wa));

            // [抽樣物理校驗] (每 100 筆抽查 1 筆) 
            if ((processed + n) % 100 == 0) {
                EZ_RECORD temp_rec; // 在堆疊分配一個臨時空間存放完整 128B
                // 1. 讀取完整的 128B 紀錄 (包含 Hash, RowID, Link, Data)
                io_safe_read(wa->io.hFile, data_pos, &temp_rec, EZ_RECORD_SIZE_BY(wa)); 
                
                // 2. 使用全系統統一的 120B 指紋規範進行校驗
                u64 calc_hash = ez_util_compute_hash(wa, &temp_rec._row_id, EZ_FINGERPRINT_SIZE_BY(wa));                
                
                if (calc_hash != temp_rec._hash_key) {
                    err_log("CRITICAL: Data Corruption at RecNo %llu", rec_cache[n]);
                    free(result_mem);
                    free(cmp_buf); 
                    free(batch_idx_buf);
                    return EZ_ERR_VERIFY; // -112
                }

            }
        }
        processed += current_batch;
    }

    // 封裝提貨單
    out_set->data_ptr = result_mem;
    out_set->actual_count = count;
    out_set->total_bytes = total_bytes;

    free(cmp_buf); 
    free(batch_idx_buf);
    return EZ_SUCCESS;
}

/* [4] 物理驗證：對齊 "EBF\0" 標記  */
EZ_API EZ_STATUS ez_db_verify_schema(EZ_WORKAREA* wa, u32 expected_hash) {
    // 讀取 4K Header
    if (io_safe_read(wa->io.hFile, 0, &wa->header, EZ_HEADER_SIZE) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;
    
    // 魔術數字檢查 (0x00464245 = "EBF\0")
    if (wa->header.magic != 0x00464245) return EZ_ERR_MAGIC;
    // 結構校驗檢查
    if (wa->header.schema_hash != expected_hash) return EZ_ERR_SCHEMA;
    
    return EZ_SUCCESS;
}

/* [5] 提貨單銷毀：防止 Flutter 端記憶體洩漏 */
EZ_API ez_void ez_free_result(EZ_RESULT_SET* set) {
    if (set && set->data_ptr) {
        dbg_print("Freeing Result Set: %u bytes", set->total_bytes);
        free(set->data_ptr);
        set->data_ptr = NULL;
        set->actual_count = 0;
        set->total_bytes = 0;
    }
}

/* --- [dba.c 修正：使用 h_slot 進行物理派發]  --- */
void _ez_idx_bulk_insert(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcvoid buffer, u32 count) {
    if (!wa || !tag || !buffer || count == 0) return;

    // 🚀 [物理派發核心]：從黑盒子提取獨立 Handle
    ez_pvoid target_hIdx = wa->io.hIndex;
    if (tag->h_slot > 0 && tag->h_slot <= 8) {
        ez_pvoid* h_pool = (ez_pvoid*)wa->_runtime_res;
        target_hIdx = h_pool[tag->h_slot - 1];
    }
    
    // 防禦：無效 Handle 則跳過
    if (!target_hIdx || target_hIdx == (ez_pvoid)-1) return;

    u32 node_size = tag->key_len + 8;
    ez_pchar idx_batch = (ez_pchar)malloc(count * node_size);
    if (!idx_batch) return;

    for (u32 i = 0; i < count; i++) {
        EZ_RECORD* p_rec = (EZ_RECORD*)((u8*)buffer + (i * wa->rec_size));
        ez_pchar p_node = idx_batch + (i * node_size);
        memcpy(p_node, p_rec->data, tag->key_len);
        memcpy(p_node + tag->key_len, &p_rec->_row_id, 8);
    }

    u64 write_pos = tag->root_ptr + (tag->node_count * node_size);
    _platform_write_raw(target_hIdx, write_pos, idx_batch, count * node_size);

    tag->node_count += count;
    free(idx_batch);
}