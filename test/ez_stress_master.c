#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
    #include <io.h>
    #include <direct.h>
    #define F_OK 0
    #define access _access
    #define GetCurrentDir _getcwd
#else
    #include <unistd.h>    
    #define GetCurrentDir getcwd
#endif

#include "ez_engine.h"
#include "ez_table_daily.h"

/* Physical Constant Definitions */
#define TEST_DB    "ez_full_stress.ebf"
#define CSV_FILE   "daily_2026-03-19.csv"
#define BATCH_SIZE 100

#ifdef _WIN32
    #include <windows.h>
    #define strtok_r strtok_s
    typedef LARGE_INTEGER EZ_TICK;
    /* Windows high-resolution performance counter */
    void get_tick(EZ_TICK* t) { QueryPerformanceCounter(t); }
    double get_ms(EZ_TICK start, EZ_TICK end) {
        LARGE_INTEGER freq; QueryPerformanceFrequency(&freq);
        return (double)(end.QuadPart - start.QuadPart) * 1000.0 / freq.QuadPart;
    }
#else
    #include <time.h>    
    typedef struct timespec EZ_TICK;
    /* POSIX monotonic clock for precise Linux/Android timing */
    void get_tick(EZ_TICK* t) { clock_gettime(CLOCK_MONOTONIC, t); }
    double get_ms(EZ_TICK start, EZ_TICK end) {
        return (end.tv_sec - start.tv_sec) * 1000.0 + (end.tv_nsec - start.tv_nsec) / 1000000.0;
    }
#endif

/**
 * TRACE_EXEC
 * Precision Execution Tracker: Aligned with C11 variadic macro syntax.
 * Captures execution status and physical time cost for each API call.
 */
#define TRACE_EXEC(h, func, ...) do { \
    EZ_TICK ts, te; \
    get_tick(&ts); \
    EZ_STATUS res = func(h, ##__VA_ARGS__); \
    get_tick(&te); \
    dbg_print("<<< %-18s | Res: %d | Time: %10.3f ms\n", #func, (int)res, get_ms(ts, te)); \
    (void)res; \
} while(0)

ez_pchar get_current_dir(char* buffer, size_t max_len) {
    return GetCurrentDir(buffer, (int)max_len);
}

/**
 * parse_to_rec
 * Physical CSV Parser: Maps CSV tokens to the DAILY_RECORD memory structure.
 * Handles quoted strings and type casting for numeric fields.
 */
void parse_to_rec(char* line, DAILY_RECORD* rec) {
    char *token, *saveptr = NULL;
    int col = 0;
    token = strtok_r(line, ",", &saveptr);
    while (token != NULL) {
        if (token[0] == '"') {
            token++;
            size_t l = strlen(token);
            if (l > 0 && token[l-1] == '"') token[l-1] = '\0';
        }
        switch(col++) {
            case 0:  strncpy(rec->date, token, 11); break;
            case 1:  strncpy(rec->code, token, 11); break;
            case 2:  strncpy(rec->name, token, 35); break;
            case 3:  rec->trade_volume = (uint32_t)atoll(token); break;
            case 4:  rec->trade_amount = (f64)atoll(token); break;
            case 5:  rec->open  = (f32)atof(token); break;
            case 6:  rec->high  = (f32)atof(token); break;
            case 7:  rec->low   = (f32)atof(token); break;
            case 8:  rec->close = (f32)atof(token); break;
            case 9:  rec->diff  = (f32)atof(token); break;
            case 10: rec->trade_count = (uint32_t)atoll(token); break;
        }
        token = strtok_r(NULL, ",", &saveptr);
    }
}

bool file_exists(const char *filename) {    
    return access(filename, F_OK) == 0;
}

/**
 * dump_daily_record
 * Purpose: Dumps the un-appended C struct fields directly for debugging.
 * Language: Output descriptions in Chinese as requested.
 */
void dump_daily_record(const DAILY_RECORD* rec) {
    if (!rec) {
        dbg_print("🚨 [DUMP_ERROR] DAILY_RECORD 指標為 NULL");
        return;
    }

    dbg_print("╔═══════════════════════════════════════════════════════════════════╗");
    dbg_print("║ 📊 [DAILY_RECORD_VIEW] 測試端 C 結構體欄位實體分析                ║");
    dbg_print("╠═══════════════════════════════════════════════════════════════════╣");
    
    /* [A] String Segment (使用 %.Xs 限制列印長度，防止字串尾端無 \0 導致髒資料) */
    dbg_print("  │ [00] 交易日期   (date)         ➔ \"%.12s\"", rec->date);
    dbg_print("  │ [01] 證券代碼   (code)         ➔ \"%.12s\"", rec->code);
    dbg_print("  │ [02] 證券名稱   (name)         ➔ \"%.36s\"", rec->name);
    dbg_print("  ├─────────────────────────────────────────────────────────────────┤");
    
    /* [B] Numeric Segment (整數與放大價格型態) */
    dbg_print("  │ [03] 成交股數  (trade_volume) ➔ %u", rec->trade_volume);
    dbg_print("  │ [04] 成交金額  (trade_amount) ➔ %.2f", rec->trade_amount);
    dbg_print("  │ [05] 開盤價    (open)         ➔ %.2f", rec->open);
    dbg_print("  │ [06] 最高價    (high)         ➔ %.2f", rec->high);
    dbg_print("  │ [07] 最低價    (low)          ➔ %.2f", rec->low);
    dbg_print("  │ [08] 收盤價    (close)        ➔ %.2f", rec->close);
    dbg_print("  │ [09] 漲跌價差  (diff)         ➔ %.2f", rec->diff);
    dbg_print("  │ [10] 成交筆數  (trade_count)  ➔ %u", rec->trade_count);
    dbg_print("  ├─────────────────────────────────────────────────────────────────┤");
    /* [C] Checksum Segment */
    dbg_print("  │ [11] 驗證碼    (check_sum)    ➔ %u",     rec->check_sum);    
    dbg_print("  ╚═════════════════════════════════════════════════════════════════╝");
}

FILE* g_debug_log_out = NULL;

int main() {
    EZ_MIGRATE_REPORT m_rep;
    EZ_TICK t_start, t_end, s, e;
    get_tick(&t_start);    

    /* * Physical Ignition: Initialize the I/O Engine 
     * Passing '1' forces Windows to use the IOCP (Overlapped) driver.
     * Use '-1' for automatic detection (IoRing on Win11+, IOCP on others).
     */
    
    /*
    s32 io_status = ez_io_init(-1);
    if (io_status != EZ_SUCCESS) {
        dbg_print("[FATAL] I/O Engine failed to ignite! Error Code: %d\n", io_status);        
        return -1;
    }
    dbg_print("[INIT] I/O Engine active. Mode: %d (1=IOCP, 0=JetMode)\n", g_io_final_mode);
    */

    /* Target Field Definition Table (FDT) for Stress Test */
    EZ_FIELD_NODE fdt[] = {
     /* { name, type, len, dec, storage, offset } -> Fully specified! */
        { "date",         'C', 10, 0 }, 
        { "code",         'C', 12, 0 }, 
        { "name",         'C', 36, 0 },
        { "trade_volume", 'N', 10, 0 }, 
        { "trade_amount", 'N', 12, 2 },
        { "open",         'N',  8, 2 }, 
        { "high",         'N',  8, 2 }, 
        { "low",          'N',  8, 2 },
        { "close",        'N',  8, 2 }, 
        { "diff",         'N',  8, 2 },
        { "trade_count",  'N',  8, 0 }, 
        { "check_sum",    'N',  8, 0 },
        { {0},              0,  0, 0 }
    };


    dbg_print("=== EDB 2.0 Physical Stress Test: Calibration & API Alignment ===");
    
    /* ez_dbcreate alignment */
    if (!file_exists(TEST_DB)) {
        EZ_STATUS status = ez_dbcreate(TEST_DB, fdt);    
        dbg_print("ez_dbcreate: %d", status);
        if (status != EZ_SUCCESS) exit(-1);
        // disable non used in release mode
        (void)status;
    }
    #ifdef _WIN32
        Sleep(10);         /* Windows 平台：單位是毫秒 (10ms) */
    #else
        usleep(10 * 1000); /* Android/Linux 平台：單位是微秒，10ms = 10,000 微秒 */
    #endif    
    /* ez_dbuse with migration report support */    
    uint64_t h = ez_dbuse(TEST_DB, &m_rep); 
    if (!h) return -1;
    ez_db_debug_dump_workarea(h);

    FILE* fp = fopen(CSV_FILE, "r");
    if (!fp) return -1;
    char line[2048]; 
    if (fgets(line, sizeof(line), fp) == NULL) {
        dbg_print("Error: Cannot read CSV header.");        
        fclose(fp);
        ez_dbclose_all();
        return -1;
    }

    /* Batch Data Injection */
    int total = 0;
    (void)total;    
    get_tick(&s);        
    while (fgets(line, sizeof(line), fp)) {
        dbg_print("read source data %s, length = %d",line,(u32)strlen(line));        
        ez_dbappend(h,&line[0],1,(ez_pstr)",");
        // clean record memory
        //DAILY_RECORD rec = {0};        
        //parse_to_rec(line, &rec);        
        //if (total % 10 == 0) {
        //    dump_daily_record(&rec);
        //}
        //dbg_print("read source data %s",line);
        //ez_dbappend(h, &rec, 1, NULL);        
        total++;        
    }
    get_tick(&e);
    dbg_print(">>> Total Injected (%d records) Time: %8.3f ms", total, get_ms(s, e));
    fclose(fp);

    /* Indexing and Re-indexing Performance Validation */
    TRACE_EXEC(h, ez_dbcreate_index, "idx_code.edx", "code");

    /* ez_dbseek_by_tag automated navigation */
    if (ez_dbseek_by_tag(h, "idx_code.edx", "0050") == EZ_SUCCESS) {
        DAILY_RECORD buf;
        int count = 0;
        (void)count;
        /* ez_get_record physical boundary defense (include_deleted: false) */
        while (ez_get_record(h, &buf, sizeof(DAILY_RECORD), false) == EZ_SUCCESS) {
            if (strncmp(buf.code, "0050", 4) != 0) break;
            count++;
            if (ez_dbskip(h, 1) != EZ_SUCCESS) break;
        }
        dbg_print(">>> 0050 Rolling Read Count: %d\n", count);
    }
    

    /* Schema Evolution Test */
    EZ_FIELD_NODE new_fdt[] = {
        { "date", 'C', 10, 0, 0  }, 
        { "code", 'C',  6, 0, 10 }, 
        { "close",'N',  8, 2, 16 }, 
        { {0},      0,  0, 0, 0  }
    };
    /* ez_dbalter Heavy-mode physical reconstruction support */
    TRACE_EXEC(h, ez_dbalter, "ez_final.ebf", new_fdt, &m_rep);

    /* Total system shutdown and resource cleanup */
    ez_dbclose_all();

    get_tick(&t_end);
    dbg_print("\nTotal Performance: %10.3f ms\n", get_ms(t_start, t_end));

    return 0;
}