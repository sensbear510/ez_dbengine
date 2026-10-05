<?php
/**
 * ez_stress_master.php -  Web Edition
 * 結合 PHP FFI C 核心物理引擎與 網頁壓力測試儀表板
 * =================================================================
 *       [系統環境配置與執行說明 / System Setup & Execution Guide]
 *       
 *       1. 修改 php.ini (開啟 FFI 擴充與權限):
 *          --------------------------------------------------------------
 *          extension_dir = "ext"
 *          extension=ffi
 *          ffi.enable = true
 *          
 *       2. 驗證 FFI 是否啟用成功 (在 Terminal 執行):
 *          --------------------------------------------------------------
 *          php -r "var_dump(extension_loaded('ffi'));"   
 *          # 必須顯示: bool(true)
 *          
 *       3. 啟動網頁伺服器 (Web Server Startup):
 *          --------------------------------------------------------------
 *          cd ffi/php
 *          php -S localhost:8900
 *          
 *       4. 瀏覽器存取網址 (Browser Access URL):
 *          --------------------------------------------------------------
 *          http://localhost:8900/ez_stress_master_html.php
 *       ================================================================= -->
 */
// -----------------------------------------------------------------------------
// [後端 API 處理區] 接收前端 AJAX 請求並執行 FFI 壓力測試
// -----------------------------------------------------------------------------

require_once __DIR__ . '/ez_dbengine.php';

use EzDB\EzDBEngine;
use EzDB\Field;

if (isset($_GET['action'])) {
    ob_start();
    header('Content-Type: application/json; charset=utf-8');

    $action = $_GET['action'];

    if ($action === 'run_stress') {
        $testDb  = 'ez_full_stress.ebf';
        $csvFile = __DIR__ . '/daily_2026-03-19.csv';

        // 徹底清理舊資料庫檔案
        $dir = __DIR__;
        $files = scandir($dir);
        if ($files !== false) {
            foreach ($files as $f) {
                $ext = strtolower(pathinfo($f, PATHINFO_EXTENSION));
                if ($ext === 'ebf' || $ext === 'edx') {
                    $target = $dir . DIRECTORY_SEPARATOR . $f;
                    if (is_file($target)) @unlink($target);
                }
            }
        }

        try {
            $schema = [
                new Field("date",         'C', 10, 0),
                new Field("code",         'C', 12, 0),
                new Field("name",         'C', 36, 0),
                new Field("trade_volume", 'N', 10, 0),
                new Field("trade_amount", 'N', 12, 2),
                new Field("open",         'N',  8, 2),
                new Field("high",         'N',  8, 2),
                new Field("low",          'N',  8, 2),
                new Field("close",        'N',  8, 2),
                new Field("diff",         'N',  8, 2),
                new Field("trade_count",  'N',  8, 0)
            ];

            $createSt = EzDBEngine::create($testDb, $schema);
            if ($createSt !== 0) {
                throw new Exception("EzDBEngine::create failed: " . EzDBEngine::getDetailedError($createSt));
            }

            $db = new EzDBEngine($testDb);

            // 讀取 CSV
            $buckets = [[], [], [], []];
            $totalRecords = 0;
            if (file_exists($csvFile)) {
                $fp = fopen($csvFile, 'r');
                fgets($fp);
                while (($line = fgets($fp)) !== false) {
                    $buckets[$totalRecords % 4][] = rtrim($line, "\r\n");
                    $totalRecords++;
                }
                fclose($fp);
            } else {
                for ($i = 0; $i < 10000; $i++) {
                    $buckets[$i % 4][] = "2026-03-19,0050,元大台灣50,1523000,213220000.00,140.00,141.50,139.80,141.00,1.00,1250";
                    $totalRecords++;
                }
            }

            // 寫入壓測
            $tStart = hrtime(true);
            $threadTimes = [];
            for ($t = 0; $t < 4; $t++) {
                $ts = hrtime(true);
                foreach ($buckets[$t] as $line) {
                    $st = $db->append($line, 1, ",");
                    if ($st !== 0) {
                        throw new Exception("Worker {$t} append error: " . EzDBEngine::getDetailedError($st));
                    }
                }
                $threadTimes[$t] = (hrtime(true) - $ts) / 1e6;
            }

            $commitSt = $db->commit();
            if ($commitSt !== 0) {
                throw new Exception("commit error: " . EzDBEngine::getDetailedError($commitSt));
            }
            $totalMs = (hrtime(true) - $tStart) / 1e6;

            // 建立索引
            $tIdx = hrtime(true);
            $idxSt = $db->createIndex("idx_code", "code", true);
            if ($idxSt !== 0) {
                throw new Exception("createIndex error: " . EzDBEngine::getDetailedError($idxSt));
            }
            $indexMs = (hrtime(true) - $tIdx) / 1e6;

            $db->close();

            $tps = $totalMs > 0 ? ($totalRecords * 1000.0) / $totalMs : 0;
            ob_end_clean();

            echo json_encode([
                'status' => 'success',
                'total_records' => $totalRecords,
                'total_ms' => round($totalMs, 3),
                'tps' => round($tps, 2),
                'index_ms' => round($indexMs, 3),
                'threads' => array_map(function($ms, $idx) use ($buckets) {
                    return [
                        'id' => $idx,
                        'recs' => count($buckets[$idx]),
                        'time_ms' => round($ms, 3)
                    ];
                }, $threadTimes, array_keys($threadTimes))
            ]);
            exit;

        } catch (Exception $e) {
            ob_end_clean();
            echo json_encode(['status' => 'error', 'message' => $e->getMessage()]);
            exit;
        }
    }
}
?>