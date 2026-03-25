#define EZ_ENGINE_EXPORTS 
#include "ez_engine.h" 
#include <stdlib.h>
#include <string.h>

// [1] 外部 I/O 宣告
extern s32 io_safe_read(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size);

// [2] 核心搜尋：在 B-Tree 節點中尋找第一個匹配的索引 (內部函數)
// 放置於此，確保 ez_dbget_batch_alloc 呼叫時已完成定義
static s64 _internal_find_first(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcvoid key, ez_pchar cmp_buf) {
    u32 node_size = tag->key_len + 8; // Key + 8-byte RecNo
    s64 low = 0;
    s64 high = (s64)tag->node_count - 1;
    s64 res_idx = -1;

    if (tag->node_count == 0) return -1; // 物理邊界檢查

    while (low <= high) {
        s64 mid = low + (high - low) / 2;
        u64 offset = tag->root_ptr + (mid * node_size);

        // 僅讀取 Key 長度進行比對，最大化 I/O 效率 [cite: 2026-03-20]
        if (io_safe_read(wa->io.hIndex, offset, cmp_buf, tag->key_len) != EZ_SUCCESS) {
            return -1;
        }

        int cmp = memcmp(key, cmp_buf, tag->key_len);
        if (cmp == 0) {
            res_idx = mid; // 記錄位置
            high = mid - 1; // 物理鎖定：繼續往左找「第一個」匹配項 [cite: 2026-03-20]
        } else if (cmp < 0) {
            high = mid - 1;
        } else {
            low = mid + 1;
        }
    }
    return res_idx;
}

EZ_API s32 ez_dbget_batch_alloc(EZ_RESULT_SET* out_set, ez_pcvoid key) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (wa->io.hFile == NULL || wa->current_order == 0) return EZ_ERR_INVALID_WA;

    EZ_TAG_INFO* tag = &wa->tags[wa->current_order - 1];
    u32 node_size = tag->key_len + 8;
    ez_pchar cmp_buf = (ez_pchar)malloc(tag->key_len);

    // [A] 二分搜尋定位
    s64 first_idx = _internal_find_first(wa, tag, key, cmp_buf);
    if (first_idx == -1) { free(cmp_buf); return EZ_ERR_NOT_FOUND; }

    // [B] 向量化計數：分批計算匹配筆數 [cite: 2026-03-20]
    u32 count = 0;
    u32 batch_nodes = 128; // 減少磁碟敲門次數 [cite: 2026-03-20]
    ez_pchar batch_idx_buf = (ez_pchar)malloc(node_size * batch_nodes);
    
    bool stop_scan = false;
    for (u64 i = (u64)first_idx; i < tag->node_count; i += batch_nodes) {
        u32 nodes_to_read = (tag->node_count - i) > batch_nodes ? batch_nodes : (u32)(tag->node_count - i);
        if (io_safe_read(wa->io.hIndex, tag->root_ptr + (i * node_size), batch_idx_buf, node_size * nodes_to_read) != EZ_SUCCESS) {
            stop_scan = true; break; // [防禦] I/O 錯誤即停 [cite: 2026-03-20]
        }
        for (u32 k = 0; k < nodes_to_read; k++) {
            if (memcmp(key, batch_idx_buf + (k * node_size), tag->key_len) != 0) {
                stop_scan = true; break;
            }
            count++;
        }
        if (stop_scan) break;
    }

    // [C] 提貨單分配：僅在通過防禦後才分配記憶體
    u32 total_bytes = count * wa->rec_size;
    ez_pchar result_mem = (ez_pchar)malloc(total_bytes);
    if (!result_mem) { free(cmp_buf); free(batch_idx_buf); return EZ_ERR_MALLOC; }

    // [D] 穩定提貨：使用 64KB 大緩衝分批
    u64 rec_cache[8192]; // 物理鎖定：8KB 緩衝區 (u64 * 8192)
    u32 processed = 0;
    while (processed < count) {
        u32 current_batch = (count - processed) > 8192 ? 8192 : (count - processed);
        
        // 1. 批量抓取 RecNo [cite: 2026-03-20]
        for (u32 m = 0; m < current_batch; m++) {
            u64 rec_pos = tag->root_ptr + ((u64)(first_idx + processed + m) * node_size) + tag->key_len;
            io_safe_read(wa->io.hIndex, rec_pos, &rec_cache[m], 8);
        }

        // 2. 批量灌入資料 [cite: 2026-03-20]
        for (u32 n = 0; n < current_batch; n++) {
            if (rec_cache[n] == 0) continue; // [防禦] 略過無效 ID [cite: 2026-03-20]
            u64 data_pos = 64 + ((rec_cache[n] - 1) * (u64)wa->rec_size);
            io_safe_read(wa->io.hFile, data_pos, result_mem + ((processed + n) * wa->rec_size), wa->rec_size);
        }
        processed += current_batch;
    }

    out_set->data_ptr = result_mem;
    out_set->actual_count = count;
    out_set->total_bytes = total_bytes;

    free(cmp_buf);
    free(batch_idx_buf);
    return EZ_SUCCESS;
}

EZ_API s32 ez_db_verify_schema(EZ_WORKAREA* wa, u32 expected_hash) {
    struct ez_header head;
    
    // [防禦 A]：物理讀取標頭，失敗即回傳 I/O 錯誤 [cite: 2026-03-20]
    if (io_safe_read(wa->io.hFile, 0, &head, 64) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }

    // [防禦 B]：Magic Code 驗證 (0x455A5301)，確保檔案屬於 ezSteadyPoint 格式
    if (head.magic != 0x455A5301) return EZ_ERR_MAGIC;

    // [防禦 C]：Schema Hash 驗證，防止 Raw/Data/History 不同階段的資料混用 [cite: 2026-03-20]
    if (head.schema_hash != expected_hash) return EZ_ERR_SCHEMA;

    // [防禦 D]：一般化邊界檢查，確保單筆紀錄大小不超過 64KB 緩衝區上限 [cite: 2026-03-20]
    if (head.rec_size > 65536 || head.rec_size == 0) return EZ_ERR_ALIGN;

    return EZ_SUCCESS;
}