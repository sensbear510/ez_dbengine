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
    #include <pthread.h>
    #define GetCurrentDir getcwd
#endif

#include "ez_def.h"

#define NUM_THREADS 4
#define MAX_LINES_PER_BUCKET 50000
#define LINE_BUF_SIZE 2048

/* Structure to hold bucket data for each worker thread */
typedef struct {
    u64 db_handle;
    char (*lines)[LINE_BUF_SIZE]; /* Pointer to 2D array allocated for lines */
    u32 line_count;
    u32 thread_id;
    double elapsed_ms;
} EZ_THREAD_BUCKET;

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
 * data_to_rec
 * Physical CSV Parser: Maps CSV tokens to the DAILY_RECORD memory structure.
 * Handles quoted strings and type casting for numeric fields.
 */
void data_to_rec(const char* raw_ebf, DAILY_RECORD* rec) {
if (!raw_ebf || !rec) return;
    memset(rec, 0, sizeof(DAILY_RECORD));

    EXTRACT_STR(rec->date, 0, 10);
    EXTRACT_STR(rec->code, 10, 12);
    EXTRACT_STR(rec->name, 22, 36);

    rec->trade_volume = (u32)EXTRACT_NUM(58, 10);
    rec->trade_amount = (f64)EXTRACT_NUM(68, 12);
    rec->open         = (f32)EXTRACT_NUM(80, 8);
    rec->high         = (f32)EXTRACT_NUM(88, 8);
    rec->low          = (f32)EXTRACT_NUM(96, 8);
    rec->close        = (f32)EXTRACT_NUM(104, 8);
    rec->diff         = (f32)EXTRACT_NUM(112, 8);
    rec->trade_count  = (u32)EXTRACT_NUM(120, 8);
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
    dbg_print("║  [DAILY_RECORD_VIEW] 測試端 C 結構體欄位實體分析                    ║");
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
    dbg_print("  ╚═════════════════════════════════════════════════════════════════╝");
}

/* Cross-platform Thread Worker Function */
#ifdef _WIN32
    DWORD WINAPI ez_append_worker(LPVOID arg)
#else
    void* ez_append_worker(void* arg)
#endif
{
    EZ_THREAD_BUCKET* bucket = (EZ_THREAD_BUCKET*)arg;
    EZ_TICK ts, te;
    get_tick(&ts);

    /* Core execution: Each thread loops through its assigned bucket */
    for (u32 i = 0; i < bucket->line_count; i++) {
        ez_dbappend(bucket->db_handle, bucket->lines[i], 1, (ez_pstr)",");
    }

    get_tick(&te);
    bucket->elapsed_ms = get_ms(ts, te);
    return 0;
}

/* --------------------------------------------------------------------- */
/* Example usage inside main()                                           */
/* --------------------------------------------------------------------- */
void run_4bucket_stress_test(u64 h, const char* csv_filename) {
    FILE* fp = fopen(csv_filename, "r");
    if (!fp) {
        dbg_print("[ERROR] Cannot open CSV file: %s", csv_filename);
        return;
    }

    /* Allocate memory for 4 buckets */
    EZ_THREAD_BUCKET buckets[NUM_THREADS];
    for (int i = 0; i < NUM_THREADS; i++) {
        buckets[i].db_handle = h;
        buckets[i].line_count = 0;
        buckets[i].thread_id = i;
        buckets[i].elapsed_ms = 0.0;
        buckets[i].lines = malloc(MAX_LINES_PER_BUCKET * sizeof(*buckets[i].lines));
        if (!buckets[i].lines) {
            dbg_print("[ERROR] Failed to allocate memory for bucket %d", i);
            fclose(fp);
            return;
        }
    }

    char line_buf[LINE_BUF_SIZE];

    /* Skip CSV Header line */
    if (fgets(line_buf, sizeof(line_buf), fp) == NULL) {
        fclose(fp);
        return;
    }

    dbg_print("=== [4-Bucket Stress] Parsing CSV and Distributing into Buckets ===");
    
    /* Stage 1: Main Thread reads file and distributes lines Round-Robin into 4 buckets */
    u32 total_records = 0;
    while (fgets(line_buf, sizeof(line_buf), fp)) {
        u32 target_bucket = total_records % NUM_THREADS;
        u32 line_idx = buckets[target_bucket].line_count;

        if (line_idx < MAX_LINES_PER_BUCKET) {
            strncpy(buckets[target_bucket].lines[line_idx], line_buf, LINE_BUF_SIZE - 1);
            buckets[target_bucket].lines[line_idx][LINE_BUF_SIZE - 1] = '\0';
            buckets[target_bucket].line_count++;
            total_records++;
        } else {
            dbg_print("[WARNING] Bucket %u is full!", target_bucket);
            break;
        }
    }
    fclose(fp);

    for (int i = 0; i < NUM_THREADS; i++) {        
        dbg_print("  ├─► Bucket [%d] loaded with %u records", i, buckets[i].line_count);
    }

    dbg_print("=== [4-Bucket Stress] Spawning 4 Worker Threads for ez_dbappend ===");
    
    EZ_TICK total_start, total_end;
    get_tick(&total_start);

    /* Stage 2: Spawn 4 Parallel Worker Threads */
    #ifdef _WIN32
        HANDLE threads[NUM_THREADS];
        for (int t = 0; t < NUM_THREADS; t++) {
            threads[t] = CreateThread(NULL, 0, ez_append_worker, &buckets[t], 0, NULL);
        }
        /* Wait for all threads to complete */
        WaitForMultipleObjects(NUM_THREADS, threads, TRUE, INFINITE);
        for (int t = 0; t < NUM_THREADS; t++) {
            CloseHandle(threads[t]);
        }
    #else
        pthread_t threads[NUM_THREADS];
        for (int t = 0; t < NUM_THREADS; t++) {
            pthread_create(&threads[t], NULL, ez_append_worker, &buckets[t]);
        }
        /* Wait for all threads to complete */
        for (int t = 0; t < NUM_THREADS; t++) {
            pthread_join(threads[t], NULL);
        }
    #endif

    get_tick(&total_end);
    double total_ms = get_ms(total_start, total_end);

    /* Stage 3: Summary and Performance Metrics */
    dbg_print("╔═══════════════════════════════════════════════════════════════════╗");
    dbg_print("║  [4-THREAD BUCKET STRESS REPORT]                                  ║");
    dbg_print("╠═══════════════════════════════════════════════════════════════════╣");
    
    
    for (int i = 0; i < NUM_THREADS; i++) {
        dbg_print("  │ Thread [%d] Execution Time: %8.3f ms (%u recs)", 
                  i, buckets[i].elapsed_ms, buckets[i].line_count);
    }
    
    dbg_print("  ├─────────────────────────────────────────────────────────────────┤");
    dbg_print("  │ Total Injected Records : %u", total_records);
    dbg_print("  │ Total Elapsed Time     : %8.3f ms", total_ms);
    dbg_print("  │ Overall Throughput     : %8.2f TPS", (total_records * 1000.0) / total_ms);
    dbg_print("╚═══════════════════════════════════════════════════════════════════╝");

    ez_dbcommit(h);

    (void)total_ms;
    /* Cleanup bucket memory */
    for (int i = 0; i < NUM_THREADS; i++) {
        free(buckets[i].lines);
    }
}

FILE* g_debug_log_out = NULL;

int main() {
    EZ_MIGRATE_REPORT m_rep;
    EZ_TICK t_start, t_end;
    get_tick(&t_start);    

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
        { {0},              0,  0, 0 }
    };    

    dbg_print("=== EDB 2.0 Physical Stress Test: Calibration & API Alignment ===");
    
    /* ez_dbcreate alignment */
    if (!file_exists(TEST_DB)) {
        EZ_STATUS status = ez_dbcreate(TEST_DB, fdt);    
        dbg_print("[DEBUG] ez_dbcreate: %d", status);
        if (status != EZ_SUCCESS) exit(-1);
        // disable non used in release mode
        (void)status;
    }
    #ifdef _WIN32
        Sleep(10);         /* Windows ：The unit is milliseconds. (10ms) */
    #else
        usleep(10 * 1000); /* Android/Linux ：The unit is microseconds，10ms = 10,000us */
    #endif    
    /* ez_dbuse with migration report support */    
    uint64_t h = ez_dbuse(TEST_DB, &m_rep); 
    if (!h) return -1;
    ez_db_debug_dump_workarea(h);

    run_4bucket_stress_test(h,CSV_FILE);

    //FILE* fp = fopen(CSV_FILE, "r");
    //if (!fp) return -1;
    //char line[2048]; 
    //if (fgets(line, sizeof(line), fp) == NULL) {
    //    dbg_print("Error: Cannot read CSV header.");        
    //    fclose(fp);
    //    ez_dbclose_all();
    //    return -1;
    //}
    ///* Batch Data Injection */
    //int total = 0;
    //(void)total;

    //EZ_TICK s,e;      
    //get_tick(&s);        
    //while (fgets(line, sizeof(line), fp)) {
    //    //dbg_print("read source data %s, length = %d",line,(u32)strlen(line));
    //    ez_dbappend(h,line,1,(ez_pstr)",");
    //    total++;        
    //}
    //get_tick(&e);
    //dbg_print(">>> Total Injected (%d records) Time: %8.3f ms", total, get_ms(s, e));
    //fclose(fp);

    /* Indexing and Re-indexing Performance Validation */
    TRACE_EXEC(h, ez_dbcreate_index, "idx_code", "code", ez_true);

    /* ez_dbseek_by_tag automated navigation */
    if (ez_dbseek_by_tag(h, "idx_code", "0050") == EZ_SUCCESS) {
        DAILY_RECORD buf;
        int count = 0;
        (void)count;
        const u32 rec_size = get_record_size(h);
        if (rec_size <= 0) {
            dbg_print("[ERROR] record size not available!!");
            return -1;
        }
        char *record = (char *)malloc(rec_size);
        if (!record) {
            dbg_print("[ERROR] Out of memory !!");
            return -1;
        }
        memset(record,0,rec_size);
        /* ez_get_record physical boundary defense (include_deleted: false) */
        while (ez_get_record(h, record, rec_size, false) == EZ_SUCCESS) {
            data_to_rec(record,&buf);
            if (strncmp(buf.code, "0050", 4) != 0) break;
            dump_daily_record(&buf);            
            count++;
            memset(record,0,rec_size);
            if (ez_dbskip(h, 1) != EZ_SUCCESS) break;
        }
        dbg_print(">>> 0050 Rolling Read Count: %d\n", count);
        free(record);
    }
    

    /* Schema Evolution Test */
    //EZ_FIELD_NODE new_fdt[] = {
    //    { "date", 'C', 10, 0, 0  }, 
    //    { "code", 'C',  6, 0, 10 }, 
    //    { "close",'N',  8, 2, 16 }, 
    //    { {0},      0,  0, 0, 0  }
    //};
    ///* ez_dbalter Heavy-mode physical reconstruction support */
    //TRACE_EXEC(h, ez_dbalter, "ez_final.ebf", new_fdt, &m_rep);

    /* Total system shutdown and resource cleanup */
    ez_dbclose_all();

    get_tick(&t_end);
    dbg_print("Total Performance: %10.3f ms\n", get_ms(t_start, t_end));

    return 0;
}