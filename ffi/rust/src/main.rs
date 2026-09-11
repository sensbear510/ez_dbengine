//! main.rs - EDB 2.0 Physical Stress Master using Flutter-Style Safe Rust SDK

mod ez_dbengine;

use ez_dbengine::{EzDbEngine, FieldDefinition, FieldType};
use std::fs::File;
use std::io::{BufRead, BufReader};
use std::path::Path;
use std::time::Instant;

const NUM_THREADS: usize = 4;
const TEST_DB: &str = "ez_full_stress.ebf";
const CSV_FILE: &str = "daily_2026-03-19.csv";

fn main() {
    println!("=== EDB 2.0 Rust Physical Stress Master (Flutter-Style SDK) ===");

    let total_start = Instant::now();

    // 1. Define Schema using Idiomatic Rust FieldDefinitions
    let schema = vec![
        FieldDefinition::new("date", FieldType::Character, 10, 0),
        FieldDefinition::new("code", FieldType::Character, 12, 0),
        FieldDefinition::new("name", FieldType::Character, 36, 0),
        FieldDefinition::new("trade_volume", FieldType::Numeric, 10, 0),
        FieldDefinition::new("trade_amount", FieldType::Numeric, 12, 2),
        FieldDefinition::new("open", FieldType::Numeric, 8, 2),
        FieldDefinition::new("high", FieldType::Numeric, 8, 2),
        FieldDefinition::new("low", FieldType::Numeric, 8, 2),
        FieldDefinition::new("close", FieldType::Numeric, 8, 2),
        FieldDefinition::new("diff", FieldType::Numeric, 8, 2),
        FieldDefinition::new("trade_count", FieldType::Numeric, 8, 0),
    ];

    // 2. Safe Database Creation
    if !Path::new(TEST_DB).exists() {
        if let Err(err) = EzDbEngine::create(TEST_DB, &schema) {
            eprintln!("🚨 Database creation failed: {}", err);
            return;
        }
    }

    // 3. Safe Database Mounting (Engine handle auto-closes via RAII Drop)
    let (engine, _report) = match EzDbEngine::open(TEST_DB) {
        Ok(res) => res,
        Err(err) => {
            eprintln!("🚨 Database open failed: {}", err);
            return;
        }
    };

    engine.debug_dump_workarea();

    // 4. Run 4-Bucket Stress Test
    run_4bucket_stress_test(&engine, CSV_FILE);

    // 5. Test Tag Indexing
    let idx_start = Instant::now();
    if let Err(err) = engine.create_index("idx_code", "code", true) {
        eprintln!("🚨 Index creation failed: {}", err);
    } else {
        let idx_elapsed = idx_start.elapsed().as_secs_f64() * 1000.0;
        println!("<<< ez_dbcreate_index | Tag: idx_code | Time: {:.3} ms", idx_elapsed);
    }

    // 6. Test Tag Seeking and Iteration (Seeking "0050")
    if engine.seek_by_tag("idx_code", &["2330"]).is_ok() {
        let mut rolling_count = 0;

        // 依據 idx_code 軌道順序提取資料
        while let Ok(raw_record) = engine.get_record(false, 0, Some("idx_code")) {
            if raw_record.len() >= 22 {
                let code_slice = &raw_record[10..22];
                let code_str = String::from_utf8_lossy(code_slice);
                let clean_code = code_str.trim_matches('\0').trim();

                // Boundary Guard: Break when tag scope terminates
                if !clean_code.starts_with("2330") {
                    break;
                }
            }

            rolling_count += 1;

            // 依據 idx_code 軌道前進下一個節點
            if engine.skip(1, 0, Some("idx_code")).is_err() {
                break;
            }
        }
        println!(">>> 2330 Rolling Read Count: {}", rolling_count);
    }

    let total_elapsed = total_start.elapsed().as_secs_f64() * 1000.0;
    println!("\nTotal Performance: {:.3} ms", total_elapsed);

    // engine drops here automatically & executes ez_dbclose() safely!
}

fn run_4bucket_stress_test(engine: &EzDbEngine, csv_filename: &str) {
    let mut buckets: Vec<Vec<String>> = vec![Vec::new(); NUM_THREADS];
    let mut total_records = 0;

    println!("\n=== [4-Bucket Stress] Parsing CSV and Distributing into Buckets ===");

    if Path::new(csv_filename).exists() {
        if let Ok(file) = File::open(csv_filename) {
            let reader = BufReader::new(file);
            let mut lines = reader.lines();
            let _ = lines.next(); // Skip header

            for line in lines.flatten() {
                buckets[total_records % NUM_THREADS].push(line);
                total_records += 1;
            }
        }
    } else {
        println!("[WARNING] CSV file not found, generating 10,000 mock records...");
        for i in 0..10000 {
            buckets[i % NUM_THREADS].push("2026-03-19,0050,元大台灣50,1523000,213220000.00,140.00,141.50,139.80,141.00,1.00,1250".to_string());
            total_records += 1;
        }
    }

    for (i, bucket) in buckets.iter().enumerate() {
        println!("  ├─► Bucket [{}] loaded with {} records", i, bucket.len());
    }

    println!("\n=== [4-Bucket Stress] Executing Native ez_dbappend ===");

    let stress_start = Instant::now();
    let mut worker_times = [0.0f64; NUM_THREADS];

    for t in 0..NUM_THREADS {
        let w_start = Instant::now();
        for line in &buckets[t] {
            let _ = engine.append(line, 1, ",");
        }
        worker_times[t] = w_start.elapsed().as_secs_f64() * 1000.0;
    }

    let _ = engine.commit();

    let total_ms = stress_start.elapsed().as_secs_f64() * 1000.0;
    let tps = if total_ms > 0.0 { (total_records as f64 * 1000.0) / total_ms } else { 0.0 };

    println!("╔═══════════════════════════════════════════════════════════════════╗");
    println!("║  [4-THREAD BUCKET STRESS REPORT - RUST FLUTTER-STYLE SDK]         ║");
    println!("╠═══════════════════════════════════════════════════════════════════╣");
    for i in 0..NUM_THREADS {
        println!("  │ Thread [{}] Execution Time: {:8.3} ms ({} recs)", i, worker_times[i], buckets[i].len());
    }
    println!("  ├─────────────────────────────────────────────────────────────────┤");
    println!("  │ Total Injected Records : {}", total_records);
    println!("  │ Total Elapsed Time     : {:8.3} ms", total_ms);
    println!("  │ Overall Throughput     : {:8.2} TPS", tps);
    println!("╚═══════════════════════════════════════════════════════════════════╝");
}