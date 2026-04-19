#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "ez_def.h"   /* 包含 EZ_STATUS 物理錯誤碼定義 */
#include "ez_debug.h" /* 包含 dbg_print, err_log, dbg_assert */

/* --- [1] DLL 導出與跨平台定義 --- */
#ifdef _WIN32
    #ifdef EZ_ENGINE_EXPORTS
        #define EZ_API __declspec(dllexport)
    #else
        #define EZ_API __declspec(dllimport)
    #endif

    #ifndef EZ_ENGINE_CORE_C
        extern EZ_WORKAREA g_workareas[16];
        extern u32 g_current_area;
    #endif
#else
    #define EZ_API 
#endif

/* --- [2] FDT 映射結構 (DBU 界面與自動 Offset 核心) --- */
typedef struct {
    char     name[16];   /* 欄位名稱 (UTF-8)  */
    char     type;       /* 'C', 'N', 'D', 'L'  */
    uint8_t  len;        /* 物理長度  */
    uint8_t  dec;        /* 小數位數  */
    uint16_t offset;     /* 自動計算的位移 (由 ez_dbcreate 填入)  */
} EZ_FIELD_MAP;

/* --- [3] 核心 API 集 --- */

// A. 創世、工作區與檔案管理
// 【原子化創世】：同步建立 EBF(4K Header) 與預設 EDX(row_id) 
EZ_API EZ_STATUS ez_dbcreate(ez_pcstr path, EZ_FIELD_MAP* map);
EZ_API EZ_STATUS ez_dbalter(u64 h, ez_pcstr path, EZ_FIELD_MAP* new_map, EZ_MIGRATE_REPORT* report);
EZ_API EZ_STATUS ez_db_reconstruct(u64 h, ez_pcstr path, EZ_MIGRATE_REPORT* report);
// 【Catch 機制】：開啟檔案並將 FDT 載入 WorkArea 實現型態自我描述 
EZ_API u64 ez_dbuse(ez_pcstr path, EZ_MIGRATE_REPORT* report);
//EZ_API EZ_STATUS ez_dbuse(ez_pcstr path);
EZ_API EZ_STATUS ez_dbclose(u64 h);
EZ_API EZ_STATUS ez_dbclose_all(ez_void);
EZ_API EZ_STATUS ez_dbselect(u64 h);     
EZ_API EZ_STATUS ez_dbsetorder(u64 h, u32 order);

// B. 導航與狀態 (Clipper 語義)
EZ_API EZ_STATUS ez_dbgotop(u64 h);
EZ_API EZ_STATUS ez_dbgobottom(u64 h);
EZ_API EZ_STATUS ez_dbskip(u64 h, s32 n);
EZ_API ez_bool   ez_db_eof(u64 h);        
EZ_API ez_bool   ez_db_bof(u64 h);
EZ_API ez_bool   ez_db_found(u64 h);      
EZ_API s64       ez_db_recno(u64 h);      
EZ_API s64       ez_db_lastrec(u64 h);    
EZ_API EZ_STATUS ez_dbgoto(u64 h, u64 recno);
EZ_API EZ_STATUS ez_db_recsiz(u64 h);
// C. 資料操作 (128B 物理保護與原子化)
// 【64-bit Hash 搜尋】：對齊隱藏頭中的 RowID 或 Hash Key 
EZ_API EZ_STATUS ez_dbseek(u64 h, ez_pcstr key);
/* * 強固性 API：
 * 支援原子化搜尋，自動處理 SetOrder 與物理建鍵。
 * 即使目前 WorkArea 的 Order 狀態錯誤，也會自動撥亂反正。
 */
EZ_API EZ_STATUS ez_dbseek_by_tag(u64 h, ez_pcstr tag_name, ...);
EZ_API EZ_STATUS ez_dbseek_by_tag_id(u64 h, u32 tag_id, ...);
// 新增陣列版本，專門給 FFI 使用
EZ_API EZ_STATUS ez_dbseek_by_tag_array(u64 h, ez_pcstr tag_name, ez_pcvoid* values);
EZ_API EZ_STATUS ez_dbseek_by_tag_id_array(u64 h, u32 tag_id, ez_pcvoid* values);

// 【捨棄CLIPPER 新增一筆紀錄到底部, 再逐一欄位更新的作法, 改為直接新增資料的作法】
EZ_API EZ_STATUS ez_dbappend(u64 h, ez_pcvoid data, u32 rec_count, ez_pstr delim);
// 【整筆資料更新]
EZ_API EZ_STATUS ez_dbrowreplace(u64 h, ez_pcvoid data, ez_pcstr delim);
// 【跟 ez_dbappend 一樣 只是對齊 CLIPPER 指令操作]
EZ_API EZ_STATUS ez_dbinsert(u64 h, ez_pcvoid data, u32 rec_count, ez_pstr delim);
// 【物理隔離】：由欄位名自動查找 Offset 並更新 
EZ_API EZ_STATUS ez_dbreplace(u64 h, ez_pcstr fieldname, ez_pcvoid val);
// 【純淨讀取】：引擎讀取 
EZ_API EZ_STATUS ez_get_record(u64 h,ez_pvoid buffer, u32 buffer_size, ez_bool include_deleted);
EZ_API ez_bool   ez_dbdeleted(u64 h);
EZ_API EZ_STATUS ez_dbdelete(u64 h);
EZ_API EZ_STATUS ez_dbpack(u64 h,ez_pcstr);
EZ_API EZ_STATUS ez_dbcommit(u64 h);           

// D. 批次數據交割 (dba.c 核心)
EZ_API EZ_STATUS ez_dbget_batch_alloc(u64 h, EZ_RESULT_SET* out_set, ez_pcvoid key);
EZ_API ez_void   ez_free_result(EZ_RESULT_SET* set);

// E. 輔助工具與防禦
EZ_API f64       ez_core_get_progress(ez_void);
EZ_API EZ_STATUS ez_db_verify_schema(EZ_WORKAREA* wa, u32 expected_hash);

// F. 跨平台 I/O 與工具
/* 物理統一：阻塞式安全讀取  */
EZ_API EZ_STATUS io_safe_read(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size);
EZ_API u64 ez_util_compute_hash(EZ_WORKAREA* wa, ez_pcvoid data, u32 len);

EZ_API EZ_STATUS ez_util_map_fields(EZ_WORKAREA* wa, EZ_FIELD_MAP* map);
EZ_API ez_void ez_util_pad_blank(u8* str, u32 len);
EZ_API EZ_STATUS ez_util_file_replace(ez_pcstr path, ez_pcstr tmp_path);
EZ_API EZ_STATUS _platform_write_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len);
EZ_API EZ_STATUS ez_db_mount_index(ez_pcstr edx_path, u32 slot_id);
EZ_API EZ_STATUS ez_db_get_record_vector(u64 h,ez_pvoid out_struct_array, u32* p_count, u32 struct_size, ez_bool strip_str);

EZ_API EZ_STATUS ez_handshake_verify(ez_pcstr data_file);
EZ_API EZ_STATUS ez_handshake_generate(ez_pcstr data_file);

EZ_API EZ_STATUS ez_dbcreate_index(u64 h, ez_pcstr tag_name, ez_pcstr fields_str);
EZ_API EZ_STATUS ez_dbreindex(u64 h);
EZ_API void _internal_build_node(EZ_TAG_INFO* tag, EZ_RECORD* p_rec, ez_pchar p_node);

// 1. 定義事件型態，讓上層知道現在是讀還是寫
typedef enum {
    EZ_EV_READ_COMPLETE  = 1,
    EZ_EV_WRITE_COMPLETE = 2
} EZ_EVENT_TYPE;

// 2. 定義觀察者函式指標 (Callback Signature)
// slot: 0-15 (WorkArea ID)
// event: 事件型態
// offset: 該次操作的物理位址
typedef void (*EZ_STATE_OBSERVER)(uint32_t slot, uint32_t event, uint64_t offset);

// 3. 導出掛載函式
EZ_API void ez_set_state_observer(EZ_STATE_OBSERVER cb);