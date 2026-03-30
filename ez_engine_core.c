/* --- [0. 編譯與導出控制] --- */
#define _CRT_SECURE_NO_WARNINGS
#define EZ_ENGINE_EXPORTS   
#define EZ_ENGINE_CORE_C    
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ez_engine.h"
#include "ez_debug.h"

/* --- [1. 外部模組交互作用] --- */
extern s32 _ez_ioring_read(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len);
extern void _ez_idx_bulk_insert(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcvoid buffer, u32 count);
extern s32 _ez_uring_read(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len);
extern s32 _ez_event_read(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len);

/* --- [2. 內部私有原型] --- */
static s32  _ez_internal_verify(EZ_WORKAREA* wa);
static u64  _platform_get_fsize(EZ_WORKAREA* wa);
static s32  _platform_read_sync(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len);
static s32  _platform_write_sync(EZ_WORKAREA* wa, u64 offset, ez_pcvoid buf, u32 len);
static s32 _platform_open(EZ_WORKAREA* wa, ez_pcstr path, ez_bool mount_schema);
static ez_void _platform_file_delete(ez_pcstr path);
static ez_void _platform_close(EZ_WORKAREA* wa);
EZ_API s32 ez_util_file_replace(ez_pcstr path, ez_pcstr tmp_path);
static ez_bool _platform_file_exists(ez_pcstr path);
static ez_void _platform_file_delete(ez_pcstr path);
static s32 _platform_file_rename(ez_pcstr old_p, ez_pcstr new_p);
static s32 _platform_write_sync_tmp(ez_pcstr path, ez_pcvoid buf, u32 len);
static s32 _ez_internal_convert_row(EZ_WORKAREA* wa, u8** raw_values);
static s32 _platform_fsync_raw(ez_pvoid hFile);
static ez_bool _ez_db_normalize_ingress(ez_char* dest, const ez_char* src, u8 type, u8 len);

/* --- [3. 全域數據] --- */
EZ_WORKAREA g_workareas[16]; 
u32 g_current_area = 0;
FILE* g_debug_log_out = NULL;

/* --- [A] 物理轉值矩陣 (Casting Matrix) --- */
typedef ez_void (*EZ_CAST_FUNC)(ez_pchar dest, ez_pcvoid val, u32 len, u32 dec);

/* --- 內部工具：動態取得完美 4K 因數的 Record Size --- */
static u32 _get_aligned_rec_size(u32 raw_data_len) {
    u32 req = raw_data_len + EZ_META_SIZE; 
    if (req <= 128)  return 128;
    if (req <= 256)  return 256;
    if (req <= 512)  return 512;
    if (req <= 1024) return 1024;
    if (req <= 2048) return 2048;
    if (req <= 4096) return 4096;
    return 0; // 超過單頁極限，拒絕建檔
}

static ez_void _cast_num(ez_pchar dest, ez_pcvoid val, u32 len, u32 dec) {
    char fmt[16];
    snprintf(fmt, sizeof(fmt), "%%%d.%df", len, dec);
    snprintf(dest, len + 1, fmt, *(f64*)val); // 這裡對齊 f64 
}

/* [A] 物理轉值矩陣 (Casting Matrix) - 支援 B 型態 */
static ez_void _cast_char(ez_pchar dest, ez_pcvoid val, u32 len, u32 dec) {
    u32 in_len = (u32)strlen((const char*)val);
    u32 cp_len = (in_len > len) ? len : in_len;
    memcpy(dest, val, cp_len);
    if (len > cp_len) memset(dest + cp_len, 0x20, len - cp_len); // 統一填充 0x20
}

static ez_void _cast_bin(ez_pchar dest, ez_pcvoid val, u32 len, u32 dec) {
    if (val) memcpy(dest, val, len); // Binary 物理直達車
    else memset(dest, 0x00, len);    // 空值補 0x00
}

static EZ_CAST_FUNC _get_caster(char type) {
    switch(type) {
        case 'N': return _cast_num;
        case 'B': return _cast_bin;   // 🚀 註冊 Binary 通道
        default:  return _cast_char;  // C, D, L, T 均走字串填充
    }
}

/* [2] 實作物理檢索：不使用假設，直接翻找 Header  */
static EZ_FIELD_NODE* _find_field_physically(EZ_WORKAREA* wa, ez_pcstr fieldname) {
    // metadata_reserve 起點即為 FDT 陣列 
    EZ_FIELD_NODE* fdt = (EZ_FIELD_NODE*)wa->header.fdt_pool;
    
    // 遍歷 128 個可能的欄位槽位 
    for (int i = 0; i < EZ_MAX_FDT_NODES; i++) {
        // 如果名稱開頭是 0，代表 FDT 結束 
        if (fdt[i].name[0] == 0) break;
        
        // 物理名稱比對 
        
        if (strncmp(fdt[i].name, fieldname, 16) == 0) {
            return &fdt[i]; 
        }
    }
    return NULL; // 找不到該欄位
}

/* --- [4. 核心分派器] --- */
static s32 _dispatch_io_read(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len) {
    switch(wa->io.io_mode) {
        case 1: return _ez_ioring_read(wa, offset, buf, len); 
        case 2: return _ez_uring_read(wa, offset, buf, len);  
        case 4: return _ez_event_read(wa, offset, buf, len);  
        default: return _platform_read_sync(wa, offset, buf, len); 
    }
}

/* --- [5. 搜尋邏輯] --- */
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

/* --- [6. 公開 API 實作] --- */
EZ_API EZ_STATUS ez_dbcreate(ez_pcstr path, EZ_FIELD_MAP* map) {
    // 1. 準備 4K 乾淨緩衝 (標頭) 
    EZ_HEADER head;
    memset(&head, 0, sizeof(EZ_HEADER));

    // 2. 填入物理基因 
    head.magic = 0x00464245;       // "EBF\0" 
    head.rec_size = 0; // 128 
    head.data_start_ptr = EZ_DATA_START_PTR;    // 固定 4K 起跑線 
    
    // 3. 序列化 FDT 到 metadata_reserve 
    u32 total_data_len = 0;
    EZ_FIELD_NODE* fdt = (EZ_FIELD_NODE*)head.fdt_pool;
    u32 current_offset = 0;
    
    for (int i = 0; i < EZ_MAX_FDT_NODES && map[i].name[0] != 0; i++) {
        strncpy(fdt[i].name, map[i].name, 16);
        fdt[i].type = map[i].type;
        fdt[i].len  = map[i].len;
        fdt[i].dec  = map[i].dec;
        fdt[i].offset = current_offset;
        
        current_offset += map[i].len;
        total_data_len += map[i].len; 
    }
        
    // 2. 🌟 動態對齊並烙印進 Header
    u32 optimal_size = _get_aligned_rec_size(total_data_len);
    if (optimal_size == 0) return EZ_ERR_SCHEMA; 
    
    head.rec_size = optimal_size;               // 動態 Size (例如 128, 256...)
    head.data_start_ptr = EZ_DATA_START_PTR;    // 固定 4096

    // 4. 物理噴射：建立檔案並寫入 4096 標頭 
    // 這裡調用您已實作好的 _platform_open (需支援 O_CREAT) 與 _platform_write_sync
    EZ_WORKAREA wa = {0};
    if (_platform_open(&wa, path, ez_false) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;
    s32 res = _platform_write_sync(&wa, 0, &head, EZ_HEADER_SIZE);
    _platform_close(&wa);
    
    return res;
}

// 【修正】：核心 API 入口，移除舊參數，完全依賴 4K Header 自動判定 
EZ_API s32 ez_dbuse(ez_pcstr path, EZ_MIGRATE_REPORT* report) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    memset(wa, 0, sizeof(EZ_WORKAREA)); 

    /* [A] 自適應偵測：處理上次中斷的影子檔案 (邏輯維持)  */
    ez_char tmp_path[256];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    if (_platform_file_exists(tmp_path)) {
        if (_platform_file_exists(path)) {
            _platform_file_delete(tmp_path);
        } else {
            _platform_file_rename(tmp_path, path);
        }
    }

    /* [B] 正常開啟流程  */
    if (_platform_open(wa, path, ez_true) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;
    if (_platform_read_sync(wa, 0, &wa->header, 4096) != EZ_SUCCESS) {
        _platform_close(wa);
        return EZ_ERR_IO_ERROR;
    }

    /* [C] 自動化索引掛載：內部化處理 (關鍵補完)  */
    ez_pvoid* h_pool = (ez_pvoid*)wa->_runtime_res; 
    memset(h_pool, 0, 64); // 初始化 8 個插座為空 

    for (int i = 0; i < 8; i++) {
        if (wa->header.inline_tags[i].tag_name[0] != '\0') {
            ez_char edx_path[512];
            /* 物理命名規則：[主檔路徑]_[標籤名].edx */
            snprintf(edx_path, sizeof(edx_path), "%s_%s.edx", path, wa->header.inline_tags[i].tag_name);

            if (_platform_file_exists(edx_path)) {
#ifdef _WIN32
                wchar_t w_edx[MAX_PATH];
                MultiByteToWideChar(CP_UTF8, 0, edx_path, -1, w_edx, MAX_PATH);
                h_pool[i] = (ez_pvoid)CreateFileW(w_edx, GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
#else
                h_pool[i] = (ez_pvoid)(intptr_t)open(edx_path, O_RDWR);
#endif
                // 標記該 Tag 屬於對應 Slot 
                wa->header.inline_tags[i].h_slot = i + 1;
            }
        }
    }

    return _ez_internal_verify(wa); 
}


EZ_API ez_void ez_dbclose_all(ez_void) {
    for(u32 i=0; i<16; i++) _platform_close(&g_workareas[i]);
}

EZ_API s32 ez_dbselect(u32 area) {
    if (area >= 16) return EZ_ERR_INVALID_WA;
    g_current_area = area;
    return EZ_SUCCESS;
}

EZ_API ez_void ez_dbgotop(ez_void) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    wa->current_rec = 1;
    wa->bof = true; wa->eof = false;
}

EZ_API ez_void ez_dbgobottom(ez_void) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    wa->current_rec = wa->total_recs;
    wa->eof = (wa->total_recs == 0);
}

EZ_API s32 ez_dbskip(s32 n) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    s64 target = (s64)wa->current_rec + n;
    if (target < 1) { ez_dbgotop(); return EZ_SUCCESS; }
    if (target > (s64)wa->total_recs) { ez_dbgobottom(); wa->eof = true; return EZ_SUCCESS; }
    wa->current_rec = (u64)target;
    wa->eof = wa->bof = false;
    return EZ_SUCCESS;
}

EZ_API s32 ez_dbseek(ez_pcstr key) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    
    /* [A] 物理毀滅檢查  */
    if (wa->header.magic != 0x00464245) return EZ_ERR_MAGIC;
    if (wa->current_order == 0 || wa->current_order > 8) return EZ_ERR_INVALID_WA;

    EZ_TAG_INFO* tag = &wa->header.inline_tags[wa->current_order - 1];
    if (tag->root_ptr == 0) return EZ_ERR_NOT_FOUND;

    /* [B] 棧空間分配 (消除 malloc 碎片)  */
    // 預留 256B 棧空間，涵蓋 99% 的索引長度需求 
    ez_char stack_buf[256]; 
    ez_char* cmp_ptr = stack_buf;
    ez_bool  is_heap = ez_false;

    // 防禦性邏輯：如果索引長度真的超過 256B，才降級使用 heap
    if (tag->key_len > 256) {
        cmp_ptr = (ez_char*)malloc(tag->key_len);
        if (!cmp_ptr) return EZ_ERR_MALLOC;
        is_heap = ez_true;
    }

    /* [C] 執行二分搜尋  */
    s64 first_idx = _internal_find_first(wa, tag, key, cmp_ptr);

    /* [D] 清理與提貨  */
    if (is_heap) free(cmp_ptr); 

    if (first_idx != -1) {
        wa->found = true;
        wa->current_rec = (u64)first_idx + 1;
        wa->eof = false;
        return EZ_SUCCESS;
    }
    
    wa->found = false;
    ez_dbgobottom(); // 搜尋失敗主動回歸末端，防止資料錯位
    wa->eof = true;
    return EZ_ERR_NOT_FOUND;
}

/* --- [A] 導航與位置指令 (Navigation) --- */

EZ_API u64 ez_db_recno(ez_void) {
    return g_workareas[g_current_area].current_rec; 
}

EZ_API u64 ez_db_lastrec(ez_void) {
    return g_workareas[g_current_area].total_recs; 
}

EZ_API ez_bool ez_db_eof(ez_void) {
    return g_workareas[g_current_area].eof; 
}

EZ_API ez_bool ez_db_bof(ez_void) {
    return g_workareas[g_current_area].bof; 
}

EZ_API ez_bool ez_db_found(ez_void) {
    return g_workareas[g_current_area].found; 
}

EZ_API EZ_STATUS ez_dbgoto(u64 recno) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (recno < 1) { 
        ez_dbgotop(); // 主動校準到第一筆
        return EZ_SUCCESS; 
    }
    if (recno > wa->total_recs) {
        ez_dbgobottom(); // 主動校準到最後一筆
        wa->eof = true; // 明確標記邊界
        return EZ_SUCCESS; 
    }
    wa->current_rec = recno;
    wa->eof = wa->bof = false;
    return EZ_SUCCESS;
}

EZ_API u32 ez_db_recsiz(ez_void) {
    return g_workareas[g_current_area].rec_size; // 固定為 128 
}

EZ_API s32 ez_get_record(ez_pvoid buffer) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (wa->current_rec > wa->total_recs) { wa->eof = ez_true; return EZ_ERR_EOF; }

    // 1. 物理定位：跨距完全動態化
    u64 offset = wa->data_start_ptr + ((wa->current_rec - 1) * (u64)wa->rec_size);
    u32 payload_len = EZ_DATA_SIZE_BY(wa);

    // 2. 物理噴射讀取：使用 4K 棧緩衝，應對 128~4096 的任何變動
    u8 rec_buf[EZ_MAX_RECORD_SIZE]; 
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;

    if (_dispatch_io_read(wa, offset, rec_buf, wa->rec_size) == EZ_SUCCESS) {
        // 3. 物理指紋校驗：(wa->rec_size - 8) 全紀錄保護
        if (ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa)) != p_rec->_hash_key) {
            err_log("Hash Verify Failed at RecNo %llu", wa->current_rec);
            return EZ_ERR_VERIFY;
        }
        
        // 4. 直接提貨：不再管那個裝不下的 catch_pool，直接把淨資料交給使用者
        memcpy(buffer, p_rec->data, payload_len); 
        
        wa->current_rec++;
        return EZ_SUCCESS;
    }
    return EZ_ERR_IO_ERROR;
}

EZ_API s32 ez_dbappend(ez_pcvoid buffer, u32 count) {
    if (count == 0 || buffer == NULL) return EZ_SUCCESS;
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (!wa->io.hFile) return EZ_ERR_INVALID_WA;

    /* [A] 物理定位：動態跨距計算 (核心修正) */
    // 之前是 wa->total_recs * 128，現在必須乘上 wa->rec_size
    u64 offset = wa->data_start_ptr + (wa->total_recs * (u64)wa->rec_size);
    u32 total_bytes = count * wa->rec_size;

    /* [B] 物理指紋重鑄 (確保每一筆紀錄都鎖死 RowID) */
    // 假設 buffer 傳入的是多筆連續的 EZ_RECORD 數據塊
    EZ_RECORD* p_batch = (EZ_RECORD*)buffer;
    for (u32 i = 0; i < count; i++) {
        EZ_RECORD* p_rec = (EZ_RECORD*)((u8*)buffer + (i * wa->rec_size));
        
        // 1. 強制更新 RowID，確保邏輯連續性
        p_rec->_row_id = wa->total_recs + 1 + i;
        
        // 🌟 新增：烙印唯一時間戳 (高位秒數 + 低位序號防碰撞)
        // p_rec->_timestamp = ((u64)time(NULL) << 32) | i; 
        // 改為不依賴 time 也可以處理唯一行碰撞的問題 因為 row_id 不會碰到
        p_rec->_timestamp = 0; 
        
        // ✅ 修正：加上 wa，並使用統一巨集
        p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
    }

    /* [C] 🚀 物理寫入：調用您的 _platform_write_raw 執行非同步/同步噴射 */
    if (_platform_write_raw(wa->io.hFile, offset, buffer, total_bytes) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }

    /* [D] 索引廣播同步 (edx 連動) */
    ez_pvoid* h_pool = (ez_pvoid*)wa->_runtime_res; 
    for (int i = 0; i < 8; i++) {
        if (wa->header.inline_tags[i].tag_name[0] != '\0' && wa->header.inline_tags[i].root_ptr != 0) {
            // 這裡 _ez_idx_bulk_insert 內部也需要支援 wa->rec_size 的步進 (下文修正)
            _ez_idx_bulk_insert(wa, &wa->header.inline_tags[i], buffer, count);
        }
    }

    /* [E] 狀態更新與 Page 0 髒標記 */
    wa->total_recs += count;
    wa->header.total_records = wa->total_recs;
    wa->header.flags |= 0x01; // 標記為 Dirty，等待 ez_dbcommit 刷新 Page 0

    return EZ_SUCCESS;
}

/* --- [E] 結構變更與自動遷移核心 (Alter & Migrate)  --- */
/* * 物理策略：判定新舊結構差異，必要時啟動影子寫入重組。
 * * path: 原始 .ebf 檔案路徑
 * * new_map: Flutter 傳入的新欄位定義陣列
 * * report: 用於回傳遷移進度的報告結構
 */
EZ_API EZ_STATUS ez_dbalter(ez_pcstr path, EZ_FIELD_MAP* new_map, EZ_MIGRATE_REPORT* report) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_INVALID_WA;

    /* 1. 物理比對：判定是否涉及位移、長度或型別變動  */
    ez_bool need_reconstruct = ez_false;
    u32 new_count = 0;
    u32 new_total_len = 0;

    for (int i = 0; i < EZ_MAX_FDT_NODES && new_map[i].name[0] != 0; i++) {
        EZ_FIELD_NODE* old_f = _find_field_physically(wa, new_map[i].name);
        
        // 判定：如果是新欄位、長度改變、或型別改變 -> 標記必須物理重組 
        if (!old_f || old_f->len != new_map[i].len || old_f->type != new_map[i].type) {
            need_reconstruct = ez_true;
        }
        new_total_len += new_map[i].len;
        new_count++;
    }

    // 判定：若欄位總數減少（刪除欄位），也必須重組 
    if (new_count != wa->header.field_count) need_reconstruct = ez_true;
    // 判定長度有沒有溢位
    if (new_total_len > EZ_DATA_SIZE_BY(wa)) return EZ_ERR_SCHEMA;

    /* 2. 在記憶體中預先構建新的 Header 結構  */
    // 無論是否重組，我們都先更新 wa->header 以反映新結構
    u32 current_offset = 0;
    memset(wa->header.fdt_pool, 0, EZ_FDT_POOL_SIZE);
    for (u32 i = 0; i < new_count; i++) {
        EZ_FIELD_NODE* f = &wa->header.fdt_pool[i];
        strncpy((char*)f->name, new_map[i].name, 16);
        f->type = (u8)new_map[i].type;
        f->len  = new_map[i].len;
        f->dec  = new_map[i].dec;
        f->offset = current_offset;
        current_offset += f->len;
    }
    wa->header.field_count = new_count;
    wa->header.flags |= 0x01; // 標記為 Dirty

    /* 3. 執行分支策略  */
    if (!need_reconstruct) {
        /* [輕量模式]：僅修改名稱，直接刷新 Page 0 即可  */
        dbg_print("ez_dbalter: Light-mode (Header update only)");
        return ez_dbcommit(); 
    } else {
        /* [重量模式]：啟動影子寫入遷移  */
        dbg_print("ez_dbalter: Heavy-mode (Physical reconstruction triggered)");
        // 呼叫您剛才替換好的完整版 ez_db_reconstruct
        return ez_db_reconstruct(path, report); 
    }
}

/* 物理重建：原子化遷移與型態洗牌  */
/* --- [物理重建：原子化遷移、型態洗牌與 0x20 填充]  --- */
/* 物理重建：原子化遷移、型態洗牌、白名單過濾與 0x20 填充 */
EZ_API s32 ez_db_reconstruct(ez_pcstr path, EZ_MIGRATE_REPORT* report) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_INVALID_WA;

    // [1] 準備影子檔案路徑 (.tmp)
    char tmp_path[256];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);

    // [2] 備份舊結構與舊 Stride (非常關鍵，這是讀取偏移的依據)
    EZ_FIELD_NODE old_fdt[EZ_MAX_FDT_NODES];
    u32 old_count = wa->header.field_count;
    u32 old_stride = wa->rec_size; // 可能是 128
    memcpy(old_fdt, wa->header.fdt_pool, sizeof(old_fdt));

    // [3] 建立影子檔案並寫入新 Header (wa->header 此時應已更新為新 rec_size)
    // 這裡我們使用建檔模式開啟 tmp，不掛載
    EZ_WORKAREA tmp_wa = {0};
    if (_platform_open(&tmp_wa, tmp_path, ez_false) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;
    
    if (_platform_write_sync(&tmp_wa, 0, &wa->header, EZ_PAGE_SIZE) != EZ_SUCCESS) {
        _platform_close(&tmp_wa);
        return EZ_ERR_IO_ERROR;
    }

    // [4] 數據遷移大循環
    for (u64 i = 1; i <= wa->total_recs; i++) {
        // A. 讀取舊紀錄 (使用 old_stride)
        u8 old_buf[EZ_MAX_RECORD_SIZE]; // 棧防禦
        u64 old_offset = wa->data_start_ptr + (i - 1) * (u64)old_stride;
        if (_platform_read_sync(wa, old_offset, old_buf, old_stride) != EZ_SUCCESS) continue;

        EZ_RECORD* p_old = (EZ_RECORD*)old_buf;

        // B. 物理初始化新紀錄 (使用新 wa->rec_size)
        u8 new_buf[EZ_MAX_RECORD_SIZE];
        memset(new_buf, 0x20, wa->rec_size); // 🌟 預填 0x20，保證底色純淨
        
        EZ_RECORD* p_new = (EZ_RECORD*)new_buf;
        p_new->_row_id = i; 
        p_new->_timestamp = p_old->_timestamp;

        // C. 欄位對撞與物理搬運
        for (u32 j = 0; j < wa->header.field_count; j++) {
            EZ_FIELD_NODE* new_f = &wa->header.fdt_pool[j];
            
            for (u32 k = 0; k < old_count; k++) {
                if (strncmp((char*)new_f->name, (char*)old_fdt[k].name, 16) == 0) {
                    
                    // 🌟 物理防火牆：白名單過濾
                    ez_char clean_tmp[EZ_MAX_RECORD_SIZE];
                    memset(clean_tmp, 0x20, new_f->len);
                    
                    // 從舊偏移提取 -> 過濾
                    _ez_db_normalize_ingress(clean_tmp, (ez_pcstr)(p_old->data + old_fdt[k].offset), new_f->type, new_f->len);

                    // 🌟 物理定位：寫入新偏移
                    u8* dest = (u8*)p_new->data + new_f->offset;
                    _get_caster(new_f->type)((char*)dest, clean_tmp, new_f->len, new_f->dec);
                    break;
                }
            }
        }

        // D. 重新生成新 Stride 的 120B+ 物理指紋
        p_new->_hash_key = ez_util_compute_hash(wa, &p_new->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));

        // E. 寫入影子檔案
        u64 new_offset = wa->data_start_ptr + (i - 1) * (u64)wa->rec_size;
        _platform_write_sync(&tmp_wa, new_offset, new_buf, wa->rec_size);

        if (report && i % 100 == 0) report->recovered_recs = i;
    }

    // [5] 原子提交
    _platform_close(&tmp_wa);
    _platform_close(wa);

    s32 res = ez_util_file_replace(path, tmp_path);
    
    // 重新掛載新檔案
    if (res == EZ_SUCCESS) {
        ez_dbuse(path, report);
    }
    
    return res;
}

EZ_API s32 ez_dbcommit(ez_void) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (!(wa->header.flags & 0x01)) return EZ_SUCCESS;

    // 1. 刷新 4K 標頭 (.ebf Page 0) 
    if (_platform_write_raw(wa->io.hFile, 0, &wa->header, EZ_HEADER_SIZE) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }

    // 2. 廣播式物理刷新：遍歷所有 Tag 關聯的獨立 Handle 
    ez_pvoid* h_pool = (ez_pvoid*)wa->_runtime_res; // 隱藏在 runtime 區的 Handle 池 
    for (int i = 0; i < 8; i++) {
        u32 slot = wa->header.inline_tags[i].h_slot;
        // 如果該 Tag 有獨立檔案 (slot > 0) 且 Handle 有效 
        if (slot > 0 && slot <= 8 && h_pool[slot-1]) {
            _platform_fsync_raw(h_pool[slot-1]); // 執行物理刷新 
        }
    }

    // 3. 補尾刀：刷新「當前作用中」但可能不在 pool 裡的 hIndex 
    // 這樣可以兼容舊有的單一索引模式 
    if (wa->io.hIndex) {
        _platform_fsync_raw(wa->io.hIndex); 
    }

    // 4. 最終防線：主資料檔落盤 
    if (_platform_fsync_raw(wa->io.hFile) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }

    wa->header.flags &= ~0x01; // 關閉髒標記 
    return EZ_SUCCESS;
}

/* 為了代碼整潔，建議增加一個內部封裝  */
static s32 _platform_fsync_raw(ez_pvoid hFile) {
    if (!hFile || hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_SUCCESS;
#ifdef _WIN32
    return FlushFileBuffers((HANDLE)hFile) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
#else
    return (fsync((int)(intptr_t)hFile) == 0) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
#endif
}

/* --- [B] 刪除與壓縮指令 (Maintenance) --- */
EZ_API EZ_STATUS ez_dbdelete(ez_void) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (wa->total_recs == 0) return EZ_SUCCESS;

    // 1. 🌟 物理定位：動態跨距計算
    u64 offset = wa->data_start_ptr + ((wa->current_rec - 1) * (u64)wa->rec_size);
    
    // 2. 🌟 棧防禦：廢除 EZ_RECORD rec，防止寬表溢位
    u8 rec_buf[EZ_MAX_RECORD_SIZE];
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;
    
    if (_platform_read_sync(wa, offset, rec_buf, wa->rec_size) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }
    
    // 3. 執行邏輯刪除標記 (MSB = 1)
    p_rec->_row_id |= 0x8000000000000000ULL; 
    
    // 4. 🌟 重鑄指紋：因為 RowID 變了，Hash 必須重新計算
    p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
    
    // 5. 寫回磁碟
    return _platform_write_sync(wa, offset, rec_buf, wa->rec_size);
}

/* --- [B] 刪除與壓縮指令 (Maintenance) --- */
EZ_API EZ_STATUS ez_dbpack(ez_pcstr path) {
    EZ_MIGRATE_REPORT report = {0};
    // Pack 本質就是一次物理重組，必須傳入正確的 path 
    return ez_db_reconstruct(path, &report);
}

/* --- [C] 索引設定 (Indexing) --- */

EZ_API EZ_STATUS ez_dbsetorder(u32 order) {
    if (order > 8) return EZ_ERR_INVALID_WA;
    g_workareas[g_current_area].current_order = order;
    return EZ_SUCCESS;
}

EZ_API s32 ez_dbreplace(ez_pcstr fieldname, ez_pcvoid val) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (wa->eof || wa->total_recs == 0) return EZ_ERR_EOF;

    EZ_FIELD_NODE* f = _find_field_physically(wa, fieldname);
    if (!f) return EZ_ERR_SCHEMA;

    /* --- [1. 前置攔截：白名單反應] --- */
    ez_char clean_buf[64]; // 數值或字串過濾後的乾淨原料
    if (!_ez_db_normalize_ingress(clean_buf, (ez_pcstr)val, f->type, f->len)) {
        return EZ_ERR_PARAM; // 資料完全不合規，拒絕後續所有動作
    }

    /* --- [2. 物理讀取與紅線檢查] --- */    
    u64 pos = wa->data_start_ptr + ((wa->current_rec - 1) * (u64)wa->rec_size);
    u8 rec_buf[EZ_MAX_RECORD_SIZE]; 
    EZ_RECORD* p_disk = (EZ_RECORD*)rec_buf;
    if (_platform_read_sync(wa, pos, rec_buf, wa->rec_size) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;

    // 物理指紋校驗：確保舊資料沒壞
    u64 current_hash = ez_util_compute_hash(wa, &p_disk->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));    
    if (p_disk->_hash_key != current_hash) {
        err_log("Physical Guard: Corrupt record at %llu", wa->current_rec);
        return EZ_ERR_VERIFY; 
    }

    /* --- [3. 物理定位與格式化轉值] --- */
    // A. 取得轉值器
    EZ_CAST_FUNC caster = _get_caster(f->type);
    
    // B. 【絕對關鍵行】：計算物理寫入地址 (dest)
    // data 起點 + FDT 位移，這行就是您擔心的定位！
    u8* dest = (u8*)p_disk->data + f->offset; 

    // C. 執行修改：使用「洗乾淨」的 clean_buf 取代原始 val
    caster((u8*)dest, clean_buf, f->len, f->dec);

    // D. 重新計算新指紋
    p_disk->_hash_key = ez_util_compute_hash(wa, &p_disk->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));

    /* --- [4. 物理寫入：原子更新] --- */
    return _platform_write_sync(wa, pos, rec_buf, wa->rec_size);
}

EZ_API s32 ez_dbfield_get(ez_pcstr fieldname, ez_pvoid out_buf) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    
    // 1. 查找欄位物理位移 (Offset)
    EZ_FIELD_NODE* f = _find_field_physically(wa, fieldname);
    if (!f) return EZ_ERR_SCHEMA;

    // 2. 🌟 物理定位：動態 Stride 計算 (使用 u64 確保 4GB+ 檔案不溢位)
    u64 pos = wa->data_start_ptr + ((wa->current_rec - 1) * (u64)wa->rec_size);
    
    // 3. 🌟 棧防禦：使用 4K 緩衝區，廢除舊的 EZ_RECORD rec
    u8 rec_buf[EZ_MAX_RECORD_SIZE]; 
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;
    
    // 4. 執行讀取 (直接傳入 rec_buf)
    if (_platform_read_sync(wa, pos, rec_buf, wa->rec_size) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }

    // 5. 🌟 縱向映射：從 104B+ 數據區精確複製欄位長度
    memcpy(out_buf, p_rec->data + f->offset, f->len);
    
    return EZ_SUCCESS;
}

/* --- [7. 物理層實作] --- */
/* --- [7. 物理層實作：支援異步噴射與併發模式] --- */
/* --- [7. 物理層實作：全系統統一非同步控點] --- */
static s32 _platform_open(EZ_WORKAREA* wa, ez_pcstr path, ez_bool mount_schema) {
#ifdef _WIN32
    wchar_t wpath[MAX_PATH];
    MultiByteToWideChar(CP_UTF8, 0, (LPCSTR)path, -1, wpath, MAX_PATH); 

    // 🌟 核心邏輯：根據 mount_schema 決定創立或開啟，但「物理標籤」必須一致
    DWORD dwCreation = mount_schema ? OPEN_EXISTING : CREATE_ALWAYS;

    // 🛑 關鍵：全系統統一加上 FILE_FLAG_OVERLAPPED
    // 這樣你 ez_engine_io.c 裡的 ReadFileEx 才能在任何 WorkArea 奏效
    wa->io.hFile = (ez_pvoid)CreateFileW(
        wpath, 
        GENERIC_READ | GENERIC_WRITE, 
        FILE_SHARE_READ | FILE_SHARE_WRITE, // 允許併發
        NULL, 
        dwCreation, 
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, // 🚀 統一非同步標籤
        NULL
    );

    if (wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_NOT_FOUND;
#else
    // Linux / Android：全系統統一 O_DIRECT (需搭配你的 4K 對齊 Buffer)
    int flags = O_RDWR | O_DIRECT; 
    if (!mount_schema) flags |= (O_CREAT | O_TRUNC);
    
    wa->io.hFile = (ez_pvoid)(intptr_t)open((const char*)path, flags, 0644);    
    if ((intptr_t)wa->io.hFile == -1) {
        // 降級防線：若系統暫不支援 O_DIRECT 則退回普通 O_RDWR
        flags &= ~O_DIRECT;
        wa->io.hFile = (ez_pvoid)(intptr_t)open((const char*)path, flags, 0644);
        if ((intptr_t)wa->io.hFile == -1) return EZ_ERR_NOT_FOUND;
    }
#endif

    // 只有在 mount_schema 為真時，才去跑 Header 驗證 (避免 dbcreate 時讀到空內容)
    if (!mount_schema) return EZ_SUCCESS;
    return _ez_internal_verify(wa); 
}

static u64 _platform_get_fsize(EZ_WORKAREA* wa) {
#ifdef _WIN32
    LARGE_INTEGER li;
    return GetFileSizeEx((HANDLE)wa->io.hFile, &li) ? (u64)li.QuadPart : 0;
#else
    struct stat st;
    return (fstat((s32)(intptr_t)wa->io.hFile, &st) == 0) ? (u64)st.st_size : 0;
#endif
}

/* --- [7.X 物理層實作：資源安全釋放] --- */
static ez_void _platform_close(EZ_WORKAREA* wa) {
    if (!wa) return;

    // 1. 關閉主資料檔 (ebf)
    if (wa->io.hFile) {
#ifdef _WIN32
        if (wa->io.hFile != (ez_pvoid)INVALID_HANDLE_VALUE) CloseHandle((HANDLE)wa->io.hFile);
#else
        if ((intptr_t)wa->io.hFile != -1) close((int)(intptr_t)wa->io.hFile);
#endif
        wa->io.hFile = NULL;
    }

    // 2. 關閉獨立掛載的索引檔 (edx) - 隱藏在 runtime 池中
    ez_pvoid* h_pool = (ez_pvoid*)wa->_runtime_res;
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

    // 3. 關閉舊版單一索引控點 (向下相容防禦)
    if (wa->io.hIndex) {
#ifdef _WIN32
        if (wa->io.hIndex != (ez_pvoid)INVALID_HANDLE_VALUE) CloseHandle((HANDLE)wa->io.hIndex);
#else
        if ((intptr_t)wa->io.hIndex != -1) close((int)(intptr_t)wa->io.hIndex);
#endif
        wa->io.hIndex = NULL;
    }
}

static s32 _ez_internal_verify(EZ_WORKAREA* wa) {
    if (wa->header.magic != 0x00464245) return EZ_ERR_MAGIC;
    
    // 【關鍵修復】：在這裡正確賦值 data_start_ptr，解決未定義問題 
    memset(wa->catch_pool, 0, sizeof(wa->catch_pool));
    wa->data_start_ptr = wa->header.data_start_ptr; 
    if (wa->data_start_ptr == 0) wa->data_start_ptr = EZ_DATA_START_PTR; // 預設 4K 防禦 
    
    u64 expected = wa->data_start_ptr + (wa->header.total_records * wa->rec_size);
    if (_platform_get_fsize(wa) < expected) return EZ_ERR_ALIGN;
    
    wa->total_recs = wa->header.total_records;
    // 原本：wa->rec_size = 128;
    // 🌟 改為讀取 Header 烙印
    wa->rec_size = wa->header.rec_size; 
    if (wa->rec_size == 0) wa->rec_size = 128; // 舊檔防禦    
    wa->current_rec = 1;
    return EZ_SUCCESS;
}

static s32 _platform_read_sync(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len) {
#ifdef _WIN32
    DWORD rb = 0; OVERLAPPED ov = {0};
    ov.Offset = (DWORD)offset; ov.OffsetHigh = (DWORD)(offset >> 32);
    if (ReadFile((HANDLE)wa->io.hFile, buf, len, &rb, &ov) || GetLastError() == ERROR_IO_PENDING) {
        if (GetOverlappedResult((HANDLE)wa->io.hFile, &ov, &rb, TRUE)) return EZ_SUCCESS;
    }
#else
    if (pread((s32)(intptr_t)wa->io.hFile, buf, len, (off_t)offset) == (ssize_t)len) return EZ_SUCCESS;
#endif
    return EZ_ERR_IO_ERROR;
}

s32 _platform_write_sync(EZ_WORKAREA* wa, u64 offset, ez_pcvoid buf, u32 len) {
#ifdef _WIN32
    DWORD wb = 0; OVERLAPPED ov = {0};
    ov.Offset = (DWORD)offset; ov.OffsetHigh = (DWORD)(offset >> 32);
    if (WriteFile((HANDLE)wa->io.hFile, buf, len, &wb, &ov) || GetLastError() == ERROR_IO_PENDING) {
        if (GetOverlappedResult((HANDLE)wa->io.hFile, &ov, &wb, TRUE)) return EZ_SUCCESS;
    }
#else
    if (pwrite((s32)(intptr_t)wa->io.hFile, buf, len, (off_t)offset) == (ssize_t)len) return EZ_SUCCESS;
#endif
    return EZ_ERR_IO_ERROR;
}

/* --- [修改：變更為非 static 並允許指定 hFile] --- */
EZ_API s32 _platform_write_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len) {
#ifdef _WIN32
    DWORD wb = 0; OVERLAPPED ov = {0};
    ov.Offset = (DWORD)offset; ov.OffsetHigh = (DWORD)(offset >> 32);
    if (WriteFile((HANDLE)hFile, buf, len, &wb, &ov) || GetLastError() == ERROR_IO_PENDING) {
        if (GetOverlappedResult((HANDLE)hFile, &ov, &wb, TRUE)) return EZ_SUCCESS;
    }
#else
    if (pwrite((s32)(intptr_t)hFile, buf, len, (off_t)offset) == (ssize_t)len) return EZ_SUCCESS;
#endif
    return EZ_ERR_IO_ERROR;
}

/* --- [7.1 影子檔案寫入：專供 reconstruct 使用] --- */
static s32 _platform_write_sync_tmp(ez_pcstr path, ez_pcvoid buf, u32 len) {
    // 影子寫入必須使用 O_APPEND 或 CREATE_ALWAYS 確保數據持續增長 
#ifdef _WIN32
    HANDLE hTmp = CreateFileA((LPCSTR)path, GENERIC_WRITE, 0, NULL, 
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hTmp == INVALID_HANDLE_VALUE) return EZ_ERR_IO_ERROR;
    
    // 移動到檔案末尾執行 Append 
    SetFilePointer(hTmp, 0, NULL, FILE_END);
    DWORD wb = 0;
    WriteFile(hTmp, buf, len, &wb, NULL);
    CloseHandle(hTmp);
    return (wb == len) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
#else
    // Linux/Mobile 端：使用 O_APPEND 確保原子寫入末端 
    int fd = open((const char*)path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd == -1) return EZ_ERR_IO_ERROR;
    ss32 res = write(fd, buf, len);
    close(fd);
    return (res == (ssize_t)len) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
#endif
}

/* --- [7.2 原子替換：Transaction 的最後一哩路] --- */
EZ_API s32 ez_util_file_replace(ez_pcstr path, ez_pcstr tmp_path) {
#ifdef _WIN32
    // 使用 Windows 原生原子替換，確保 path 若存在會被安全覆蓋 
    if (MoveFileExA((LPCSTR)tmp_path, (LPCSTR)path, MOVEFILE_REPLACE_EXISTING)) {
        return EZ_SUCCESS;
    }
#else
    // POSIX 標準下，rename 已存在的檔案是原子操作 
    if (rename((const char*)tmp_path, (const char*)path) == 0) {
        return EZ_SUCCESS;
    }
#endif
    return EZ_ERR_IO_ERROR;
}

/* --- [7.3 輔助工具：自適應恢復所需] --- */
static ez_bool _platform_file_exists(ez_pcstr path) {
#ifdef _WIN32
    return GetFileAttributesA((LPCSTR)path) != INVALID_FILE_ATTRIBUTES; 
#else
    return access((const char*)path, F_OK) == 0;
#endif
}

static ez_void _platform_file_delete(ez_pcstr path) {
#ifdef _WIN32
    DeleteFileA((LPCSTR)path);
#else
    unlink((const char*)path);
#endif
}

static s32 _platform_file_rename(ez_pcstr old_p, ez_pcstr new_p) {
    return ez_util_file_replace(new_p, old_p); // 統一調用原子替換 
}

/* --- [內部物理轉換：將外部陣列轉為 128B 規範紀錄] --- */
/* * 物理策略：使用 0x20 (Space) 填充。
 * 理由：確保 104B 數據區在磁碟上實體分配，並支援固定長度的高速 memcmp 比對。
 */
static s32 _ez_internal_convert_row(EZ_WORKAREA* wa, u8** raw_values) {
    if (!wa || !raw_values) return EZ_ERR_PARAM;

    // [樑柱 1] 物理定位：取得當前紀錄指標
    EZ_RECORD* p_rec = (EZ_RECORD*)(wa->current_rec); 

    // [樑柱 2] 物理初始化：數據區預填 0x20
    memset(p_rec->data, 0x20, EZ_DATA_SIZE_BY(wa));
    u32 rec_size = wa->rec_size;
    for (u32 i = 0; i < wa->header.field_count; i++) {
        EZ_FIELD_NODE* f = &wa->header.fdt_pool[i];       
        
        // --- [這就是您強調的關鍵行：絕對不可省略的物理位移計算] ---
        u8* dest = (u8*)p_rec->data + f->offset; 
        // -----------------------------------------------------

        // [反應點 A] 入口白名單過濾：洗掉引號、逗號
        ez_char clean_tmp[EZ_MAX_RECORD_SIZE];
        memset(clean_tmp, 0x20, rec_size);
        if (!_ez_db_normalize_ingress(clean_tmp, (const ez_char*)raw_values[i], f->type, f->len)) {
            return EZ_ERR_PARAM; // 資料不合格，整筆攔截
        }
        
        // [反應點 B] 合格後才執行轉值與格式化 (如 N 轉為 %.2f 形式的字串)
        EZ_CAST_FUNC caster = _get_caster(f->type);
        caster((char*)dest, clean_tmp, f->len, f->dec); 
    }

    // [樑柱 3] 生成 120B 物理指紋
    p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));

    return EZ_SUCCESS;
}

/* --- [ez_engine_core.c] 新增：物理索引掛載器 --- */
EZ_API s32 ez_db_mount_index(ez_pcstr edx_path, u32 slot_id) {
    // 檢查槽位是否在 1-8 之間 (對應 inline_tags[8])
    if (slot_id < 1 || slot_id > 8) return EZ_ERR_PARAM;
    
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_INVALID_WA;

    ez_pvoid hIdx = NULL;

    // 1. 物理開啟索引檔 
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

    // 2. 存入你剛擴展到 64B 的 _runtime_res 緩衝池 
    // 這裡我們把 _runtime_res 當成 ez_pvoid 陣列使用
    ez_pvoid* h_pool = (ez_pvoid*)wa->_runtime_res;
    h_pool[slot_id - 1] = hIdx;

    // 3. 確保 Header 裡的 Tag 知道自己屬於哪個 Slot 
    wa->header.inline_tags[slot_id - 1].h_slot = slot_id;
    wa->header.flags |= 0x01; // 標記 Dirty，讓 commit 能把 h_slot 存進 Page 0 

    dbg_print("Index Mounted: %s -> Slot %u", edx_path, slot_id);
    return EZ_SUCCESS;
}

/**
 * ez_db_get_record_vector (全系統型態統一與 UTF-8 安全版)
 * @param out_struct_array : 結構體陣列指標 (如 EZ_DAILY_TABLE*)
 * @param p_count          : [In] 請求筆數 / [Out] 實際成功映射筆數 (By Reference)
 * @param struct_size      : 使用者結構體的單一長度 (sizeof)
 * @param strip_str        : 是否執行字串 0x20 剝離 (UTF-8 安全)
 */
EZ_API s32 ez_db_get_record_vector(ez_pvoid out_struct_array, u32* p_count, u32 struct_size, ez_bool strip_str) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area]; // 使用 ez_def.h 定義的 EZ_WORKAREA
    u32 requested = *p_count;
    u32 completed = 0;
    u8* current_ptr = (u8*)out_struct_array;
    s32 status = EZ_SUCCESS;

    for (u32 i = 0; i < requested; i++) {
        // 1. 物理紅線與 EOF 檢查
        if (wa->current_rec > wa->total_recs) {
            wa->eof = ez_true; // 使用 ez_def.h 的 ez_true
            status = EZ_ERR_EOF;
            break; 
        }
        
        // 2. 橫向物理讀取 (取得純淨 Payload)
        // 🌟 修正：直接宣告最大純淨緩衝區，不使用 EZ_RECORD
        u8 payload_buf[EZ_MAX_RECORD_SIZE]; 
        status = ez_get_record(payload_buf);
        if (status != EZ_SUCCESS) break;

        // 3. 縱向向量映射：依據 FDT 地圖進行橫向填充
        EZ_FIELD_NODE* fdt = (EZ_FIELD_NODE*)wa->header.fdt_pool;
        u32 struct_offset = 0; 

        for (u32 f_idx = 0; f_idx < wa->header.field_count; f_idx++) {
            EZ_FIELD_NODE* f = &fdt[f_idx];
            
            if (f->type == 'N') {
                // 🌟 修正：為 atof 準備一個有 \0 結尾的安全緩衝區 不然 它會溢位
                ez_char tmp_num[64] = {0}; 
                u32 copy_len = (f->len < sizeof(tmp_num) - 1) ? f->len : (sizeof(tmp_num) - 1);
                memcpy(tmp_num, payload_buf + f->offset, copy_len);
                
                f64 val = atof(tmp_num); 
                memcpy(current_ptr + struct_offset, &val, sizeof(f64));
                struct_offset += sizeof(f64);
            } else if (f->type == 'L') {
                // 🌟 布林映射：'T' 轉為 1, 其餘為 0
                u8 b_val = (payload_buf[f->offset] == 'T') ? 1 : 0;
                memcpy(current_ptr + struct_offset, &b_val, sizeof(u8));
                struct_offset += sizeof(u8);
            } else if (f->type == 'B') {
                // 🌟 Binary：原封不動搬運 (不允許 strip_str)
                memcpy(current_ptr + struct_offset, payload_buf + f->offset, f->len);
                struct_offset += f->len;
            } else {
                // 🌟 C, D, T：全字串處理 (不壓縮，ISO 格式直接透傳)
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
        current_ptr += struct_size; // 依據使用者傳入的 sizeof 步進
    }

    *p_count = completed; // By reference 回傳實際筆數
    return (completed > 0) ? EZ_SUCCESS : status;
}

/**
 * _ez_db_normalize_ingress (內部防禦型過濾)
 * @return ez_bool : ez_true 代表合格(含自動清洗後合格), ez_false 代表完全不符格式
 */
static ez_bool _ez_db_normalize_ingress(ez_char* dest, const ez_char* src, u8 type, u8 len) {
    ez_char temp[EZ_MAX_RECORD_SIZE] = {0};
    u32 t_idx = 0;
    ez_bool is_valid = ez_true;

    if (src == NULL) {
        memset(dest, (type == 'B') ? 0x00 : 0x20, len);
        return ez_true;
    }

    if (type == 'B') {
        memcpy(dest, src, len); // Binary 絕對放行
        return ez_true;
    }

    if (type == 'D' || type == 'T') {
        u8 digit_count = 0;
        for (u32 i = 0; src[i] != '\0' && t_idx < (u32)len; i++) {
            ez_char c = src[i];
            // ISO 白名單：數字, -, /, :, 空格, .
            if ((c >= '0' && c <= '9') || c == '-' || c == '/' || c == ':' || c == ' ' || c == '.') {
                temp[t_idx++] = c;
                if (c >= '0' && c <= '9') digit_count++;
            }
        }
        // 結構校驗：Date 須 8 碼，Time 須 14 碼
        if (digit_count > 0) {
            if (type == 'D' && digit_count != 8) is_valid = ez_false;
            if (type == 'T' && digit_count != 14) is_valid = ez_false;
        }
    } else if (type == 'N') {
        // --- [數值白名單過濾：0-9, '.', '-'] ---
        ez_bool has_dot = ez_false;
        u32 src_len = (u32)strlen(src);
        
        for (u32 i = 0; src[i] != '\0' && t_idx < (u32)len; i++) {
            ez_char c = src[i];
            // 只允許白名單字元進入
            if (c >= '0' && c <= '9') {
                temp[t_idx++] = c;
            } else if (c == '.' && !has_dot) {
                temp[t_idx++] = c;
                has_dot = ez_true;
            } else if (c == '-' && t_idx == 0) {
                temp[t_idx++] = c;
            }
            // 其餘字元如 ",", "$", "\"", "(", " " 一律自動過濾 (內部消化)
        }

        // 【防禦反應】：如果輸入不為空，但過濾後完全沒有合法數字，判定為失敗
        if (t_idx == 0 && src_len > 0) {
            // 檢查是否全為空白，若全為空白則視為 0 (容錯)，否則視為非法格式
            ez_bool all_space = ez_true;
            for(u32 j=0; j<src_len; j++) if(src[j] != ' ') { all_space = ez_false; break; }
            if (!all_space) is_valid = ez_false; 
        }
    } else {
        // --- [字串型態：UTF-8 安全脫殼] ---
        u32 s_idx = 0;
        while (src[s_idx] != '\0' && t_idx < (u32)len) {
            // 自動移除雙引號，但保持內部 UTF-8 編碼完整性
            if (src[s_idx] != '"') {
                temp[t_idx++] = src[s_idx];
            }
            s_idx++;
        }
    }

    // 物理格式化：左對齊，剩餘空間填補 0x20
    memset(dest, 0x20, len);
    if (t_idx > 0) {
        memcpy(dest, temp, t_idx);
    }

    return is_valid;
}