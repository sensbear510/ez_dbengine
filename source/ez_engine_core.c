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
extern u64 _ez_internal_compute_fdt_hash(EZ_WORKAREA* wa);
extern u64 _ez_internal_compute_fdt_hash_from_header(const EZ_HEADER* hdr);

/* --- [2. 內部私有原型] --- */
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
static ez_void _platform_file_delete(ez_pcstr path);
static s32 _platform_file_rename(ez_pcstr old_p, ez_pcstr new_p);
static s32 _platform_write_sync_tmp(ez_pcstr path, ez_pcvoid buf, u32 len);
static s32 _platform_fsync_raw(ez_pvoid hFile);
static ez_bool _ez_db_field_auditor(ez_char* dest, const ez_char* src, u8 type, u8 len);
static s32 _ez_sys_field_audit(u8* field_ptr, EZ_FIELD_NODE* f);
static s32 _ez_is_valid_logical_char(u8 c);
static s32 _ez_is_valid_date_format(u8* ptr, u32 len);
static s32 _ez_contains_alpha(u8* ptr, u32 len);

/* --- [3. 全域數據] --- */

EZ_WORKAREA g_workareas[MAX_WORKAREAS]; 
static EZ_WORKTABLE g_handle_map[MAX_WORKAREAS];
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
    (void)dec; // 顯式消除未使用參數的警告
    u32 in_len = (u32)strlen((ez_pcstr)val);
    u32 cp_len = (in_len > len) ? len : in_len;
    memcpy(dest, val, cp_len);
    if (len > cp_len) memset(dest + cp_len, 0x20, len - cp_len); // 統一填充 0x20
}

static ez_void _cast_bin(ez_pchar dest, ez_pcvoid val, u32 len, u32 dec) {
    (void)dec;
    if (val) memcpy(dest, val, len); // Binary 物理直達車
    else memset(dest, 0x00, len);    // 空值補 0x00
}

static EZ_CAST_FUNC _get_caster(u8 type) {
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
        
        if (strncmp((ez_pcstr)fdt[i].name, fieldname, 16) == 0) {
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
        strncpy((ez_pchar)fdt[i].name, map[i].name, 16);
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

// 【修正】：使用資料檔案
/* --- 正直的 ez_dbuse 完整版 --- */
EZ_API u64 ez_dbuse(ez_pcstr path, EZ_MIGRATE_REPORT* report) {
    (void)report;
    EZ_HEADER tmp_hdr;
    u32 target_slot = 0xFF;

    /* 1. 🔍 預算指紋 (Peek Header) */
    FILE* fp = fopen(path, "rb");
    if (!fp) return 0;
    size_t r = fread(&tmp_hdr, 1, sizeof(EZ_HEADER), fp);
    fclose(fp);

    if (r < sizeof(EZ_HEADER) || tmp_hdr.magic != 0x00464245) return 0;

    // 取得這支檔案結構的 DNA 指紋
    u64 h = _ez_internal_compute_fdt_hash_from_header(&tmp_hdr);

    /* 2. 🛡️ 物理防重佔檢查 (優先回傳已存在的 Handle) */
    EZ_WORKAREA* existing_wa = _ez_get_workarea(h);
    if (existing_wa) {
        // 發現已開啟，同步磁頭到該 Slot 並直接回傳舊票，不佔新坑
        g_current_area = (u32)(existing_wa - g_workareas);
        return h; 
    }

    /* 3. 🚀 尋找物理空位 (新開檔流程) */
    // 優先檢查當前 Slot，否則掃描 16 個坑位
    if (g_handle_map[g_current_area].m_fdthandle == 0) {
        target_slot = g_current_area;
    } else {
        for (u32 i = 0; i < 16; i++) {
            if (g_handle_map[i].m_fdthandle == 0) {
                target_slot = i;
                break;
            }
        }
    }

    // 若 16 個 Slot 全滿，回傳無效
    if (target_slot == 0xFF) return 0;

    EZ_WORKAREA* wa = &g_workareas[target_slot];
    memset(wa, 0, sizeof(EZ_WORKAREA)); 

    /* [A] 🛡️ 影子檔案恢復 (Crash Recovery) */
    ez_char tmp_path[256];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    if (_platform_file_exists(tmp_path)) {
        if (_platform_file_exists(path)) {
            _platform_file_delete(tmp_path);
        } else {
            _platform_file_rename(tmp_path, path);
        }
    }

    /* [B] 🧱 基礎開檔與 Header 載入 */
    if (_platform_open(wa, path, ez_true) != 0) return 0;
    if (_platform_read_sync(wa, 0, &wa->header, 4096) != 0) {
        _platform_close(wa);
        return 0;
    }

    /* [C] 🔗 自動化索引掛載 (EDX 鏈結) */
    ez_pvoid* h_pool = (ez_pvoid*)wa->_runtime_res; 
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

    /* [D] ✅ 物理完整性核擊 */
    if (_ez_internal_verify(wa) != 0) {
        _platform_close(wa);
        memset(wa, 0, sizeof(EZ_WORKAREA));
        return 0;
    }

    /* [E] 📝 最終登記到對照表 */
    g_handle_map[target_slot].m_fdthandle = h;
    g_handle_map[target_slot].m_pwork     = wa;

    g_current_area = target_slot; 

    return h; 
}

EZ_API s32 ez_dbclose_all(ez_void) {
    s32 closed_count = 0;

    for (u32 i = 0; i < 16; i++) { // 16 為 MAX_WORKAREAS
        // 1. 🔍 檢查此 Slot 是否有掛載 Handle
        if (g_handle_map[i].m_fdthandle != 0) {
            EZ_WORKAREA* wa = g_handle_map[i].m_pwork;

            if (wa) {
                /* [A] 🔗 關閉關聯的索引檔 (EDX) */
                ez_pvoid* h_pool = (ez_pvoid*)wa->_runtime_res;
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

                /* [B] 🧱 物理關閉主檔案 (EBF) */
                _platform_close(wa); 
                
                /* [C] 🧼 抹除記憶體狀態 */
                memset(wa, 0, sizeof(EZ_WORKAREA));
            }

            /* [D] 📝 關鍵：登銷 Handle 對照表 */
            // 這是為了讓下次 ez_dbuse 能重新使用這個坑位
            g_handle_map[i].m_fdthandle = 0;
            g_handle_map[i].m_pwork     = NULL;

            closed_count++;
        }
    }

    // 重置全域磁頭到 0 號坑位
    g_current_area = 0;

    return closed_count; // 回傳總共關閉了幾支檔案
}

/* --- ez_engine_core.c --- */
EZ_API EZ_STATUS ez_dbselect(u64 h) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    // 利用指標算術 (Pointer Arithmetic) 直接換算出 Slot Index
    g_current_area = (u32)(wa - g_workareas); 

    return EZ_SUCCESS;
}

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

EZ_API EZ_STATUS ez_dbskip(u64 h,s32 n) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    s64 target = (s64)wa->current_rec + n;
    if (target < 1) { ez_dbgotop(h); return EZ_SUCCESS; }
    if (target > (s64)wa->total_recs) { ez_dbgobottom(h); wa->eof = true; return EZ_SUCCESS; }
    wa->current_rec = (u64)target;
    wa->eof = wa->bof = false;
    return EZ_SUCCESS;
}

EZ_API EZ_STATUS ez_dbseek(u64 h, ez_pcstr key) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    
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
    ez_dbgobottom(h); // 搜尋失敗主動回歸末端，防止資料錯位
    wa->eof = true;
    return EZ_ERR_NOT_FOUND;
}

/* --- [A] 導航與位置指令 (Navigation) --- */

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
        ez_dbgotop(h); // 主動校準到第一筆
        return EZ_SUCCESS; 
    }

    if (recno > wa->total_recs) {
        ez_dbgobottom(h); // 主動校準到最後一筆
        wa->eof = true; // 明確標記邊界
        return EZ_SUCCESS; 
    }

    wa->current_rec = recno;
    wa->eof = wa->bof = ez_false;
    return EZ_SUCCESS;
}

EZ_API EZ_STATUS ez_db_recsiz(u64 h) {
    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return 0; 

    return wa->rec_size; // 固定為 128 
}

/**
 * ez_get_record (正直提貨版)
 * @param buffer      : 用戶緩衝區
 * @param buffer_size : 傳入緩衝區的物理大小，用於邊界防禦
 */
EZ_API s32 ez_get_record(u64 h,ez_pvoid buffer, u32 buffer_size) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    
    // 1. 物理紅線與 EOF 檢查
    if (wa->current_rec > wa->total_recs) { 
        wa->eof = ez_true; 
        return EZ_ERR_EOF; 
    }

    // 2. 邊界防禦：檢查 buffer 是否裝得下這筆 Payload
    u32 payload_len = EZ_DATA_SIZE_BY(wa);
    if (buffer_size < payload_len) {
        err_log("提貨攔截: Buffer size %u < Payload length %u (RecNo: %llu)", 
                buffer_size, payload_len, wa->current_rec);
        return EZ_ERR_MALLOC; 
    }

    // 3. 物理定位與跨距讀取
    u64 offset = wa->data_start_ptr + ((wa->current_rec - 1) * (u64)wa->rec_size);
    u8 rec_buf[EZ_MAX_RECORD_SIZE]; 
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;

    if (_dispatch_io_read(wa, offset, rec_buf, wa->rec_size) == EZ_SUCCESS) {
        
        // 4. 【正直校驗】：指紋比對
        u64 calc_hash = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
        
        if (calc_hash != p_rec->_hash_key) {
            // 🚀 證據同步：明確標示物理位置與 Hash 差異
            err_log("正直校驗失敗! 物理座標: %llu, 期望 Hash: %llx, 實際 Hash: %llx", 
                    wa->current_rec, calc_hash, p_rec->_hash_key);
            return EZ_ERR_VERIFY;
        }
        
        // 5. 安全搬運純淨數據
        memcpy(buffer, p_rec->data, payload_len);
        
        wa->current_rec++;
        return EZ_SUCCESS;
    }

    // 6. I/O 物理失敗報警
    err_log("磁碟讀取物理失敗: Offset %llu, Length %u", offset, wa->rec_size);
    return EZ_ERR_IO_ERROR;
}

/* --- [ez_engine_core.c] --- */
/* --- [ez_engine_core.c] 原子化修正版 --- */
/* --- [ez_engine_core.c] 完整正直實作：原子化 Append --- */
EZ_API EZ_STATUS ez_dbappend(u64 h, ez_pcvoid data, u32 rec_count, ez_pstr delim) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    

    if (rec_count == 0 || data == NULL) return EZ_ERR_PARAM;

    /* --- 第一階段：全量隔離預審 (Isolation Audit) --- */
    // 分配一個純 Payload 緩衝區，不含 RowID/Hash，僅作為審核沙盒
    u32 payload_size = EZ_DATA_SIZE_BY(wa); 
    u8* audit_pass_gate = (u8*)malloc(rec_count * payload_size);
    if (!audit_pass_gate) return EZ_ERR_MALLOC;

    ez_bool use_fixed_length = (delim == NULL || delim[0] == '\0');
    ez_pchar token = NULL, saveptr = NULL, data_copy = NULL;
    u64 data_cursor = 0;

    // 只有在標籤模式下才需要複製原始字串進行 strtok
    if (!use_fixed_length) {
        data_copy = _strdup((ez_pcstr)data);
#if defined(_WIN32)
        token = strtok_s(data_copy, (ez_pcstr)delim, &saveptr);
#else
        token = strtok_r(data_copy, (ez_pcstr)delim, &saveptr);
#endif
    }

    // 核心審核大循環：只要有一筆失敗，直接 free 掉 audit_pass_gate 離開，磁碟無損
    for (u32 i = 0; i < rec_count; i++) {
        u8* current_payload = audit_pass_gate + (i * payload_size);

        for (u32 j = 0; j < wa->header.field_count; j++) {
            EZ_FIELD_NODE* f = &wa->header.fdt_pool[j];
            ez_char field_tmp[EZ_MAX_RECORD_SIZE] = {0};

            if (use_fixed_length) {
                // 物理位移模式：精確切割
                memcpy(field_tmp, (u8*)data + data_cursor, f->len);
                data_cursor += f->len;
                token = field_tmp;
            }

            // 呼叫門神：執行型態檢查與物理補位 ('B'補0x00, 其餘補0x20)
            if (!_ez_db_field_auditor((ez_char*)(current_payload + f->offset), token, f->type, f->len)) {
                EZ_AUDIT_LOG(f, "Atomic Append Blocked at Row %u", i + 1);
                if (data_copy) free(data_copy); 
                free(audit_pass_gate); 
                return EZ_ERR_PARAM; // ❌ 撤回事務
            }

            if (!use_fixed_length) {
#if defined(_WIN32)
                token = strtok_s(NULL, (ez_pcstr)delim, &saveptr);
#else
                token = strtok_r(NULL, (ez_pcstr)delim, &saveptr);
#endif
            }
        }
    }

    /* --- 第二階段：組裝 Stride 與指紋重鑄 --- */
    // 此時確信所有資料合法，開始分配最終寫入緩衝
    u32 stride = wa->rec_size;
    u8* stride_buf = (u8*)malloc(rec_count * stride);
    if (!stride_buf) { 
        free(audit_pass_gate); if (data_copy) free(data_copy); 
        return EZ_ERR_MALLOC; 
    }

    for (u32 i = 0; i < rec_count; i++) {
        EZ_RECORD* p_rec = (EZ_RECORD*)(stride_buf + (i * stride));
        p_rec->_row_id = wa->total_recs + 1 + i;
        p_rec->_timestamp = (u64)time(NULL); 
        
        // 搬移審核後的 Payload
        memcpy(p_rec->data, audit_pass_gate + (i * payload_size), payload_size);
        
        // 物理正直校驗：計算 FNV-1a Hash
        p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
    }

    /* --- 第三階段：物理噴射與狀態提交 --- */
    u64 start_offset = wa->data_start_ptr + (wa->total_recs * (u64)stride);
    s32 res = _platform_write_raw(wa->io.hFile, start_offset, stride_buf, rec_count * stride);
    
    if (res == EZ_SUCCESS) {
        // 同步所有掛載的 EDX 索引
        for (int k = 0; k < 8; k++) {
            if (wa->header.inline_tags[k].tag_name[0] != '\0') {
                _ez_idx_bulk_insert(wa, &wa->header.inline_tags[k], stride_buf, rec_count);
            }
        }
        // 更新 WorkArea 狀態：只有成功寫入才更新總筆數與游標
        wa->total_recs += rec_count;
        wa->header.total_records = wa->total_recs;
        wa->current_rec = wa->total_recs; // 導航至末筆
        wa->header.flags |= 0x01; // 標記 Dirty
    }

    if (data_copy) free(data_copy); 
    free(audit_pass_gate);
    free(stride_buf);
    return res;
}

EZ_API EZ_STATUS ez_dbinsert(u64 h, ez_pcvoid data, u32 rec_count, ez_pstr delim) {
    return ez_dbappend(h, data, rec_count, delim);
}

/* --- [ez_engine_core.c] 完整正直實作：原子化 RowReplace --- */
EZ_API EZ_STATUS ez_dbrowreplace(u64 h, ez_pcvoid data, ez_pcstr delim) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    

    // [1] 防禦與邊界校驗    
    if (wa->total_recs == 0 || wa->eof) return EZ_ERR_EOF;
    if (wa->current_rec < 1 || wa->current_rec > wa->total_recs) return EZ_ERR_EOF;

    // [2] 沙盒組裝 (Staging Area)
    u8 tmp_rec_buf[EZ_MAX_RECORD_SIZE];
    memset(tmp_rec_buf, 0x20, wa->rec_size); // 預填底色
    EZ_RECORD* p_rec = (EZ_RECORD*)tmp_rec_buf;
    p_rec->_row_id = wa->current_rec; // 維持物理 RowID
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

    // [3] 全行欄位預審
    for (u32 j = 0; j < wa->header.field_count; j++) {
        EZ_FIELD_NODE* f = &wa->header.fdt_pool[j];
        ez_char field_tmp[EZ_MAX_RECORD_SIZE] = {0};

        if (use_fixed_length) {
            memcpy(field_tmp, (u8*)data + data_cursor, f->len);
            data_cursor += f->len;
            token = field_tmp;
        }

        // 若任一欄位審計失敗，不執行寫入
        if (!_ez_db_field_auditor((ez_char*)(p_rec->data + f->offset), token, f->type, f->len)) {
            EZ_AUDIT_LOG(f, "RowReplace Audit Blocked %s", token);
            if (data_copy) free(data_copy); return EZ_ERR_PARAM;
        }

        if (!use_fixed_length) {
#if defined(_WIN32)
            token = strtok_s(NULL, (ez_pcstr)delim, &saveptr);
#else
            token = strtok_r(NULL, (ez_pcstr)delim, &saveptr);
#endif
        }
    }

    // [4] 重鑄指紋並同步落盤
    p_rec->_hash_key = ez_util_compute_hash(wa, &p_rec->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));
    u64 pos = wa->data_start_ptr + ((wa->current_rec - 1) * (u64)wa->rec_size);
    
    s32 res = _platform_write_sync(wa, pos, tmp_rec_buf, wa->rec_size);
    
    if (res == EZ_SUCCESS) {
        // 更新所有 Slot 索引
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

/* --- [E] 結構變更與自動遷移核心 (Alter & Migrate)  --- */
/* * 物理策略：判定新舊結構差異，必要時啟動影子寫入重組。
 * * path: 原始 .ebf 檔案路徑
 * * new_map: Flutter 傳入的新欄位定義陣列
 * * report: 用於回傳遷移進度的報告結構
 */
EZ_API EZ_STATUS ez_dbalter(u64 h, ez_pcstr path, EZ_FIELD_MAP* new_map, EZ_MIGRATE_REPORT* report) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    
    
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
        return ez_dbcommit(h); 
    } else {
        /* [重量模式]：啟動影子寫入遷移  */
        dbg_print("ez_dbalter: Heavy-mode (Physical reconstruction triggered)");
        // 呼叫您剛才替換好的完整版 ez_db_reconstruct
        return ez_db_reconstruct(h, path, report); 
    }
}

/* 物理重建：原子化遷移與型態洗牌  */
/* --- [物理重建：原子化遷移、型態洗牌與 0x20 填充]  --- */
/* 物理重建：原子化遷移、型態洗牌、白名單過濾與 0x20 填充 */
/* --- [ez_engine_core.c] 物理重建：原子化遷移、型態洗牌與硬核防禦 --- */
EZ_API s32 ez_db_reconstruct(u64 h, ez_pcstr path, EZ_MIGRATE_REPORT* report) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    

    if (wa->io.hFile == (ez_pvoid)INVALID_HANDLE_VALUE) return EZ_ERR_INVALID_WA;

    // [1] 準備影子檔案路徑 (.tmp)
    char tmp_path[256];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);

    // [2] 鎖定舊結構參數 (這是讀取舊檔的物理基準)
    EZ_FIELD_NODE old_fdt[EZ_MAX_FDT_NODES];
    u32 old_count = wa->header.field_count;
    u32 old_stride = wa->rec_size;
    memcpy(old_fdt, wa->header.fdt_pool, sizeof(old_fdt));

    // [3] 建立影子檔案並寫入新 Header
    EZ_WORKAREA tmp_wa = {0};
    // 以「非掛載模式」開啟 tmp 檔案，準備從頭寫入
    if (_platform_open(&tmp_wa, tmp_path, ez_false) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;
    
    // 寫入已在記憶體中更新好的新 Header (包含新 rec_size 與 FDT)
    if (_platform_write_sync(&tmp_wa, 0, &wa->header, EZ_PAGE_SIZE) != EZ_SUCCESS) {
        _platform_close(&tmp_wa);
        _platform_file_delete(tmp_path);
        return EZ_ERR_IO_ERROR;
    }

    // [4] 數據遷移大循環：採「原子完整性」策略
    for (u64 i = 1; i <= wa->total_recs; i++) {
        // A. 讀取舊紀錄 (使用舊的 Stride)
        u8 old_buf[EZ_MAX_RECORD_SIZE]; 
        u64 old_offset = wa->data_start_ptr + (i - 1) * (u64)old_stride;
        
        // 【正直加強】：若讀取失敗，立即終止並銷毀影子檔，防止產出 RowID 斷層的壞檔
        if (_platform_read_sync(wa, old_offset, old_buf, old_stride) != EZ_SUCCESS) {
            err_log("Physical Reconstruct Error: Cannot read RowID %llu. Aborting to prevent corruption.", i);
            _platform_close(&tmp_wa);
            _platform_file_delete(tmp_path); 
            return EZ_ERR_IO_ERROR;
        }

        EZ_RECORD* p_old = (EZ_RECORD*)old_buf;

        // B. 初始化新紀錄沙盒 (對齊新 Stride)
        u8 new_buf[EZ_MAX_RECORD_SIZE];
        memset(new_buf, 0x20, wa->rec_size); // 🌟 預填 0x20，確保物理底色純淨
        
        EZ_RECORD* p_new = (EZ_RECORD*)new_buf;
        p_new->_row_id = i; 
        p_new->_timestamp = p_old->_timestamp;

        // C. 橫向欄位對撞與門神審計 (絕無簡化：保留雙循環邏輯)
        for (u32 j = 0; j < wa->header.field_count; j++) {
            EZ_FIELD_NODE* new_f = &wa->header.fdt_pool[j];
            
            for (u32 k = 0; k < old_count; k++) {
                // 物理名稱比對 (16 Bytes)
                if (strncmp((char*)new_f->name, (char*)old_fdt[k].name, 16) == 0) {
                    
                    ez_char clean_tmp[EZ_MAX_RECORD_SIZE];
                    memset(clean_tmp, 0x20, new_f->len);

                    // 🚀 正直修正：檢查審計結果，不合規就地正法 (中斷)
                    if (!_ez_db_field_auditor(clean_tmp, (ez_pcstr)(p_old->data + old_fdt[k].offset), new_f->type, new_f->len)) {
                        err_log("正直攔截: RowID %llu 的欄位 [%s] 資料無法轉換為新定義型態 [%c]", i, new_f->name, new_f->type);
                        
                        // 1. 紀錄報告並標記失敗
                        if (report) {
                            report->status = 1; // 已自動回滾
                            report->error_code = EZ_ERR_TYPE_MISMATCH;
                            snprintf(report->message, 128, "Data mismatch at Row %llu Field %s", i, new_f->name);
                        }
                        
                        // 2. 物理撤回
                        _platform_close(&tmp_wa);
                        _platform_file_delete(tmp_path);
                        
                        return EZ_ERR_MIGRATE_FAIL; // ❌ 變更失敗，原始 EBF 毫髮無傷
                    }
                    // 執行物理轉值與對齊寫入新 Stride
                    _get_caster(new_f->type)((ez_pchar)(p_new->data + new_f->offset), clean_tmp, new_f->len, new_f->dec);
                    break; // 找到對應欄位，跳出內循環
                }
            }
        }

        // D. 重鑄指紋：根據新 Stride 物理佈局計算新 Hash
        p_new->_hash_key = ez_util_compute_hash(wa, &p_new->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));

        // E. 寫入影子檔案
        u64 new_offset = wa->data_start_ptr + (i - 1) * (u64)wa->rec_size;
        if (_platform_write_sync(&tmp_wa, new_offset, new_buf, wa->rec_size) != EZ_SUCCESS) {
            _platform_close(&tmp_wa);
            _platform_file_delete(tmp_path);
            return EZ_ERR_IO_ERROR;
        }

        // 回報進度
        if (report && i % 100 == 0) report->recovered_recs = i;
    }

    // [5] 原子提交 (Atomic Swap)
    _platform_close(&tmp_wa);
    _platform_close(wa);

    // 呼叫 OS 層級的原子替換，確保舊檔與影子檔安全交割
    s32 res = ez_util_file_replace(path, tmp_path);
    
    // [6] 重啟工作區，同步最新 Header 狀態
    if (res == EZ_SUCCESS) {
        ez_dbuse(path, report);
    }
    
    return res;
}

EZ_API s32 ez_dbcommit(u64 h) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    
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

/* --- ez_engine_core.c --- */
EZ_API ez_bool ez_dbdeleted(u64 h) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return ez_false;    

    // 2. 邊界檢查：若在 EOF 或沒資料，定義為未刪除
    if (wa->total_recs == 0 || wa->eof) return ez_false;

    // 3. 物理定位：計算當前游標在磁碟上的 Offset
    u64 pos = wa->data_start_ptr + ((wa->current_rec - 1) * (u64)wa->rec_size);
    
    // 4. 棧分配：讀取 24B 的隱藏頭 (包含 _row_id)
    u8 rec_buf[EZ_META_SIZE]; 
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;

    // 5. 執行同步讀取
    if (_platform_read_sync(wa, pos, rec_buf, EZ_META_SIZE) != EZ_SUCCESS) {
        return ez_false; 
    }

    // 6. 🛡️ 物理判斷：檢查 RowID 的最高位 (MSB) 是否為 1
    // 你在 ez_dbdelete 裡定義了：p_rec->_row_id |= 0x8000000000000000ULL;
    return (p_rec->_row_id & 0x8000000000000000ULL) ? ez_true : ez_false;
}

/* --- [B] 刪除與壓縮指令 (Maintenance) --- */
EZ_API EZ_STATUS ez_dbdelete(u64 h) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
    
    if (wa->total_recs == 0 || wa->eof) return EZ_ERR_EOF;

    u64 offset = wa->data_start_ptr + ((wa->current_rec - 1) * (u64)wa->rec_size);
    u8 rec_buf[EZ_MAX_RECORD_SIZE];
    EZ_RECORD* p_rec = (EZ_RECORD*)rec_buf;
    
    if (_platform_read_sync(wa, offset, rec_buf, wa->rec_size) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;
    
    /* 設置邏輯刪除標記 (MSB = 1) */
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

/* --- [B] 刪除與壓縮指令 (Maintenance) --- */
EZ_API EZ_STATUS ez_dbpack(u64 h, ez_pcstr path) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    

    EZ_MIGRATE_REPORT report = {0};

    // Pack 本質就是一次物理重組，必須傳入正確的 path 
    return ez_db_reconstruct(h, path, &report);
}

/* --- [C] 索引設定 (Indexing) --- */

EZ_API EZ_STATUS ez_dbsetorder(u64 h, u32 order) {

    if (order > 8) return EZ_ERR_INVALID_WA;

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    
    wa->current_order = order;    
    // g_workareas[g_current_area].current_order = order;
    return EZ_SUCCESS;
}

EZ_API EZ_STATUS ez_dbreplace(u64 h, ez_pcstr fieldname, ez_pcvoid val) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    
    
    if (wa->total_recs == 0 || wa->eof) return EZ_ERR_EOF;
    
    EZ_FIELD_NODE* f = _find_field_physically(wa, fieldname);
    if (!f) return EZ_ERR_SCHEMA;

    ez_char clean_buf[EZ_MAX_RECORD_SIZE];
    if (!_ez_db_field_auditor(clean_buf, (ez_pcstr)val, f->type, f->len)) {
        EZ_AUDIT_LOG(f, "Replace field failed %s", (ez_pcstr)val);
        return EZ_ERR_PARAM; 
    }

    u64 pos = wa->data_start_ptr + ((wa->current_rec - 1) * (u64)wa->rec_size);
    u8 rec_buf[EZ_MAX_RECORD_SIZE];
    EZ_RECORD* p_disk = (EZ_RECORD*)rec_buf;
    
    if (_platform_read_sync(wa, pos, rec_buf, wa->rec_size) != EZ_SUCCESS) return EZ_ERR_IO_ERROR;

    /* 對齊欄位位移進行取代與補位 */
    _get_caster(f->type)((ez_pchar)(p_disk->data + f->offset), clean_buf, f->len, f->dec);
    p_disk->_hash_key = ez_util_compute_hash(wa, &p_disk->_row_id, EZ_FINGERPRINT_SIZE_BY(wa));

    s32 res = _platform_write_sync(wa, pos, rec_buf, wa->rec_size);
    if (res == EZ_SUCCESS) {
        for (int k = 0; k < 8; k++) {
            if (wa->header.inline_tags[k].tag_name[0] != '\0') {
                _ez_idx_bulk_insert(wa, &wa->header.inline_tags[k], rec_buf, 1);
            }
        }
    }
    return res;
}

EZ_API EZ_STATUS ez_dbfield_get(u64 h, ez_pcstr fieldname, ez_pvoid out_buf) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    
    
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
static EZ_STATUS _platform_open(EZ_WORKAREA* wa, ez_pcstr path, ez_bool mount_schema) {

    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;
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

    if (wa == EZ_NULL) return (u64)EZ_ERR_INVALID_WA;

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

static EZ_STATUS _ez_internal_verify(EZ_WORKAREA* wa) {

    if (!wa) return EZ_ERR_INVALID_WA;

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

static EZ_STATUS _platform_read_sync(EZ_WORKAREA* wa, u64 offset, ez_pvoid buf, u32 len) {

    if (!wa) return EZ_ERR_INVALID_WA;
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

EZ_STATUS _platform_write_sync(EZ_WORKAREA* wa, u64 offset, ez_pcvoid buf, u32 len) {
    if (!wa) return EZ_ERR_INVALID_WA;    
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


/* --- [ez_engine_core.c] 新增：物理索引掛載器 --- */
EZ_API s32 ez_db_mount_index(ez_pcstr edx_path, u32 slot_id) {
    // 檢查槽位是否在 1-8 之間 (對應 inline_tags[8])
    if (slot_id < 1 || slot_id > 8) return EZ_ERR_PARAM;
    
    EZ_WORKAREA* wa = CUR_WA;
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
EZ_API EZ_STATUS ez_db_get_record_vector(u64 h, ez_pvoid out_struct_array, u32* p_count, u32 struct_size, ez_bool strip_str) {

    EZ_WORKAREA* wa = _ez_get_workarea(h);
    if (wa == EZ_NULL) return EZ_ERR_INVALID_WA;    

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
        status = ez_get_record(h, payload_buf, sizeof(payload_buf));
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
 * _ez_db_field_auditor (物理硬核審計)
 * 引擎不梳理資料，不合規就報錯並噴 Log，由使用者負全責。
 */
/**
 * _ez_db_field_auditor (物理硬核審計 - ISO 8601 標準)
 * 策略：嚴格校驗橫線與冒號位置，不符格式直接拒絕。
 */
static ez_bool _ez_db_field_auditor(ez_char* dest, const ez_char* src, u8 type, u8 len) {
    // [1] 空值防禦：補齊空間
    if (src == NULL) {
        memset(dest, (type == 'B') ? 0x00 : 0x20, len);
        return ez_true;
    }

    // [2] 邊界防禦：長度絕對攔截
    u32 src_len = (u32)strlen(src);
    if (src_len > len) {
        err_log("Audit Failed: Field Length Overflow (Type:%c, Max:%d, Got:%d)", type, len, src_len);
        return ez_false; 
    }

    // [3] Binary 直接判定
    if (type == 'B') {
        memcpy(dest, src, src_len);
        if (len > src_len) memset(dest + src_len, 0x00, len - src_len);
        return ez_true;
    }

    // [4] 型態硬核審計 (Regex 等效物理掃描)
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
    /* --- [ez_engine_core.c] 門神增強：支援民國/西元，相容 / 與 - 但禁止混用 --- */
    else if (type == 'D') {
        // 1. 物理長度攔截 (8-10 碼)
        if (src_len < 8 || src_len > 10) {
            err_log("Audit Failed: Date length error (%d)", src_len);
            return ez_false;
        }

        // 2. 判定分隔符一致性 (不允許混用 / 與 -)
        ez_char separator = 0;
        for (u32 i = 0; i < src_len; i++) {
            if (src[i] == '-' || src[i] == '/') {
                if (separator == 0) {
                    separator = src[i]; // 鎖定第一個出現的分隔符
                } else if (src[i] != separator) {
                    err_log("Audit Failed: Mixed separators '-' and '/' are forbidden");
                    return ez_false; // ❌ 發現混用，直接踢回
                }
            }
        }

        // 3. 確保格式符合 YYYY?MM?DD (兩個分隔符位置)
        int y = 0, m = 0, d = 0;
        ez_char fmt[16];
        snprintf(fmt, sizeof(fmt), "%%d%c%%d%c%%d", separator, separator);
        
        if (sscanf(src, fmt, &y, &m, &d) != 3) {
            err_log("Audit Failed: Invalid date structure");
            return ez_false;
        }

        // 4. 民國/西元 換算邏輯 (正直校驗基礎)
        int western_year = (y < 1000) ? (y + 1911) : y;

        // 5. 月份合法性 (1-12)
        if (m < 1 || m > 12) return ez_false;

        // 6. 物理天數與閏年校驗 (不簡化)
        int days_in_month[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        if ((western_year % 4 == 0 && western_year % 100 != 0) || (western_year % 400 == 0)) {
            days_in_month[1] = 29;
        }

        if (d < 1 || d > days_in_month[m - 1]) {
            err_log("Audit Failed: Invalid day %d for year %d", d, y);
            return ez_false;
        }
        
        // [最終步驟]：通過審核後，雖然輸入有 /，但為了 ebf 物理一致性，
        // 你可以選擇維持原樣寫入，或是統一轉成 -。 
        // 這裡遵照你的意志：維持原樣寫入，僅做物理補位。
    } else if (type == 'T') { // 🚀 時間型：YYYY-MM-DD HH:MM:SS (必須 19 碼)
        if (src_len != 19 || src[4] != '-' || src[7] != '-' || src[10] != ' ' || src[13] != ':' || src[16] != ':') {
            err_log("Audit Failed: Time format must be YYYY-MM-DD HH:MM:SS (19 chars)");
            return ez_false;
        }
        for (u32 i = 0; i < 19; i++) {
            if (i == 4 || i == 7 || i == 10 || i == 13 || i == 16) continue;
            if (src[i] < '0' || src[i] > '9') return ez_false;
        }
    }

    // [5] 物理格式化：左對齊並補足 0x20 Space
    memset(dest, 0x20, len);
    memcpy(dest, src, src_len);
    return ez_true;
}

// 系統核心：全型態物理審計邏輯
static s32 _ez_sys_field_audit(u8* field_ptr, EZ_FIELD_NODE* f) {
    switch (f->type) {
        case 'L': // 🚀 邏輯型態硬核審查
            if (!_ez_is_valid_logical_char(*field_ptr)) {
                return EZ_ERR_TYPE_MISMATCH; // 踢回：這不是合法的布林文字
            }
            break;
        case 'D': // 日期型態硬核審查
            if (!_ez_is_valid_date_format(field_ptr, f->len)) {
                return EZ_ERR_INVALID_DATE; // 踢回：格式不對
            }
            break;
        case 'N': // 數值型態硬核審查
            if (_ez_contains_alpha(field_ptr, f->len)) {
                return EZ_ERR_TYPE_MISMATCH; // 踢回：數值坑進了文字
            }
            break;
    }
    return EZ_SUCCESS;
}

static s32 _ez_is_valid_logical_char(u8 c) {
    // 嚴格過濾：僅允許 T/F (真假), Y/N (是值), 或空格 (未初始)
    return (c == 'T' || c == 't' || c == 'F' || c == 'f' || 
            c == 'Y' || c == 'y' || c == 'N' || c == 'n' || c == ' ');
}

static s32 _ez_is_valid_date_format(u8* ptr, u32 len) {
    if (len < 8) return 0; // 至少要滿足 YY/MM/DD 的 8 碼空間

    u8 separator = 0;
    u32 sep_count = 0;
    u32 last_sep_pos = 0;

    for (u32 i = 0; i < len; i++) {
        u8 c = ptr[i];

        // 1. 偵測到非數字字元
        if (c < '0' || c > '9') {
            if (c == '/' || c == '-' || c == '.') {
                // 強制檢查：第一個與第二個分隔符必須相同
                if (separator == 0) {
                    separator = c; 
                } else if (c != separator) {
                    return 0; // 🛑 混用報錯：如 110/03-02
                }
                
                // 檢查分隔符之間的物理間隔（月份與日期通常是 2 碼）
                if (sep_count > 0 && (i - last_sep_pos) != 3) {
                    // 這裡可以根據需求決定是否強制 MM 和 DD 必須是 2 位
                }
                
                last_sep_pos = i;
                sep_count++;
            } else if (c != ' ' && c != '\0') {
                return 0; // 發現非法字元（非數字也非合法分隔符）
            }
        }
    }

    // 2. 最終物理檢查：強制必須有且僅有 2 個分隔符
    // 這樣可以過濾掉純數字 (20260401) 或格式不全的資料
    return (sep_count == 2) ? 1 : 0;
}

static s32 _ez_contains_alpha(u8* ptr, u32 len) {
    for (u32 i = 0; i < len; i++) {
        // 如果數值欄位出現英文字母，視為型態不匹配
        if ((ptr[i] >= 'a' && ptr[i] <= 'z') || (ptr[i] >= 'A' && ptr[i] <= 'Z')) {
            return 1; // 發現字母
        }
    }
    return 0; // 安全通過
}

/* --- 內部工具：根據 Handle 找回工作區指標 --- */
EZ_WORKAREA* _ez_get_workarea(u64 h) {
    if (h == 0) return EZ_NULL;

    for (int i = 0; i < MAX_WORKAREAS; i++) {
        // 直接比對 dbuse 時存入的指紋，不重複計算 Hash        
        if (g_handle_map[i].m_fdthandle == h) {
            return g_handle_map[i].m_pwork;
        }
    }
    return EZ_NULL;
}

static u32 _ez_find_free_slot() {
    for (u32 i = 0; i < MAX_WORKAREAS; i++) {
        // 檢查 magic 是否為空，或檢查 handle_map 是否為 0
        if (g_handle_map[i].m_fdthandle == EZ_INVALID_HASH) return i;
    }
    return 0xFF; // 滿載攔截
}