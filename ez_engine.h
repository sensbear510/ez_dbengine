#ifndef EZ_ENGINE_H
#define EZ_ENGINE_H

#include "ez_def.h"

/* --- [1] DLL 導出定義 --- */
#ifdef _WIN32
    #ifdef EZ_ENGINE_EXPORTS
        #define EZ_API __declspec(dllexport)
    #else
        #define EZ_API __declspec(dllimport)
    #endif

    // 【物理對齊】讓 dba.c 能看到 core.c 的變數
    #ifndef EZ_ENGINE_CORE_C
        extern EZ_WORKAREA g_workareas[16];
        extern u32 g_current_area;
    #endif
#else
    #define EZ_API // Linux/iOS/Android 不需要 dllexport

#endif

// A. 工作區與檔案管理
EZ_API s32      ez_dbuse(ez_pcstr path, u32 rec_size);
EZ_API ez_void  ez_dbclose_all(ez_void);
EZ_API s32      ez_dbselect(u32 area);     
EZ_API s32      ez_dbsetorder(u32 order);

// B. 導航與狀態 (Clipper 語義完整化) [cite: 2026-03-20]
EZ_API ez_void ez_dbgotop(ez_void);
EZ_API ez_void ez_dbgobottom(ez_void);
EZ_API s32     ez_dbskip(s32 n);
EZ_API ez_bool ez_db_eof(ez_void);        
EZ_API ez_bool ez_db_bof(ez_void);
EZ_API ez_bool ez_db_found(ez_void);      // 新增：對接尋找結果 [cite: 2026-03-20]
EZ_API u64     ez_db_recno(ez_void);      // 新增：獲取當前 RECNO [cite: 2026-03-20]
EZ_API u64     ez_db_lastrec(ez_void);    // 新增：獲取總筆數 [cite: 2026-03-20]
EZ_API s32     ez_dbgoto(u64 recno);
EZ_API u32     ez_db_recsiz(ez_void);

// C. 資料操作
EZ_API s32  ez_dbseek(ez_pcstr key);
EZ_API s32  ez_dbappend(ez_pcvoid buffer);
EZ_API s32  ez_get_record(ez_pvoid buffer);
EZ_API s32  ez_dbcommit(ez_void);

// D. 批次數據交割 (dba.c 核心)
EZ_API s32 ez_dbget_batch_alloc(EZ_RESULT_SET* out_set, ez_pcvoid key);
EZ_API ez_void ez_free_result(EZ_RESULT_SET* set);

// E. 輔助工具與防禦 [cite: 2026-03-20]
EZ_API f64  ez_core_get_progress(ez_void);
EZ_API s32  ez_db_verify_schema(EZ_WORKAREA* wa, u32 expected_hash);

// F. 跨平台 I/O 入口 (供 dba.c 調用) [cite: 2026-03-20]
EZ_API s32  io_safe_read(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size);

EZ_API u32 ez_util_compute_hash(ez_pcvoid data, u32 len);

#endif