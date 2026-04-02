#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../source/ez_engine.h"
#include "ez_table_daily.h" // 對齊您提供的 Compact 結構

#define CSV_SRC "daily_2026-03-19.csv"
#define DB_FULL "daily_full.ebf"
#define EXPORT_DAT "stock_2330.dat"

// 簡單的 CSV 切割工具
void _parse_csv_row(char* line, char** cols) {
    int i = 0;
    char* token = strtok(line, ",");
    while (token && i < 8) {
        cols[i++] = token;
        token = strtok(NULL, ",\r\n");
    }
}

int main() {
    // 1. 定義符合 ez_table_daily.h 的 Schema
    EZ_FIELD_MAP schema[] = {
        {"TradeDate", 'D', 10, 0, 0}, {"StockCode", 'C', 10, 0, 0}, 
        {"StockName", 'C', 20, 0, 0}, {"Volume",    'N', 12, 0, 0}, 
        {"Amount",    'N', 12, 2, 0}, {"Open",      'N', 10, 2, 0}, 
        {"High",      'N', 10, 2, 0}, {"Low",       'N', 10, 2, 0}, 
        {"Close",     'N', 10, 2, 0}, {"Diff",      'N', 10, 2, 0}, 
        {"Count",     'N', 10, 2, 0}
    };

    printf("🏗️  [Phase 1] Creating EBF Database...\n");
    if (ez_dbcreate(DB_FULL, schema) != EZ_SUCCESS) return -1;

    ez_dbselect(0);
    if (ez_dbuse(DB_FULL, NULL) != EZ_SUCCESS) return -1;

    // 2. 讀取 CSV 並寫入 (包含複合鍵邏輯與白名單過濾)
    FILE* fp = fopen(CSV_SRC, "r");
    if (!fp) { printf("❌ CSV Source Not Found!\n"); return -1; }

    char line[1024];
    fgets(line, sizeof(line), fp); // 跳過 Header

    printf("📥 [Phase 2] Importing CSV Data...\n");
    while (fgets(line, sizeof(line), fp)) {
        char* cols[8];
        _parse_csv_row(line, cols);
        
        // 透過 REPLACE 觸發 Ingress 白名單清洗
        ez_dbreplace("StockCode", cols[0]);
        ez_dbreplace("TradeDate", cols[7]);
        ez_dbreplace("Close",     cols[5]);
        ez_dbappend(NULL, 1); 
    }
    fclose(fp);

    // 3. 全指令測試：SEEK 2330 並輸出緊湊 .DAT
    printf("🔍 [Phase 3] Seeking '2330' & Vector Exporting...\n");
    ez_dbsetorder(1); // 假設已掛載索引
    
    if (ez_dbseek("2330") == EZ_SUCCESS) {
        u32 count = 100; // 預計提貨筆數
        EZ_DAILY_TABLE* results = malloc(sizeof(EZ_DAILY_TABLE) * count);

        // 🚀 執行向量化交割 (確認物理對齊)
        if (ez_db_get_record_vector(results, &count, sizeof(EZ_DAILY_TABLE), ez_true) == EZ_SUCCESS) {
            FILE* df = fopen(EXPORT_DAT, "wb");
            fwrite(results, sizeof(EZ_DAILY_TABLE), count, df);
            fclose(df);
            printf("✅ Success: %u records exported to %s\n", count, EXPORT_DAT);
        }
        free(results);
    }

    ez_dbclose_all();
    printf("🏁 [Full Test Complete]\n");
    return 0;
}