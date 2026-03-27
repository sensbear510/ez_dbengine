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
    char     name[16];   /* 欄位名稱 (UTF-8) [cite: 5, 2026-03-25] */
    char     type;       /* 'C', 'N', 'D', 'L' [cite: 5, 2026-03-25] */
    uint8_t  len;        /* 物理長度 [cite: 5, 2026-03-25] */
    uint8_t  dec;        /* 小數位數 [cite: 5, 2026-03-25] */
    uint16_t offset;     /* 自動計算的位移 (由 ez_dbcreate 填入) [cite: 5, 2026-03-25] */
} EZ_FIELD_MAP;

/* --- [3] 核心 API 集 --- */

// A. 創世、工作區與檔案管理
// 【原子化創世】：同步建立 EBF(4K Header) 與預設 EDX(row_id) [cite: 5, 2026-03-25]
EZ_API EZ_STATUS ez_dbcreate(ez_pcstr path, EZ_FIELD_MAP* map);
EZ_API EZ_STATUS ez_dbalter(ez_pcstr path, EZ_FIELD_MAP* new_map, EZ_MIGRATE_REPORT* report);
EZ_API s32 ez_db_reconstruct(ez_pcstr path, EZ_MIGRATE_REPORT* report);
// 【Catch 機制】：開啟檔案並將 FDT 載入 WorkArea 實現型態自我描述 [cite: 5, 2026-03-25]
EZ_API s32 ez_dbuse(ez_pcstr path, EZ_MIGRATE_REPORT* report);
//EZ_API EZ_STATUS ez_dbuse(ez_pcstr path);
EZ_API ez_void   ez_dbclose_all(ez_void);
EZ_API EZ_STATUS ez_dbselect(u32 area);     
EZ_API EZ_STATUS ez_dbsetorder(u32 order);

// B. 導航與狀態 (Clipper 語義)
EZ_API ez_void   ez_dbgotop(ez_void);
EZ_API ez_void   ez_dbgobottom(ez_void);
EZ_API EZ_STATUS ez_dbskip(s32 n);
EZ_API ez_bool   ez_db_eof(ez_void);        
EZ_API ez_bool   ez_db_bof(ez_void);
EZ_API ez_bool   ez_db_found(ez_void);      
EZ_API u64       ez_db_recno(ez_void);      
EZ_API u64       ez_db_lastrec(ez_void);    
EZ_API EZ_STATUS ez_dbgoto(u64 recno);
EZ_API u32       ez_db_recsiz(ez_void);

// C. 資料操作 (128B 物理保護與原子化)
// 【64-bit Hash 搜尋】：對齊隱藏頭中的 RowID 或 Hash Key [cite: 5, 2026-03-24, 2026-03-25]
EZ_API EZ_STATUS ez_dbseek(ez_pcstr key);
// 【機制改動】：buffer 傳入 112B，引擎自動封裝 16B 隱藏頭與 Hash [cite: 5, 2026-03-24, 2026-03-25]
EZ_API EZ_STATUS ez_dbappend(ez_pcvoid buffer, u32 count);
//EZ_API EZ_STATUS ez_dbappend(ez_pcvoid buffer); 
// 【物理隔離】：由欄位名自動查找 Offset 並更新 [cite: 5, 2026-03-25]
EZ_API EZ_STATUS ez_dbreplace(ez_pcstr fieldname, ez_pcvoid val);
// 【純淨讀取】：引擎讀取 128B，校驗 Hash 後回傳 112B 純淨資料 [cite: 5, 2026-03-24, 2026-03-25]
EZ_API EZ_STATUS ez_get_record(ez_pvoid buffer); 
EZ_API EZ_STATUS ez_dbdelete(ez_void);
EZ_API ez_bool   ez_dbdeleted(ez_void);
EZ_API EZ_STATUS ez_dbpack(ez_void);
EZ_API EZ_STATUS ez_dbcommit(ez_void);           

// D. 批次數據交割 (dba.c 核心)
EZ_API EZ_STATUS ez_dbget_batch_alloc(EZ_RESULT_SET* out_set, ez_pcvoid key);
EZ_API ez_void   ez_free_result(EZ_RESULT_SET* set);

// E. 輔助工具與防禦
EZ_API f64       ez_core_get_progress(ez_void);
EZ_API EZ_STATUS ez_db_verify_schema(EZ_WORKAREA* wa, u32 expected_hash);

// F. 跨平台 I/O 與工具
/* 物理統一：阻塞式安全讀取 [cite: 5, 2026-03-25] */
EZ_API EZ_STATUS io_safe_read(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size);
EZ_API u64       ez_util_compute_hash(ez_pcvoid data, u32 len);

EZ_API EZ_STATUS ez_util_map_fields(EZ_FIELD_MAP* map);
EZ_API ez_void ez_util_pad_blank(char* str, u32 len);
EZ_API s32 ez_util_file_replace(ez_pcstr path, ez_pcstr tmp_path);
EZ_API s32 _platform_write_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len);
EZ_API s32 ez_db_mount_index(ez_pcstr edx_path, u32 slot_id);