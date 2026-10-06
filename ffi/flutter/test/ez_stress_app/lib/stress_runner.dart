// ignore_for_file: non_constant_identifier_names

import 'dart:async';
import 'dart:io';
import 'dart:isolate';
import 'dart:ffi';
// ✅ 標準化 Package 載入
import 'package:ez_dbengine/ez_dbengine.dart';

// 壓測報告數據
class StressReport {
  final int totalRecords;
  final double totalElapsedMs;
  final double tps;
  final List<double> threadTimesMs;
  final List<String> logs;

  StressReport({
    required this.totalRecords,
    required this.totalElapsedMs,
    required this.tps,
    required this.threadTimesMs,
    required this.logs,
  });
}

// 傳遞給 Worker Isolate 的參數
class WorkerPayload {
  final int dbHandle;
  final List<String> lines;
  final int threadId;
  final SendPort replyPort;

  WorkerPayload(this.dbHandle, this.lines, this.threadId, this.replyPort);
}

// --- Worker Isolate (對應 C 語言的 ez_append_worker) ---
void _ezAppendWorker(WorkerPayload payload) {
  // 每個 Isolate 建立一個 EzDB 實例來調用 FFI API
  final ezDb = EzDB();
  final stopwatch = Stopwatch()..start();
  int errorCount = 0;

  for (final line in payload.lines) {
    // 呼叫 append API (指定分隔符號為 CSV 的逗號 ",") 並檢查狀態碼
    final int st = ezDb.append(payload.dbHandle, line, delimiter: ',');
    if (st != 0) {
      errorCount++;
      // 印出由 C 核心診斷系統回傳的精確錯誤描述
      stderr.writeln('[Worker ${payload.threadId} Error] ${ezDb.getDetailedError(st)}');
    }
  }

  stopwatch.stop();

  payload.replyPort.send({
    'threadId': payload.threadId,
    'elapsedMs': stopwatch.elapsedMicroseconds / 1000.0,
    'errorCount': errorCount,
  });
}

// --- 壓測主控制器 ---
class StressRunner {
  static Future<StressReport> runFullStressTest(String csvPath, Function(String) onLog) async {
    final logs = <String>[];
    void log(String msg) {
      logs.add(msg);
      onLog(msg);
    }

    final ezDb = EzDB();
    const testDb = "ez_full_stress.ebf";
    const testedx1 = "ez_full_stress_idx_code.edx";
    const testedx2 = "ez_full_stress_idx_date.edx";
    final ebf_file = File(testDb);
    if (await ebf_file.exists()) {
      await ebf_file.delete();
    }
    final edx1_file = File(testedx1);
    if (await edx1_file.exists()) {
      await edx1_file.delete();
    }
    final edx2_file = File(testedx2);
    if (await edx2_file.exists()) {
      await edx2_file.delete();
    }

    log("=== EDB 2.0 Physical Stress Test (Flutter FFI Master) ===");

    // 1. Schema 定義 (對應 ez_stress_master.c 的 fdt)
    final fields = [
      const EzField("date", 'C', 10),
      const EzField("code", 'C', 12),
      const EzField("name", 'C', 36),
      const EzField("trade_volume", 'N', 10),
      const EzField("trade_amount", 'N', 12, 2),
      const EzField("open", 'N', 8, 2),
      const EzField("high", 'N', 8, 2),
      const EzField("low", 'N', 8, 2),
      const EzField("close", 'N', 8, 2),
      const EzField("diff", 'N', 8, 2),
      const EzField("trade_count", 'N', 8),
    ];

    // 2. 建檔 ezDb.create
    log("[DEBUG] 建立 DB Schema: $testDb");
    final status = ezDb.create(testDb, fields);
    if (status != 0) {
      throw Exception("ezDb.create 失敗: ${ezDb.getDetailedError(status)}");
    }

    // 3. 開檔 ezDb.use
    final dbHandle = ezDb.use(testDb, nullptr);
    if (dbHandle == 0) {
      throw Exception("ezDb.use 開啟資料庫失敗: ${ezDb.lastError()}");
    }

    ezDb.dumpWorkarea(dbHandle);

    // 4. 讀取 CSV 並進行 4-Bucket Round-Robin 分配
    final csvFile = File(csvPath);
    if (!csvFile.existsSync()) {
      throw Exception("找不到 CSV 檔案: $csvPath");
    }

    final lines = await csvFile.readAsLines();
    if (lines.isEmpty) throw Exception("CSV 檔案內容為空");

    // 跳過 CSV Header 列，並清理每行行尾可能殘留的換行空白
    final dataLines = lines.skip(1).map((l) => l.trim()).where((l) => l.isNotEmpty).toList();
    log("=== [4-Bucket Stress] 讀取 CSV 完成，共 ${dataLines.length} 筆 ===");

    final List<List<String>> buckets = List.generate(4, (_) => []);
    for (int i = 0; i < dataLines.length; i++) {
      buckets[i % 4].add(dataLines[i]);
    }

    for (int i = 0; i < 4; i++) {
      log("  ├─► Bucket [$i] 載入 ${buckets[i].length} 筆資料");
    }

    // 5. 啟動 4 個 Worker Isolates 進行並行 ezDb.append
    log("=== [4-Bucket Stress] 啟動 4 個 Worker Isolates 進行並行寫入 ===");
    final totalStopwatch = Stopwatch()..start();

    final List<Future<Map<String, dynamic>>> workerFutures = [];
    for (int t = 0; t < 4; t++) {
      final receivePort = ReceivePort();
      final payload = WorkerPayload(dbHandle, buckets[t], t, receivePort.sendPort);
      Isolate.spawn(_ezAppendWorker, payload);
      workerFutures.add(receivePort.first.then((res) => res as Map<String, dynamic>));
    }

    final results = await Future.wait(workerFutures);
    totalStopwatch.stop();

    final double totalMs = totalStopwatch.elapsedMicroseconds / 1000.0;
    final List<double> threadTimes = List.filled(4, 0.0);

    for (final res in results) {
      final tId = res['threadId'] as int;
      final eMs = res['elapsedMs'] as double;
      threadTimes[tId] = eMs;
      log("  │ Thread [$tId] 執行時間: ${eMs.toStringAsFixed(3)} ms (${buckets[tId].length} 筆)");
    }

    final totalInjected = dataLines.length;
    final double overallTps = (totalInjected * 1000.0) / totalMs;

    log("╔═══════════════════════════════════════════════════════════════════╗");
    log("║  [4-THREAD BUCKET STRESS REPORT]                                  ║");
    log("╠═══════════════════════════════════════════════════════════════════╣");
    log("  │ 總注入資料筆數 : $totalInjected");
    log("  │ 總執行時間     : ${totalMs.toStringAsFixed(3)} ms");
    log("  │ 整體吞吐量 (TPS): ${overallTps.toStringAsFixed(2)} TPS");
    log("╚═══════════════════════════════════════════════════════════════════╝");

    final int commitSt = ezDb.commit(dbHandle);
    if (commitSt != 0) {
      log("[WARN] ezDb.commit 回傳非零狀態: ${ezDb.getDetailedError(commitSt)}");
    }

    // 6. 建立 Tag 索引 (idx_code -> code)
    log("=== 建立 Tag 索引 (idx_code -> code) ===");
    final int idxSt = ezDb.createIndex(dbHandle, "idx_code", "code", isUnique: true);
    if (idxSt != 0) {
      log("[ERROR] createIndex 失敗: ${ezDb.getDetailedError(idxSt)}");
    }

    // 7. 搜尋 2330 並利用 EzRecordReader 解析內容
    log("=== 執行 seekByName 搜尋 '2330' ===");
    if (ezDb.seekByName(dbHandle, "idx_code", ["2330"])) {
      int count = 0;

      while (true) {
        // 使用 EzRecordReader 直讀二進位 Buffer
        final reader = ezDb.readRecord(dbHandle);
        if (reader == null) break;

        final code = reader.stringAt(10, 12);
        if (!code.startsWith("2330")) break;

        final date = reader.stringAt(0, 10);
        final name = reader.stringAt(22, 36);
        final closePrice = reader.doubleAt(104, 8);

        count++;
        log("  [讀取成功 #$count] 日期: $date | 代碼: $code | 名稱: $name | 收盤價: $closePrice");

        if (ezDb.skip(dbHandle, 1) != 0) break;
      }
      log(">>> 2330 滾動讀取完成，共找到: $count 筆記錄");
    } else {
      log("[INFO] 搜尋 2330 未找到符合的紀錄");
    }

    // 8. 關閉資料庫
    ezDb.closeAll();
    log("所有作業完成，資料庫已安全關閉。");

    return StressReport(
      totalRecords: totalInjected,
      totalElapsedMs: totalMs,
      tps: overallTps,
      threadTimesMs: threadTimes,
      logs: logs,
    );
  }
}
