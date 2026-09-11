<?php
/**
 * ez_stress_master.php - EDB 2.0 CLI Physical Stress Test & Benchmarking Script
 * 
 * =================================================================
 * [非網頁 CLI 版本環境配置與執行說明 / CLI Execution Guide]
 * 
 * 1. 修改 php.ini (開啟 FFI 擴充與權限):
 *    --------------------------------------------------------------
 *    extension_dir = "ext"
 *    extension=ffi
 *    ffi.enable = true
 * 
 * 2. 驗證 FFI 是否啟用成功 (在 Terminal 執行):
 *    --------------------------------------------------------------
 *    php -r "var_dump(extension_loaded('ffi'));"   
 *    # 必須顯示: bool(true)
 * 
 * 3. CLI 執行方式 (Command Line Execution):
 *    --------------------------------------------------------------
 *    cd ffi/php
 *    php ez_stress_master.php
 * =================================================================
 */

// 1. 自動搜尋 C 核心 DLL / .so (相容 Windows / Linux 與不同編譯輸出目錄)
$is_win = PHP_OS_FAMILY === 'Windows';
$ds = DIRECTORY_SEPARATOR;

$possible_paths = [
    __DIR__ . $ds . ($is_win ? 'ez_dbengine.dll' : 'libez_dbengine.so'),
    __DIR__ . "{$ds}..{$ds}..{$ds}build_win{$ds}Debug{$ds}ez_dbengine.dll",
    __DIR__ . "{$ds}..{$ds}..{$ds}build_win{$ds}Release{$ds}ez_dbengine.dll",
    __DIR__ . "{$ds}..{$ds}..{$ds}build_win{$ds}ez_dbengine.dll",
    __DIR__ . "{$ds}..{$ds}..{$ds}build_linux{$ds}libez_dbengine.so",
];

$lib_path = null;
foreach ($possible_paths as $p) {
    if (file_exists($p)) {
        $lib_path = realpath($p);
        break;
    }
}

if (!extension_loaded('ffi')) {
    die("🚨 [ERROR] PHP FFI 擴充未啟用，請在 php.ini 中開啟 ffi.enable=true\n");
}

if (!$lib_path) {
    $target_name = $is_win ? 'ez_dbengine.dll' : 'libez_dbengine.so';
    die("🚨 [ERROR] 找不到 C 核心共享庫 [{$target_name}]，請確認已放置於 build_win 或 php 目錄中。\n");
}

// 2. FFI C 結構體與 API 宣告 (uint8_t type 用於相容 PHP 8.3 char/int 賦值型態)
$ffi = FFI::cdef("
    typedef uint64_t u64;
    typedef uint32_t u32;
    typedef double   f64;
    typedef float    f32;
    typedef int      EZ_STATUS;

    typedef struct __attribute__((packed)) {
        char     name[52];     /* 52 Bytes */
        uint8_t  type;         /* 1 Byte   */
        uint32_t len;          /* 4 Bytes  */
        uint8_t  dec;          /* 1 Byte   */
        uint8_t  storage;      /* 1 Byte   */
        uint32_t offset;       /* 4 Bytes  */
        uint8_t  zbf_sequence; /* 1 Byte   */
    } EZ_FIELD_NODE;

    typedef struct {
        u64 total_records;
        u32 field_count;
        u32 record_size;
    } EZ_MIGRATE_REPORT;

    typedef struct {
        char date[10];
        char code[12];
        char name[36];
        u32  trade_volume;
        f64  trade_amount;
        f32  open;
        f32  high;
        f32  low;
        f32  close;
        f32  diff;
        u32  trade_count;
    } DAILY_RECORD;

    EZ_STATUS ez_db_create(const char* filename, EZ_FIELD_NODE* fdt);
    u64       ez_db_open(const char* filename, EZ_MIGRATE_REPORT* rep);
    void      ez_db_dump_workarea(u64 handle);
    EZ_STATUS ez_db_append(u64 handle, const char* line, u32 count, const char* delim);
    EZ_STATUS ez_db_commit(u64 handle);
    EZ_STATUS ez_db_create_index(u64 handle, const char* idx_name, const char* field_name, int is_unique);
    EZ_STATUS ez_db_seek_by_tag(u64 handle, const char* idx_name, const char* key);
    u32       ez_db_recsize(u64 handle);
    EZ_STATUS ez_db_get_record(u64 handle, u32 tag_id, const char* tag_name, char* record_buf, u32 rec_size, int include_deleted);
    EZ_STATUS ez_db_skip(u64 handle, u32 tag_id, const char* tag_name, int step);
    int       ez_db_close_all(void);
", $lib_path);

// 物理常數與全域設定
define('TEST_DB', 'ez_full_stress.ebf');
define('CSV_FILE', __DIR__ . '/daily_2026-03-19.csv');
define('NUM_THREADS', 4);
define('EZ_SUCCESS', 0);

function get_tick(): float {
    return hrtime(true) / 1e6; // 轉換為毫秒 (ms)
}

function dbg_print(string $format, ...$args): void {
    if (!empty($args)) {
        vprintf($format . "\n", $args);
    } else {
        echo $format . "\n";
    }
}

function TRACE_EXEC(FFI $ffi, int $h, string $func, ...$args): int {
    $ts = get_tick();
    $res = $ffi->$func($h, ...$args);
    $te = get_tick();
    $elapsed = $te - $ts;
    dbg_print("<<< %-18s | Res: %d | Time: %10.3f ms", $func, (int)$res, $elapsed);
    return $res;
}

function data_to_rec(string $raw_ebf, FFI\CData $rec): void {
    $rec->date = substr($raw_ebf, 0, 10);
    $rec->code = substr($raw_ebf, 10, 12);
    $rec->name = substr($raw_ebf, 22, 36);

    $rec->trade_volume = (int)trim(substr($raw_ebf, 58, 10));
    $rec->trade_amount = (float)trim(substr($raw_ebf, 68, 12));
    $rec->open         = (float)trim(substr($raw_ebf, 80, 8));
    $rec->high         = (float)trim(substr($raw_ebf, 88, 8));
    $rec->low          = (float)trim(substr($raw_ebf, 96, 8));
    $rec->close        = (float)trim(substr($raw_ebf, 104, 8));
    $rec->diff         = (float)trim(substr($raw_ebf, 112, 8));
    $rec->trade_count  = (int)trim(substr($raw_ebf, 120, 8));
}

function dump_daily_record(FFI\CData $rec): void {
    dbg_print("╔═══════════════════════════════════════════════════════════════════╗");
    dbg_print("║  [DAILY_RECORD_VIEW] 測試端 PHP/C 結構體欄位實體分析                ║");
    dbg_print("╠═══════════════════════════════════════════════════════════════════╣");
    dbg_print("  │ [00] 交易日期   (date)         ➔ \"%s\"", FFI::string($rec->date));
    dbg_print("  │ [01] 證券代碼   (code)         ➔ \"%s\"", FFI::string($rec->code));
    dbg_print("  │ [02] 證券名稱   (name)         ➔ \"%s\"", FFI::string($rec->name));
    dbg_print("  ├─────────────────────────────────────────────────────────────────┤");
    dbg_print("  │ [03] 成交股數  (trade_volume) ➔ %u", $rec->trade_volume);
    dbg_print("  │ [04] 成交金額  (trade_amount) ➔ %.2f", $rec->trade_amount);
    dbg_print("  │ [05] 開盤價    (open)         ➔ %.2f", $rec->open);
    dbg_print("  │ [06] 最高價    (high)         ➔ %.2f", $rec->high);
    dbg_print("  │ [07] 最低價    (low)          ➔ %.2f", $rec->low);
    dbg_print("  │ [08] 收盤價    (close)        ➔ %.2f", $rec->close);
    dbg_print("  │ [09] 漲跌價差  (diff)         ➔ %.2f", $rec->diff);
    dbg_print("  │ [10] 成交筆數  (trade_count)  ➔ %u", $rec->trade_count);
    dbg_print("  ├─────────────────────────────────────────────────────────────────┤");
    dbg_print("  ╚═════════════════════════════════════════════════════════════════╝");
}

function run_4bucket_stress_test(FFI $ffi, int $h, string $csv_filename): void {
    $buckets = array_fill(0, NUM_THREADS, []);
    $total_records = 0;

    dbg_print("=== [4-Bucket Stress] Parsing CSV and Distributing into Buckets ===");

    if (file_exists($csv_filename)) {
        $fp = fopen($csv_filename, 'r');
        fgets($fp); // 跳過 CSV 標頭
        while (($line = fgets($fp)) !== false) {
            $target_bucket = $total_records % NUM_THREADS;
            $buckets[$target_bucket][] = rtrim($line, "\r\n");
            $total_records++;
        }
        fclose($fp);
    } else {
        dbg_print("[WARNING] CSV file not found, generating 10,000 mock records...");
        for ($i = 0; $i < 10000; $i++) {
            $buckets[$i % NUM_THREADS][] = "2026-03-19,0050,元大台灣50,1523000,213220000.00,140.00,141.50,139.80,141.00,1.00,1250";
            $total_records++;
        }
    }

    for ($i = 0; $i < NUM_THREADS; $i++) {
        dbg_print("  ├─► Bucket [%d] loaded with %d records", $i, count($buckets[$i]));
    }

    dbg_print("=== [4-Bucket Stress] Executing Workers for ez_db_append ===");

    $total_start = get_tick();
    $worker_times = [];

    // CLI 批次順序注入處理
    for ($t = 0; $t < NUM_THREADS; $t++) {
        $ts = get_tick();
        foreach ($buckets[$t] as $line) {
            $ffi->ez_db_append($h, $line, 1, ",");
        }
        $te = get_tick();
        $worker_times[$t] = $te - $ts;
    }

    $total_end = get_tick();
    $total_ms = $total_end - $total_start;

    dbg_print("╔═══════════════════════════════════════════════════════════════════╗");
    dbg_print("║  [4-THREAD BUCKET STRESS REPORT]                                  ║");
    dbg_print("╠═══════════════════════════════════════════════════════════════════╣");

    for ($i = 0; $i < NUM_THREADS; $i++) {
        dbg_print("  │ Thread [%d] Execution Time: %8.3f ms (%d recs)", 
                  $i, $worker_times[$i] ?? 0, count($buckets[$i]));
    }

    $tps = $total_ms > 0 ? ($total_records * 1000.0) / $total_ms : 0;
    dbg_print("  ├─────────────────────────────────────────────────────────────────┤");
    dbg_print("  │ Total Injected Records : %u", $total_records);
    dbg_print("  │ Total Elapsed Time     : %8.3f ms", $total_ms);
    dbg_print("  │ Overall Throughput     : %8.2f TPS", $tps);
    dbg_print("╚═══════════════════════════════════════════════════════════════════╝");

    $ffi->ez_db_commit($h);
}

// ---------------------------------------------------------------------
// 主流程進入點 (Main Entry Point)
// ---------------------------------------------------------------------
$t_start = get_tick();

$fdt = $ffi->new("EZ_FIELD_NODE[12]");
$fields = [
    ["date",         'C', 10, 0],
    ["code",         'C', 12, 0],
    ["name",         'C', 36, 0],
    ["trade_volume", 'N', 10, 0],
    ["trade_amount", 'N', 12, 2],
    ["open",         'N',  8, 2],
    ["high",         'N',  8, 2],
    ["low",          'N',  8, 2],
    ["close",        'N',  8, 2],
    ["diff",         'N',  8, 2],
    ["trade_count",  'N',  8, 0],
];

foreach ($fields as $idx => $f) {
    FFI::memcpy($fdt[$idx]->name, $f[0], strlen($f[0]));
    $fdt[$idx]->type = ord($f[1]);
    $fdt[$idx]->len  = $f[2];
    $fdt[$idx]->dec  = $f[3];
    $fdt[$idx]->storage      = 0; // 0: Inline
    $fdt[$idx]->offset       = 0; // 預設 0 (引擎會自動計算)
    $fdt[$idx]->zbf_sequence = 0;
}
$fdt[11]->type = 0; // Null terminator

dbg_print("=== EDB 2.0 Physical Stress Test: Calibration & API Alignment ===");

if (!file_exists(TEST_DB)) {
    $status = $ffi->ez_db_create(TEST_DB, $fdt);
    dbg_print("[DEBUG] ez_db_create: %d", $status);
    if ($status !== EZ_SUCCESS) exit(-1);
}

usleep(10 * 1000); // 10ms

$m_rep = $ffi->new("EZ_MIGRATE_REPORT");
$h = $ffi->ez_db_open(TEST_DB, FFI::addr($m_rep));
if (!$h) die("[ERROR] Cannot open DB handle.\n");

$ffi->ez_db_dump_workarea($h);

run_4bucket_stress_test($ffi, $h, CSV_FILE);

TRACE_EXEC($ffi, $h, "ez_db_create_index", "idx_code", "code", 1);

if ($ffi->ez_db_seek_by_tag($h, "idx_code", "0050") === EZ_SUCCESS) {
    $rec_size = $ffi->ez_db_recsize($h);
    if ($rec_size <= 0) {
        dbg_print("[ERROR] record size not available!!");
        exit(-1);
    }

    $raw_buffer = $ffi->new("char[{$rec_size}]");
    $buf_rec    = $ffi->new("DAILY_RECORD");
    $count      = 0;

    // 指定使用 idx_code 軌道依節點順序讀取記錄
    while ($ffi->ez_db_get_record($h, 0, "idx_code", $raw_buffer, $rec_size, 0) === EZ_SUCCESS) {
        $php_raw_str = FFI::string($raw_buffer, $rec_size);
        data_to_rec($php_raw_str, $buf_rec);

        if (strncmp(FFI::string($buf_rec->code), "0050", 4) !== 0) break;

        dump_daily_record($buf_rec);
        $count++;

        // 依據 idx_code 軌道跳至下一個節點
        if ($ffi->ez_db_skip($h, 0, "idx_code", 1) !== EZ_SUCCESS) break;
    }

    dbg_print(">>> 0050 Rolling Read Count: %d", $count);
}

$ffi->ez_db_close_all();

$t_end = get_tick();
dbg_print("Total Performance: %10.3f ms", $t_end - $t_start);