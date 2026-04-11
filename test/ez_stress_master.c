#ifndef _WIN32
    #define _GNU_SOURCE    // 🚀 必須在所有 include 之前，解鎖 usleep
    #include <unistd.h>    
    #include <pthread.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 1. 物理路徑與跨平台執行緒處理 */
#ifdef _WIN32
    #include <windows.h>
    #define GET_TID() GetCurrentThreadId()
    #define SLEEP_MS(ms) Sleep(ms)
#else
    #include <pthread.h>
    #include <unistd.h>    
    #define GET_TID() (unsigned int)pthread_self()
    #define SLEEP_MS(ms) usleep(ms * 1000)
#endif

/* 確保使用正斜線，或編譯時下 -I../source */
#include "ez_engine.h"
#include "ez_table_daily.h" // 這裡定義了 DAILY_RECORD

#define TEST_DB "master_audit.ebf"
#define TEST_NDX "master_audit.ndx"

/* ERROR 捕捉宏：
   - 捕捉 API 回傳碼 (res != 0)
   - 噴出執行前後的物理足跡 
*/
#define TRACE_API(h, cmd, ...) do { \
    printf("\n[Thread %X] >>> PRE-TEST : %s\n", GET_TID(), #cmd); \
    int res = cmd(h, ##__VA_ARGS__); \
    if (res != 0) { \
        printf("[Thread %X] !!! [ERROR 1] API FAILURE: %s 回傳錯誤代碼 %d\n", GET_TID(), #cmd, res); \
    } else { \
        printf("[Thread %X] <<< POST-TEST: %s (Success)\n", GET_TID(), #cmd); \
    } \
} while(0)

void* audit_worker(void* arg) {
    uint64_t h = *(uint64_t*)arg;
    DAILY_RECORD rec; // 已正確引用 ez_table_daily.h

    for (int i = 0; i < 5; i++) {
        // --- A. 導航 API 測試 ---
        TRACE_API(h, ez_dbgotop);
        TRACE_API(h, ez_dbgoto, 9999); // 故意觸發 ERROR：超出範圍的導航

        // --- B. 物理指紋防禦測試 [ERROR 2] ---
        printf("[Thread %X] >>> PRE-TEST : ez_get_record (Audit Check)\n", GET_TID());
        if (ez_get_record(h, &rec, sizeof(rec))) {
            printf("[Thread %X] <<< POST-TEST: Audit Pass (Symbol: %s)\n", GET_TID(), rec.name);
        } else {
            printf("[Thread %X] !!! [ERROR 2] PHYSICAL AUDIT FAILED: 指紋校驗失敗或 I/O 錯誤\n", GET_TID());
        }

        // --- C. 搜尋與提交 ---
        TRACE_API(h, ez_dbseek, "2330");
        TRACE_API(h, ez_dbcommit);
        SLEEP_MS(50);
    }
    return NULL;
}

const char* ez_get_error_str(EZ_STATUS status) {
    switch (status) {
        case EZ_SUCCESS:          return "OK: Operation completed successfully.";
        case EZ_ERR_INVALID_WA:   return "ERROR: Handle map cannot find this Workarea.";
        case EZ_ERR_IO_ERROR:    return "ERROR: Physical disk read/write failure.";
        case EZ_ERR_MALLOC:      return "ERROR: System out of memory for buffer.";
        case EZ_ERR_NOT_FOUND:   return "NOT_FOUND: Key does not exist in index.";
        case EZ_ERR_VERIFY:      return "CRITICAL: Data corruption detected by Hash.";
        case EZ_ERR_ORDER_NOT_SET: return "LOGIC: current_order is zero. Set index first.";
        case EZ_ERR_SCHEMA:      return "STRUCT: File schema hash does not match engine.";
        case EZ_ERR_KEY_MISMATCH: return "PARAM: Search key size vs Tag key_len mismatch.";
        default:                 return "UNKNOWN: An undefined error occurred.";
    }
}

int main() {
    printf("=== EBF 2.0 FULL API MASTER AUDIT v3 START ===\n");
    EZ_MIGRATE_REPORT report = {0};
    // [Step 1] 建立與影子掛載 (CREATE/USE)
    EZ_FIELD_MAP daily_field_map[] = {
        /* 欄位名稱 (16B), 型態, 長度, 小數位, Offset(由引擎填寫) */
        
        // --- [A] 字串區 ---
        { "date",         'D', 12, 0, 0 },  // YYYY-MM-DD (10B + 2B Padding)
        { "code",         'C', 12, 0, 12 },  // 證券代號
        { "name",         'C', 22, 0, 24 },  // 證券名稱 (UTF-8)

        // --- [B] 數值區 ---
        // 注意：引擎會將數值以 Character-based 儲存，所以長度需足夠容納字串
        { "trade_volume", 'N', 12, 0, 46 },  // 成交股數
        { "trade_amount", 'N', 16, 0, 58 },  // 成交金額 (U64)
        { "open",         'N', 8,  2, 74 },  // 開盤價 (x100)
        { "high",         'N', 8,  2, 82 },  // 最高價
        { "low",          'N', 8,  2, 90 },  // 最低價
        { "close",        'N', 8,  2, 98 },  // 收盤價
        { "diff",         'N', 8,  2, 106 },  // 漲跌價差
        { "trade_count",  'N', 10, 0, 114 },  // 成交筆數

        // --- [C] 結尾填充 ---
        { "check_sum",    'N', 4,  0, 124 },  // 湊滿 128B 的最後 4B

        { {0}, 0, 0, 0, 0 } // 🌟 必須以空節點結尾，供引擎判定 FDT 結束
    };

    EZ_STATUS status = ez_dbcreate(TEST_DB,daily_field_map);
    if (status != EZ_SUCCESS) {
        printf("%s\n", ez_get_error_str(status) );
        return 0;
    }
    uint64_t h_main = ez_dbuse(TEST_DB,&report);

    // [Step 2] 重型維護指令測試 (API 覆蓋)    
    TRACE_API(h_main, ez_dbcreate_index, TEST_NDX, "date+code");
    TRACE_API(h_main, ez_dbreindex); // 影子索引重建
    // 範例：定義一個新的測試結構（具體名稱請參照你的 ez_def.h 或相關標頭）
    // 確保它符合你追求的 4K 物理對齊邏輯

    EZ_FIELD_NODE new_fdt[] = {
        { .name = "code",   .type = 'C', .len = 6,  .offset = 0 },
        { .name = "name", .type = 'C', .len = 20, .offset = 6 },
        { .type = 0 } // 結束標記 (視你的 ez_dbalter 邏輯而定)
    };
    ez_addr fdt_addr = (ez_addr)new_fdt;
    TRACE_API(h_main, ez_dbalter, TEST_DB, (EZ_FIELD_MAP*)fdt_addr, &report);// 物理結構演進 (最容易出錯的地方)    
    

    // [Step 3] 多工對撞 (Windows/Linux 並行)
#ifdef _WIN32
    HANDLE t1 = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)audit_worker, &h_main, 0, NULL);
    WaitForSingleObject(t1, INFINITE);
#else
    pthread_t t1;
    pthread_create(&t1, NULL, audit_worker, &h_main);
    pthread_join(t1, NULL);
#endif

    // [Step 4] 清理與資源回收
    TRACE_API(h_main, ez_dbpack, TEST_DB);
    
    ez_dbclose_all();

    printf("\n=== 審計結束：請確認是否有噴出 [ERROR 1] 或 [ERROR 2] ===\n");
    return 0;
}