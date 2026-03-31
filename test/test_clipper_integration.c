#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ez_engine.h"
#include "ez_table_daily.h" // 引用您提供的 compact 結構

// 測試設定
#define CSV_SRC      "daily_2026-03-19.csv"
#define DB_INDIV     "daily_indiv.ebf"
#define DB_BULK      "daily_bulk.ebf"
#define EXPORT_DAT   "stock_2330.dat"
#define TARGET_STOCK "2330"

// 模擬 CSV 解析與複合鍵拼接
void process_csv_to_ebf() {
    // 1. 定義 Schema (精確對齊 ez_table_daily.h 物理長度)
    EZ_FIELD_MAP schema[] = {
        {"StockCode", 'C', 10, 0, 0},
        {"StockName", 'C', 20, 0, 0},
        {"Open",      'N', 10, 2, 0},
        {"High",      'N', 10, 2, 0},
        {"Low",       'N', 10, 2, 0},
        {"Close",     'N', 10, 2, 0},
        {"Volume",    'N', 12, 0, 0},
        {"TradeDate", 'D', 10, 0, 0},
        {"", 0, 0, 0, 0}
    };

    // 2. 創世：建立兩個物理檔案
    if (ez_dbcreate(DB_INDIV, schema) != EZ_SUCCESS) return;
    if (ez_dbcreate(DB_BULK, schema) != EZ_SUCCESS) return;

    FILE* fp = fopen(CSV_SRC, "r");
    if (!fp) { printf("Error: CSV not found\n"); return; }

    char line[1024];
    fgets(line, sizeof(line), fp); // 讀取 Header: StockCode,StockName,Open...

    // 準備工作區與緩衝
    ez_dbselect(0); ez_dbuse(DB_INDIV, NULL); // Area 0: 逐筆
    ez_dbselect(1); ez_dbuse(DB_BULK, NULL);  // Area 1: 批次
    
    u32 stride = ez_db_recsiz(); // 取得動態跨距
    u8* bulk_buf = (u8*)calloc(100, stride);
    u32 bulk_idx = 0;

    printf("⏳ Processing CSV into EBF...\n");

    while (fgets(line, sizeof(line), fp)) {
        // 簡單 CSV 解析 (以逗號分隔)
        char* cols[8];
        char* token = strtok(line, ",");
        int c = 0;
        while (token && c < 8) {
            cols[c++] = token;
            token = strtok(NULL, ",");
        }

        if (c < 8) continue;

        // 建立複合鍵測試：TradeDate + StockCode (物理拼接)
        // 雖然我們存入個別欄位，但 Clipper 索引會掃描這段連續記憶體
        
        // --- 策略 A: 逐筆新增 (Area 0) ---
        ez_dbselect(0);
        // 使用您的轉值矩陣與白名單過濾寫入
        ez_dbreplace("StockCode", cols[0]);
        ez_dbreplace("StockName", cols[1]);
        // ... 其他欄位以此類推 ...
        ez_dbappend(NULL, 1); 

        // --- 策略 B: 批次新增 (暫存至 Area 1 緩衝) ---
        // 這裡模擬將資料轉換為 EZ_RECORD 格式存入 bulk_buf
        // ... 實作邏輯 ...
        bulk_idx++;

        if (bulk_idx >= 100) {
            ez_dbselect(1);
            ez_dbappend(bulk_buf, 100); // 批量噴射
            bulk_idx = 0;
        }
    }

    free(bulk_buf);
    fclose(fp);
    ez_dbclose_all(); // 安全關閉
}

void run_clipper_full_commands() {
    printf("\n🔍 Starting Full Clipper Command Test...\n");
    ez_dbselect(0);
    ez_dbuse(DB_INDIV, NULL);

    // 測試 1: GO TOP / BOTTOM
    ez_dbgotop();
    printf("  [GOTO] Top RecNo: %llu\n", ez_db_recno());
    
    ez_dbgobottom();
    printf("  [GOTO] Bottom RecNo: %llu, Total: %llu\n", ez_db_recno(), ez_db_lastrec());

    // 測試 2: SEEK 複合鍵模擬
    // 假設我們已手動建立過 StockCode 的索引
    ez_dbsetorder(1);
    if (ez_dbseek(TARGET_STOCK) == EZ_SUCCESS) {
        printf("  [SEEK] Found Stock %s at RecNo %llu\n", TARGET_STOCK, ez_db_recno());
        
        // 測試 3: SKIP 導航
        ez_dbskip(1);
        printf("  [SKIP] Next Record RecNo: %llu\n", ez_db_recno());

        // 測試 4: 輸出符合 ez_table_daily.h 的 .DAT
        printf("  [EXPORT] Exporting to Compact .DAT...\n");
        u32 fetch_count = 1000;
        EZ_DAILY_TABLE* export_ptr = (EZ_DAILY_TABLE*)malloc(sizeof(EZ_DAILY_TABLE) * fetch_count);

        // 執行向量化提取：這會驗證您的 struct_size 步進與 strip_str
        s32 res = ez_db_get_record_vector(export_ptr, &fetch_count, sizeof(EZ_DAILY_TABLE), ez_true);

        if (res == EZ_SUCCESS && fetch_count > 0) {
            FILE* df = fopen(EXPORT_DAT, "wb");
            fwrite(export_ptr, sizeof(EZ_DAILY_TABLE), fetch_count, df);
            fclose(df);
            printf("  ✅ Success: %u records saved to %s\n", fetch_count, EXPORT_DAT);
        }
        free(export_ptr);
    } else {
        printf("  ❌ SEEK Failed for %s\n", TARGET_STOCK);
    }

    ez_dbclose_all();
}

int main() {
    // 執行兩階段測試計畫
    process_csv_to_ebf();
    run_clipper_full_commands();
    return 0;
}