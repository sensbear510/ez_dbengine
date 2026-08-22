/* =================================================================================
 * 📁 FILE: ez_stress_master.cpp
 * ---------------------------------------------------------------------------------
 * C++ Object-Oriented Multi-Threaded Stress Test Benchmark for ez_dbengine  
 * ---------------------------------------------------------------------------------
 * MSVC Windows Build
 *  cl /std:c++17 /EHsc /O2 ez_stress_master.cpp ez_dbengine.cpp /I. /Fe:ez_stress_master.exe ez_engine.lib
 *  turn to project root run build_windows_android.bat built
 * ---------------------------------------------------------------------------------
 * Linux / macOS (GCC / Clang) Build
 * 
 * export LD_LIBRARY_PATH=.:$LD_LIBRARY_PATH
 *  g++ -std=c++17 -O3 ez_stress_master.cpp ez_dbengine.cpp \
 *    -I. -L. -lez_engine -lpthread \
 *    -o ez_stress_master
 * =================================================================================
 */ 
#define _CRT_SECURE_NO_WARNINGS

#include <iostream>
#include <fstream>
#include <vector>
#include <string>
#include <cstring>
#include <chrono>
#include <thread>
#include <iomanip>
#include <memory>

#include "ez_dbengine.hpp"
#include "ez_table_daily.h"


/* Physical Constant Definitions */
#define TEST_DB              "ez_full_stress.ebf"
#define CSV_FILE             "daily_2026-03-19.csv"
#define NUM_THREADS          4
#define MAX_LINES_PER_BUCKET 50000
#define LINE_BUF_SIZE        2048

/* High-precision timing using C++ std::chrono */
using Clock = std::chrono::high_resolution_clock;

inline double get_elapsed_ms(Clock::time_point start, Clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
}

/* Structure to hold bucket data for each worker thread */
struct ThreadBucket {
    ez::EzDatabase* db{nullptr};
    char (*lines)[LINE_BUF_SIZE]{nullptr}; /* Pointer to 2D line array */
    uint32_t line_count{0};
    uint32_t thread_id{0};
    double elapsed_ms{0.0};
};

/**
 * @brief Utility function to check if a file exists on disk
 */
bool file_exists(const std::string& filename) {
    std::ifstream f(filename.c_str());
    return f.good();
}

/**
 * @brief Parses raw database payload memory into the DAILY_RECORD C/C++ structure
 */
void data_to_rec(const char* raw_ebf, DAILY_RECORD* rec) {
    if (!raw_ebf || !rec) return;
    std::memset(rec, 0, sizeof(DAILY_RECORD));

    EXTRACT_STR(rec->date, 0, 10);
    EXTRACT_STR(rec->code, 10, 12);
    EXTRACT_STR(rec->name, 22, 36);

    rec->trade_volume = static_cast<u32>(EXTRACT_NUM(58, 10));
    rec->trade_amount = static_cast<f64>(EXTRACT_NUM(68, 12));
    rec->open         = static_cast<f32>(EXTRACT_NUM(80, 8));
    rec->high         = static_cast<f32>(EXTRACT_NUM(88, 8));
    rec->low          = static_cast<f32>(EXTRACT_NUM(96, 8));
    rec->close        = static_cast<f32>(EXTRACT_NUM(104, 8));
    rec->diff         = static_cast<f32>(EXTRACT_NUM(112, 8));
    rec->trade_count  = static_cast<u32>(EXTRACT_NUM(120, 8));
}

/**
 * @brief Formatted ASCII inspector for dump analysis
 */
void dump_daily_record(const DAILY_RECORD* rec) {
    if (!rec) {
        std::cout << "🚨 [DUMP_ERROR] DAILY_RECORD pointer is NULL" << std::endl;
        return;
    }

    std::cout << "╔═══════════════════════════════════════════════════════════════════╗\n";
    std::cout << "║  [DAILY_RECORD_VIEW] Daily Record Structure Dump                  ║\n";
    std::cout << "╠═══════════════════════════════════════════════════════════════════╣\n";
    std::cout << "  │ [00] Date             ➔ \"" << std::string(rec->date, strnlen(rec->date, 10)) << "\"\n";
    std::cout << "  │ [01] Code             ➔ \"" << std::string(rec->code, strnlen(rec->code, 12)) << "\"\n";
    std::cout << "  │ [02] Name             ➔ \"" << std::string(rec->name, strnlen(rec->name, 36)) << "\"\n";
    std::cout << "  ├─────────────────────────────────────────────────────────────────┤\n";
    std::cout << "  │ [03] Trade Volume     ➔ " << rec->trade_volume << "\n";
    std::cout << "  │ [04] Trade Amount     ➔ " << std::fixed << std::setprecision(2) << rec->trade_amount << "\n";
    std::cout << "  │ [05] Open Price       ➔ " << rec->open << "\n";
    std::cout << "  │ [06] High Price       ➔ " << rec->high << "\n";
    std::cout << "  │ [07] Low Price        ➔ " << rec->low << "\n";
    std::cout << "  │ [08] Close Price      ➔ " << rec->close << "\n";
    std::cout << "  │ [09] Price Diff       ➔ " << rec->diff << "\n";
    std::cout << "  │ [10] Trade Count      ➔ " << rec->trade_count << "\n";
    std::cout << "  ╚═══════════════════════════════════════════════════════════════════╝" << std::endl;
}

/**
 * @brief Thread Worker Function executing parallel batch insertions
 */
void ez_append_worker(ThreadBucket* bucket) {
    if (!bucket || !bucket->db) return;

    auto ts = Clock::now();

    for (uint32_t i = 0; i < bucket->line_count; ++i) {
        bucket->db->append_record(bucket->lines[i], 1, const_cast<char*>(","));
    }

    auto te = Clock::now();
    bucket->elapsed_ms = get_elapsed_ms(ts, te);
}

/**
 * @brief Executes 4-thread bucket stress testing using standard C++ threads
 */
void run_4bucket_stress_test(ez::EzDatabase& db, const std::string& csv_filename) {
    std::ifstream fp(csv_filename);
    if (!fp.is_open()) {
        std::cerr << "[ERROR] Cannot open CSV file: " << csv_filename << std::endl;
        return;
    }

    /* Allocate memory for 4 thread buckets */
    std::vector<ThreadBucket> buckets(NUM_THREADS);
    for (int i = 0; i < NUM_THREADS; ++i) {
        buckets[i].db = &db;
        buckets[i].line_count = 0;
        buckets[i].thread_id = i;
        buckets[i].elapsed_ms = 0.0;
        buckets[i].lines = static_cast<char(*)[LINE_BUF_SIZE]>(std::malloc(MAX_LINES_PER_BUCKET * sizeof(*buckets[i].lines)));
        if (!buckets[i].lines) {
            std::cerr << "[ERROR] Failed to allocate memory for bucket " << i << std::endl;
            return;
        }
    }

    std::string line_buf;

    /* Skip CSV Header line */
    if (!std::getline(fp, line_buf)) {
        fp.close();
        return;
    }

    std::cout << "=== [4-Bucket Stress] Parsing CSV and Distributing into Buckets ===" << std::endl;

    /* Stage 1: Round-Robin line distribution */
    uint32_t total_records = 0;
    while (std::getline(fp, line_buf)) {
        uint32_t target_bucket = total_records % NUM_THREADS;
        uint32_t line_idx = buckets[target_bucket].line_count;

        if (line_idx < MAX_LINES_PER_BUCKET) {
            std::strncpy(buckets[target_bucket].lines[line_idx], line_buf.c_str(), LINE_BUF_SIZE - 1);
            buckets[target_bucket].lines[line_idx][LINE_BUF_SIZE - 1] = '\0';
            buckets[target_bucket].line_count++;
            total_records++;
        } else {
            std::cout << "[WARNING] Bucket " << target_bucket << " is full!" << std::endl;
            break;
        }
    }
    fp.close();

    for (int i = 0; i < NUM_THREADS; ++i) {
        std::cout << "  ├─► Bucket [" << i << "] loaded with " << buckets[i].line_count << " records" << std::endl;
    }

    std::cout << "=== [4-Bucket Stress] Spawning 4 Worker Threads for append_record ===" << std::endl;

    auto total_start = Clock::now();

    /* Stage 2: Spawn std::thread instances */
    std::vector<std::thread> worker_threads;
    worker_threads.reserve(NUM_THREADS);

    for (int t = 0; t < NUM_THREADS; ++t) {
        worker_threads.emplace_back(ez_append_worker, &buckets[t]);
    }

    /* Wait for all worker threads to join */
    for (auto& th : worker_threads) {
        if (th.joinable()) {
            th.join();
        }
    }

    auto total_end = Clock::now();
    double total_ms = get_elapsed_ms(total_start, total_end);

    /* Stage 3: Performance Report Metrics */
    std::cout << "╔═══════════════════════════════════════════════════════════════════╗\n";
    std::cout << "║  [4-THREAD BUCKET STRESS REPORT]                                  ║\n";
    std::cout << "╠═══════════════════════════════════════════════════════════════════╣\n";

    for (int i = 0; i < NUM_THREADS; ++i) {
        std::cout << "  │ Thread [" << i << "] Execution Time: "
                  << std::setw(8) << std::fixed << std::setprecision(3) << buckets[i].elapsed_ms
                  << " ms (" << buckets[i].line_count << " recs)\n";
    }

    std::cout << "  ├─────────────────────────────────────────────────────────────────┤\n";
    std::cout << "  │ Total Injected Records : " << total_records << "\n";
    std::cout << "  │ Total Elapsed Time     : " << std::setw(8) << std::fixed << std::setprecision(3) << total_ms << " ms\n";
    std::cout << "  │ Overall Throughput     : " << std::setw(8) << std::fixed << std::setprecision(2) << ((total_records * 1000.0) / total_ms) << " TPS\n";
    std::cout << "╚═══════════════════════════════════════════════════════════════════╝" << std::endl;

    db.commit();

    /* Free bucket memory */
    for (int i = 0; i < NUM_THREADS; ++i) {
        std::free(buckets[i].lines);
    }
}

bool ezfile_exists(const std::string& filename) {
    std::ifstream f(filename.c_str());
    return f.good(); // 👈 若檔案為 0 位元組或權限受限，good() 可能回傳 false
}

int main() {
    auto t_start = Clock::now();

    std::remove(TEST_DB);
    std::remove("ez_full_stress_dx_code.edx");
    std::remove("ez_full_stress_dx_date.edx");
    
    /* Target Field Definition Table (FDT) */
    std::vector<EZ_FIELD_NODE> fdt = {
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
        { "trade_count",  'N',  8, 0 }
    };

    std::cout << "=== EDB 2.0 Physical Stress Test (C++ OO FFI Version) ===" << std::endl;

    /* Create Database File if it doesn't exist */
    if (!ezfile_exists(TEST_DB)) {
        if (!ez::EzDatabase::create_table(TEST_DB, fdt)) {
            std::cerr << "[ERROR] ez_dbcreate failed!" << std::endl;
            return -1;
        }
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(10));

    try {
        /* Open dataset using RAII EzDatabase class */
        ez::EzDatabase db = ez::EzDatabase::open_table(TEST_DB);

        /* Execute 4-Thread Bucket Stress Ingestion */
        run_4bucket_stress_test(db, CSV_FILE);

        /* Indexing Test */
        auto idx_start = Clock::now();
        bool idx_res = db.create_index("idx_code", "code", true);
        auto idx_end = Clock::now();

        std::cout << "<<< create_index | Res: " << (idx_res ? "SUCCESS" : "FAILED")
                  << " | Time: " << std::fixed << std::setprecision(3) << get_elapsed_ms(idx_start, idx_end) << " ms\n";

        /* Index Seek & Rolling Read Test */
        if (db.seek_by_tag("idx_code", "2330")) {
            DAILY_RECORD buf;
            int count = 0;
            uint32_t rec_size = db.get_record_size();

            if (rec_size > 0) {
                std::vector<char> record_payload(rec_size, '\0');

                while (db.get_record(record_payload.data(), rec_size, false)) {
                    data_to_rec(record_payload.data(), &buf);
                    if (std::strncmp(buf.code, "2330", 4) != 0) break;

                    dump_daily_record(&buf);
                    count++;

                    std::memset(record_payload.data(), 0, record_payload.size());
                    if (!db.skip(1)) break;
                }
                std::cout << ">>> 2330 Rolling Read Count: " << count << std::endl;
            }
        }

        // RAII destructor automatically handles ez_dbclose(m_handle) upon leaving scope

    } catch (const std::exception& e) {
        std::cerr << "[EXCEPTION] " << e.what() << std::endl;
        return -1;
    }

    auto t_end = Clock::now();
    std::cout << "Total Performance: " << std::fixed << std::setprecision(3) << get_elapsed_ms(t_start, t_end) << " ms" << std::endl;

    return 0;
}