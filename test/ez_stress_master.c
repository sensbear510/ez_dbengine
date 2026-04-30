#define _POSIX_C_SOURCE 199309L /* 🎯 Critical: Force Linux to enable POSIX 1993 real-time extensions */
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
    #include <io.h>
    #define F_OK 0
    #define access _access
#else
    #include <unistd.h>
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
            case 4:  rec->trade_amount = (uint64_t)atoll(token); break;
            case 5:  rec->open  = (uint32_t)atof(token); break;
            case 6:  rec->high  = (uint32_t)atof(token); break;
            case 7:  rec->low   = (uint32_t)atof(token); break;
            case 8:  rec->close = (uint32_t)atof(token); break;
            case 9:  rec->diff  = (int32_t)atof(token); break;
            case 10: rec->trade_count = (uint32_t)atoll(token); break;
        }
        token = strtok_r(NULL, ",", &saveptr);
    }
}

int file_exists(const char *filename) {    
    return access(filename, F_OK) == 0;
}

FILE* g_debug_log_out = NULL;

int main() {
    EZ_MIGRATE_REPORT m_rep;
    EZ_TICK t_start, t_end, s, e;
    get_tick(&t_start);    

    /* * [Step 1] Physical Ignition: Initialize the I/O Engine 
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
    EZ_FIELD_MAP fdt[] = {
        { "date", 'C', 10, 0, 0 }, { "code", 'C', 12, 0, 10 }, { "name", 'C', 36, 0, 22 },
        { "trade_volume", 'N', 8, 0, 58 }, { "trade_amount", 'N', 12, 0, 66 },
        { "open", 'N', 8, 2, 78 }, { "high", 'N', 8, 2, 86 }, { "low", 'N', 8, 2, 94 },
        { "close", 'N', 8, 2, 102 }, { "diff", 'N', 8, 2, 110 },
        { "trade_count", 'N', 6, 0, 118 }, { "check_sum", 'N', 4, 0, 124 }, { {0}, 0, 0, 0, 0 }
    };

    dbg_print("=== EDB 2.0 Physical Stress Test: Calibration & API Alignment ===\n");
    
    /* 🎯 Verification 1: ez_dbcreate alignment */
    if !file_exists(TEST_DB) {
        EZ_STATUS status = ez_dbcreate(TEST_DB, fdt);    
        dbg_print("ez_dbcreate: %d\n", status);
        // disable non used in release mode
        (void)status;
    }
    
    /* 🎯 Verification 2: ez_dbuse with migration report support */
    uint64_t h = ez_dbuse(TEST_DB, &m_rep);
    if (!h) return -1;

    FILE* fp = fopen(CSV_FILE, "r");
    if (!fp) return -1;
    char line[2048]; 
    if (fgets(line, sizeof(line), fp) == NULL) {
        fprintf(stderr, "Error: Cannot read CSV header.\n");
        fclose(fp);
        ez_dbclose_all();
        return -1;
    }

    /* Batch Data Injection */
    int total = 0;
    (void)total;
    get_tick(&s);
    while (fgets(line, sizeof(line), fp)) {
        DAILY_RECORD rec; memset(&rec, 0, sizeof(DAILY_RECORD));
        parse_to_rec(line, &rec);
        /* 🎯 Verification 3: Atomic ez_dbappend with NULL delimiter support */
        ez_dbappend(h, &rec, 1, NULL);
        total++;
    }
    get_tick(&e);
    dbg_print(">>> Total Injected (%d records) Time: %8.3f ms\n", total, get_ms(s, e));
    fclose(fp);

    /* Indexing and Re-indexing Performance Validation */
    TRACE_EXEC(h, ez_dbcreate_index, "idx_code.edx", "code");
    TRACE_EXEC(h, ez_dbreindex);

    /* 🎯 Verification 4: ez_dbseek_by_tag automated navigation */
    if (ez_dbseek_by_tag(h, "idx_code.edx", "0050") == EZ_SUCCESS) {
        DAILY_RECORD buf;
        int count = 0;
        (void)count;
        /* 🎯 Verification 5: ez_get_record physical boundary defense (include_deleted: false) */
        while (ez_get_record(h, &buf, sizeof(DAILY_RECORD), false) == EZ_SUCCESS) {
            if (strncmp(buf.code, "0050", 4) != 0) break;
            count++;
            if (ez_dbskip(h, 1) != EZ_SUCCESS) break;
        }
        dbg_print(">>> 0050 Rolling Read Count: %d\n", count);
    }

    /* Schema Evolution Test */
    EZ_FIELD_MAP new_fdt[] = {
        { "date", 'C', 10, 0, 0 }, { "code", 'C', 6, 0, 10 }, { "close", 'N', 8, 2, 16 }, { {0}, 0, 0, 0, 0 }
    };
    /* 🎯 Verification 6: ez_dbalter Heavy-mode physical reconstruction support */
    TRACE_EXEC(h, ez_dbalter, "ez_final.ebf", new_fdt, &m_rep);

    /* 🎯 Verification 7: Total system shutdown and resource cleanup */
    ez_dbclose_all();

    get_tick(&t_end);
    dbg_print("\nTotal Performance: %10.3f ms\n", get_ms(t_start, t_end));

    return 0;
}