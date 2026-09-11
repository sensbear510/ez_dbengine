#
# Command Line Execution 
# python -u test_ez_stress.py
#
import os
import sys
import time
import threading
from dataclasses import dataclass
from typing import List, Optional
from pathlib import Path

# --- [1. Base directory set directly to ffi/python/] ---
BASE_DIR = os.path.dirname(os.path.abspath(__file__))

if BASE_DIR not in sys.path:
    sys.path.insert(0, BASE_DIR)

from ez_dbengine import EzDBEngine, Field

# --- [2. Physical File Paths] ---
# EBF database path anchored inside ffi/python/
TEST_DB = os.path.join(BASE_DIR, "ez_full_stress.ebf")

# Input CSV source file fetched from project root
CSV_FILE = os.path.abspath(os.path.join(BASE_DIR, "..", "..", "daily_2026-03-19.csv"))
NUM_THREADS = 4


@dataclass
class DailyRecord:
    """Python representation of the C DAILY_RECORD structure (128-byte stride)."""
    date: str
    code: str
    name: str
    trade_volume: int
    trade_amount: float
    open: float
    high: float
    low: float
    close: float
    diff: float
    trade_count: int


def data_to_rec(raw_ebf: bytes) -> DailyRecord:
    """
    Physical CSV/Payload Parser:
    Maps raw record payload byte offsets directly to DailyRecord fields.
    """
    def _parse_str(b_slice: bytes) -> str:
        return b_slice.decode('utf-8', errors='ignore').strip()

    def _safe_int(b_slice: bytes) -> int:
        try:
            return int(_parse_str(b_slice))
        except ValueError:
            return 0

    def _safe_float(b_slice: bytes) -> float:
        try:
            return float(_parse_str(b_slice))
        except ValueError:
            return 0.0

    return DailyRecord(
        date=_parse_str(raw_ebf[0:10]),
        code=_parse_str(raw_ebf[10:22]),
        name=_parse_str(raw_ebf[22:58]),        # 36 Bytes Byte Slice
        trade_volume=_safe_int(raw_ebf[58:68]),  # 10 Bytes
        trade_amount=_safe_float(raw_ebf[68:80]),# 12 Bytes
        open=_safe_float(raw_ebf[80:88]),        # 8 Bytes
        high=_safe_float(raw_ebf[88:96]),        # 8 Bytes
        low=_safe_float(raw_ebf[96:104]),       # 8 Bytes
        close=_safe_float(raw_ebf[104:112]),     # 8 Bytes
        diff=_safe_float(raw_ebf[112:120]),      # 8 Bytes
        trade_count=_safe_int(raw_ebf[120:128])  # 8 Bytes
    )


def dump_daily_record(rec: DailyRecord):
    """Prints un-appended struct fields directly for debugging."""
    if not rec:
        print("🚨 [DUMP_ERROR] DailyRecord object is None")
        return

    print("╔═══════════════════════════════════════════════════════════════════╗")
    print("║  [DAILY_RECORD_VIEW] 測試端 Python 結構體欄位實體分析               ║")
    print("╠═══════════════════════════════════════════════════════════════════╣")
    print(f"  │ [00] 交易日期   (date)         ➔ \"{rec.date[:10]}\"")
    print(f"  │ [01] 證券代碼   (code)         ➔ \"{rec.code[:12]}\"")
    print(f"  │ [02] 證券名稱   (name)         ➔ \"{rec.name[:36]}\"")
    print("  ├─────────────────────────────────────────────────────────────────┤")
    print(f"  │ [03] 成交股數  (trade_volume) ➔ {rec.trade_volume}")
    print(f"  │ [04] 成交金額  (trade_amount) ➔ {rec.trade_amount:.2f}")
    print(f"  │ [05] 開盤價    (open)         ➔ {rec.open:.2f}")
    print(f"  │ [06] 最高價    (high)         ➔ {rec.high:.2f}")
    print(f"  │ [07] 最低價    (low)          ➔ {rec.low:.2f}")
    print(f"  │ [08] 收盤價    (close)        ➔ {rec.close:.2f}")
    print(f"  │ [09] 漲跌價差  (diff)         ➔ {rec.diff:.2f}")
    print(f"  │ [10] 成交筆數  (trade_count)  ➔ {rec.trade_count}")
    print("  ╚═════════════════════════════════════════════════════════════════╝")


def ez_append_worker(db: EzDBEngine, bucket: List[str], thread_id: int, metrics: list):
    """Thread Worker: Appends all lines assigned to this bucket."""
    t_start = time.perf_counter()

    for line in bucket:
        db.append(line, delimiter=",")

    t_end = time.perf_counter()
    elapsed_ms = (t_end - t_start) * 1000.0
    metrics[thread_id] = (elapsed_ms, len(bucket))


def run_4bucket_stress_test(db: EzDBEngine, csv_filename: str):
    """4-Bucket Concurrent Data Injection Stress Test."""
    if not os.path.exists(csv_filename):
        print(f"[ERROR] Cannot open CSV file: {csv_filename}")
        return

    buckets: List[List[str]] = [[] for _ in range(NUM_THREADS)]

    # Stage 1: Main Thread reads file and distributes lines Round-Robin into 4 buckets
    print("=== [4-Bucket Stress] Parsing CSV and Distributing into Buckets ===")
    total_records = 0

    with open(csv_filename, "r", encoding="utf-8") as f:
        # Skip CSV Header line
        header = f.readline()
        if not header:
            print("[ERROR] CSV file is empty!")
            return

        for line in f:
            clean_line = line.strip()
            if not clean_line:
                continue
            target_bucket = total_records % NUM_THREADS
            buckets[target_bucket].append(clean_line)
            total_records += 1

    for i in range(NUM_THREADS):
        print(f"  ├─► Bucket [{i}] loaded with {len(buckets[i])} records")

    print("=== [4-Bucket Stress] Spawning 4 Worker Threads for ez_dbappend ===")

    # Stage 2: Spawn 4 Parallel Worker Threads
    threads: List[threading.Thread] = []
    metrics = [None] * NUM_THREADS
    total_start = time.perf_counter()

    for t in range(NUM_THREADS):
        thread = threading.Thread(
            target=ez_append_worker,
            args=(db, buckets[t], t, metrics)
        )
        threads.append(thread)
        thread.start()

    for thread in threads:
        thread.join()

    total_end = time.perf_counter()
    total_ms = (total_end - total_start) * 1000.0

    # Stage 3: Summary and Performance Metrics
    print("╔═══════════════════════════════════════════════════════════════════╗")
    print("║  [4-THREAD BUCKET STRESS REPORT]                                  ║")
    print("╠═══════════════════════════════════════════════════════════════════╣")

    for i in range(NUM_THREADS):
        elapsed_ms, count = metrics[i]
        print(f"  │ Thread [{i}] Execution Time: {elapsed_ms:8.3f} ms ({count} recs)")

    tps = (total_records * 1000.0) / total_ms if total_ms > 0 else 0.0
    print("  ├─────────────────────────────────────────────────────────────────┤")
    print(f"  │ Total Injected Records : {total_records}")
    print(f"  │ Total Elapsed Time     : {total_ms:8.3f} ms")
    print(f"  │ Overall Throughput     : {tps:8.2f} TPS")
    print("╚═══════════════════════════════════════════════════════════════════╝")

    db.commit()


def main():
    
    #定義檔案路徑
    ebffile_path = Path(TEST_DB)
    edxfile_path1 = Path(os.path.join(BASE_DIR, "ez_full_stress_idx_code.edx"))
    edxfile_path2 = Path(os.path.join(BASE_DIR, "ez_full_stress_idx_date.edx"))

    Path(ebffile_path).unlink(missing_ok=True)    
    Path(edxfile_path1).unlink(missing_ok=True)
    Path(edxfile_path2).unlink(missing_ok=True)   

    t_start = time.perf_counter()

    # Target Field Definition Table (FDT) for Stress Test
    fdt = [
        Field("date", "C", 10),
        Field("code", "C", 12),
        Field("name", "C", 36),
        Field("trade_volume", "N", 10, 0),
        Field("trade_amount", "N", 12, 2),
        Field("open", "N", 8, 2),
        Field("high", "N", 8, 2),
        Field("low", "N", 8, 2),
        Field("close", "N", 8, 2),
        Field("diff", "N", 8, 2),
        Field("trade_count", "N", 8, 0)
    ]

    print("=== EDB 2.0 Physical Stress Test: Calibration & API Alignment ===")

    # Create database if not exists inside ffi/python/
    if not os.path.exists(TEST_DB):
        status = EzDBEngine.create(TEST_DB, fdt)
        print(f"[DEBUG] ez_db_create: {status}")
        if not status:
            sys.exit(-1)

    time.sleep(0.01)  # 10ms calibration sleep

    # Open database with WorkArea handle management
    with EzDBEngine(TEST_DB) as db:
        db.debug_dump_workarea()

        # Execute 4-thread bucket stress test
        run_4bucket_stress_test(db, CSV_FILE)

        # Indexing Performance Validation (Tag name remains standard "idx_code")
        t_idx_start = time.perf_counter()
        res_idx = db.create_index("idx_code", "code", is_unique=True)
        t_idx_end = time.perf_counter()
        idx_ms = (t_idx_end - t_idx_start) * 1000.0
        print(f"<<< ez_db_create_index  | Res: {res_idx} | Time: {idx_ms:10.3f} ms")

        # ez_db_seek_by_tag automated navigation test
        if db.seek_by_tag("idx_code", ["0050"]):
            rec_size = db.record_size
            if rec_size <= 0:
                print("[ERROR] Record size not available!!")
                return

            count = 0
            while True:
                # 指定使用 idx_code 軌道依節點順序讀取記錄
                record_payload = db.get_record(buffer_size=rec_size, include_deleted=False, tag_id=0, tag_name="idx_code")
                if not record_payload:
                    break

                rec = data_to_rec(record_payload)
                if not rec.code.startswith("0050"):
                    break

                dump_daily_record(rec)
                count += 1

                # 依據 idx_code 軌道跳至下一個節點
                if not db.skip(1, tag_id=0, tag_name="idx_code"):
                    break

            print(f">>> 0050 Rolling Read Count: {count}\n")

    t_end = time.perf_counter()
    total_time_ms = (t_end - t_start) * 1000.0
    print(f"Total Performance: {total_time_ms:10.3f} ms")


if __name__ == "__main__":
    main()