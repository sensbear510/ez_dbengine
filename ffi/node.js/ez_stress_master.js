/* =================================================================================
 * ez_stress_master.js - EDB 2.0 Node.js Native SDK & Physical Stress Master
 * 
 * =================================================================================
 * [Node.js / Koffi FFI Environment Setup & Execution Guide]
 * 
 * 1. Initialize Project & Install Koffi FFI Engine:
 *    ------------------------------------------------------------------------------
 *    cd ffi/nodejs
 *    npm init -y
 *    npm install koffi
 * 
 * 2. File Requirements:
 *    ------------------------------------------------------------------------------
 *    Ensure the following files are present in the 'ffi/nodejs' directory:
 *    - ez_dbengine.dll (Windows Dynamic Library) or libez_dbengine.so (Linux)
 *    - daily_2026-03-19.csv (Benchmark Data Source)
 * 
 * 3. Execution:
 *    ------------------------------------------------------------------------------
 *    node ez_stress_master.js
 * ================================================================================= */

const fs = require('fs');
const path = require('path');
const readline = require('readline');
const koffi = require('koffi');

const NUM_THREADS = 4;
const TEST_DB = 'ez_full_stress.ebf';
const CSV_FILE = 'daily_2026-03-19.csv';

// =============================================================================
// 1. Raw C-FFI Binding - Strictly Aligned with ez_engine.h & ez_def.h
// =============================================================================

// Define 1-Byte Packed Structs matching ez_def.h
const EZ_FIELD_NODE = koffi.pack('EZ_FIELD_NODE', {
    name: koffi.array('uint8_t', 52),
    type: 'uint8_t',
    len: 'uint32_t',
    dec: 'uint8_t',
    storage: 'uint8_t',
    offset: 'uint32_t',
    zbf_sequence: 'uint8_t'
});

const EZ_MIGRATE_REPORT = koffi.pack('EZ_MIGRATE_REPORT', {
    status: 'uint32_t',
    error_code: 'uint32_t',
    total_recs: 'uint64_t',
    recovered_recs: 'uint64_t',
    message: koffi.array('char', 128)
});

// Load Native ez_dbengine DLL
const libPath = path.join(__dirname, 'ez_dbengine.dll');
const lib = koffi.load(libPath);

// ez_dbengine Function Signatures (100% Strict Mapping to ez_engine.h)
const native = {
    // Database & WorkArea Lifecycle    
    dbcreate: lib.func('int ez_db_create(const char *path, const EZ_FIELD_NODE *map)'),
    dbalter: lib.func('int ez_db_alter(uint64_t h, const char *path, const EZ_FIELD_NODE *new_map, _Out_ EZ_MIGRATE_REPORT *report)'),
    dbReconstruct: lib.func('int ez_db_reconstruct(uint64_t h, const char *path, _Out_ EZ_MIGRATE_REPORT *report)'),
    dbuse: lib.func('uint64_t ez_db_use(const char *path, _Out_ EZ_MIGRATE_REPORT *report)'),
    dbopen: lib.func('uint64_t ez_db_open(const char *path, _Out_ EZ_MIGRATE_REPORT *report)'),
    dbclose: lib.func('int ez_db_close(uint64_t h)'),
    dbcloseAll: lib.func('int ez_db_close_all()'),
    dbSetVacuum: lib.func('void ez_db_set_vacuum(uint64_t h, float threshold, uint32_t min_deleted)'),

    // Group B: Navigation & State (Clipper Semantics)
    dbgotop: lib.func('int ez_db_gotop(uint64_t h, uint32_t tag_id, const char *tag_name)'),
    dbgobottom: lib.func('int ez_db_gobottom(uint64_t h, uint32_t tag_id, const char *tag_name)'),
    dbskip: lib.func('int ez_db_skip(uint64_t h, uint32_t tag_id, const char *tag_name, int32_t n)'),
    dbEof: lib.func('bool ez_db_is_eof(uint64_t h, uint32_t tag_id, const char *tag_name)'),
    dbBof: lib.func('bool ez_db_is_bof(uint64_t h, uint32_t tag_id, const char *tag_name)'),
    dbFound: lib.func('bool ez_db_is_found(uint64_t h, uint32_t tag_id, const char *tag_name)'),
    dbRecno: lib.func('int64_t ez_db_recno(uint64_t h, uint32_t tag_id, const char *tag_name)'),
    dbLastrec: lib.func('int64_t ez_db_lastrec(uint64_t h, uint32_t tag_id, const char *tag_name)'),
    dbgoto: lib.func('int ez_db_goto(uint64_t h, uint32_t tag_id, const char *tag_name, uint64_t recno)'),
    dbRecsize: lib.func('uint32_t ez_db_recsize(uint64_t h)'),
    dbRecordCount: lib.func('uint64_t ez_db_record_count(uint64_t h)'),

    // Group C: Data Manipulation & CRUD    
    dbseekByTag: lib.func('int ez_db_seek_by_tag(uint64_t h, const char *tag_name, ...)'),
    dbseekByTagId: lib.func('int ez_db_seek_by_tag_id(uint64_t h, uint32_t tag_id, ...)'),
    dbseekByTagArray: lib.func('int ez_db_seek_by_tag_array(uint64_t h, const char *tag_name, const void **values)'),
    dbseekByTagIdArray: lib.func('int ez_db_seek_by_tag_id_array(uint64_t h, uint32_t tag_id, const void **values)'),
    dblocate: lib.func('int ez_db_locate(uint64_t h, const char *fieldname, const void *target_value, bool partial_match)'),

    dbappend: lib.func('int ez_db_append(uint64_t h, const void *data, uint32_t rec_count, const char *delim)'),
    dbrowreplace: lib.func('int ez_db_row_replace(uint64_t h, uint64_t row_id, const void *data, const char *delim)'),
    dbinsert: lib.func('int ez_db_insert(uint64_t h, const void *data, uint32_t rec_count, const char *delim)'),
    dbreplace: lib.func('int ez_db_replace(uint64_t h, uint64_t row_id, const char *fieldname, const void *val)'),

    getRecord: lib.func('int ez_db_get_record(uint64_t h, uint32_t tag_id, const char *tag_name, _Out_ uint8_t *buffer, uint32_t buffer_size, bool include_deleted)'),
    dbdeleted: lib.func('bool ez_db_is_deleted(uint64_t h, uint64_t row_id)'),
    dbdelete: lib.func('int ez_db_delete(uint64_t h, uint64_t row_id)'),
    dbpack: lib.func('int ez_db_pack(uint64_t h, const char *path)'),
    dbzap: lib.func('int ez_db_zap(uint64_t h)'),
    dbrecall: lib.func('int ez_db_recall(uint64_t h, uint64_t row_id)'),
    dbcommit: lib.func('int ez_db_commit(uint64_t h)'),

    // Group F & G: Indexing, Diagnostics & Utilities
    dbMountIndex: lib.func('int ez_db_mount_index(uint64_t h, const char *edx_path, uint32_t slot_id)'),
    dbcreateIndex: lib.func('int ez_db_create_index(uint64_t h, const char *tag_name, const char *fields_str, bool is_unique)'),
    dbDumpWorkarea: lib.func('void ez_db_dump_workarea(uint64_t h)'),
    dbPurgeDuplicates: lib.func('int ez_db_purge_duplicates(uint64_t h, uint32_t tag_id, uint64_t keep_row_id)'),
    dbExtractDuplicates: lib.func('int ez_db_extract_duplicates(uint64_t h, uint32_t tag_id)'),
    dbDumpRecord: lib.func('void ez_db_dump_record(uint64_t h, const void *record_payload)')
};

// =============================================================================
// 2. Idiomatic Node.js Encapsulation (Clean OOP, Private Field Handle)
// =============================================================================

/**
 * Standard Schema Field Types
 */
const FieldType = Object.freeze({
    Character: 'C',
    Numeric: 'N',
    Date: 'D',
    Logical: 'L',
    Integer: 'I',
    Memo: 'M',
    Binary: 'B'
});

/**
 * Field Definition Builder
 */
class FieldDefinition {
    constructor(name, type, length, decimals = 0) {
        this.name = name;
        this.type = type;
        this.length = length;
        this.decimals = decimals;
    }

    _toRawStruct() {
        const nameBuffer = Buffer.alloc(52, 0);
        nameBuffer.write(this.name, 0, 'utf8');

        return {
            name: Array.from(nameBuffer),
            type: this.type.charCodeAt(0),
            len: this.length,
            dec: this.decimals,
            storage: 0,
            offset: 0,
            zbf_sequence: 0
        };
    }
}

/**
 * Pure Node.js Database Engine Class
 */
class EzDbEngine {
    // Encapsulate raw C handle in ES2022 Private Field
    #handle = null;

    constructor(handle) {
        this.#handle = handle;
    }

    /**
     * Creates a new EBF database storage file.
     */
    static createDatabase(filePath, schema) {
        const rawFields = schema.map(f => f._toRawStruct());
        // Append null terminator node (type = 0)
        rawFields.push({
            name: Array(52).fill(0),
            type: 0,
            len: 0,
            dec: 0,
            storage: 0,
            offset: 0,
            zbf_sequence: 0
        });

        const status = native.dbcreate(filePath, rawFields);
        if (status !== 0) {
            throw new Error(`Database creation failed with status code: ${status}`);
        }
    }

    /**
     * Mounts/Opens an existing database file and returns an instance.
     */
    static open(filePath) {
        const report = {};
        const handle = native.dbopen(filePath, report);

        if (!handle || handle === 0n) {
            throw new Error(`Failed to open database file at: ${filePath}`);
        }

        return {
            db: new EzDbEngine(handle),
            report: {
                status: report.status,
                errorCode: report.error_code,
                totalRecs: Number(report.total_recs),
                recoveredRecs: Number(report.recovered_recs),
                message: Buffer.from(report.message).toString('utf8').replace(/\0/g, '')
            }
        };
    }

    /**
     * Closes all database instances across the process.
     */
    static closeAll() {
        return native.dbcloseAll() >= 0;
    }

    /**
     * Closes current database handle instance.
     */
    close() {
        if (this.#handle) {
            const status = native.dbclose(this.#handle);
            this.#handle = null;
            if (status !== 0) {
                throw new Error(`Failed to close database handle: ${status}`);
            }
        }
    }

    /**
     * Configures auto-vacuum threshold values.
     */
    setVacuum(threshold, minDeleted) {
        native.dbSetVacuum(this.#handle, threshold, minDeleted);
    }

    /**
     * Flushes memory buffers to disk storage.
     */
    commit() {
        return native.dbcommit(this.#handle) === 0;
    }

    /**
     * Truncates all records from physical storage (ZAP).
     */
    zap() {
        return native.dbzap(this.#handle) === 0;
    }

    /**
     * Purges soft-deleted records and compacts database storage (PACK).
     */
    pack(filePath) {
        return native.dbpack(this.#handle, filePath) === 0;
    }

    /**
     * Reconstructs database headers and indexes.
     */
    reconstruct(filePath) {
        const report = {};
        const status = native.dbReconstruct(this.#handle, filePath, report);
        return { success: status === 0, report };
    }

    // --- Data Manipulation & CRUD ---

    /**
     * Appends row(s) of CSV data.
     */
    append(line, count = 1, delimiter = ',') {
        return native.dbappend(this.#handle, line, count, delimiter) === 0;
    }

    /**
     * Inserts row(s) of CSV data.
     */
    insert(line, count = 1, delimiter = ',') {
        return native.dbinsert(this.#handle, line, count, delimiter) === 0;
    }

    /**
     * Replaces row with new raw payload by rowId (default to current recno).
     */
    rowReplace(line, rowId = 0, delimiter = ',') {
        const targetRow = (rowId === 0) ? this.getRecNo() : rowId;
        return native.dbrowreplace(this.#handle, BigInt(targetRow), line, delimiter) === 0;
    }

    /**
     * Updates specific field value by rowId (default to current recno).
     */
    replace(fieldName, value, rowId = 0) {
        const targetRow = (rowId === 0) ? this.getRecNo() : rowId;
        return native.dbreplace(this.#handle, BigInt(targetRow), fieldName, value) === 0;
    }

    /**
     * Fetches record into a Node.js Buffer with track-awareness.
     */
    getRecord(includeDeleted = false, tagId = 0, tagName = null) {
        const recSize = this.getRecordSize();
        const buffer = Buffer.alloc(recSize);
        const status = native.getRecord(this.#handle, tagId, tagName, buffer, recSize, includeDeleted);
        return status === 0 ? buffer : null;
    }

    /**
     * Checks if record is soft-deleted by rowId (default to current recno).
     */
    isDeleted(rowId = 0) {
        const targetRow = (rowId === 0) ? this.getRecNo() : rowId;
        return native.dbdeleted(this.#handle, BigInt(targetRow));
    }

    /**
     * Soft-deletes record by rowId (default to current recno).
     */
    delete(rowId = 0) {
        const targetRow = (rowId === 0) ? this.getRecNo() : rowId;
        return native.dbdelete(this.#handle, BigInt(targetRow)) === 0;
    }

    /**
     * Restores (recalls) soft-deleted record by rowId (default to current recno).
     */
    recall(rowId = 0) {
        const targetRow = (rowId === 0) ? this.getRecNo() : rowId;
        return native.dbrecall(this.#handle, BigInt(targetRow)) === 0;
    }

    // --- Cursor Navigation & State Queries ---

    skip(step = 1, tagId = 0, tagName = null) {
        return native.dbskip(this.#handle, tagId, tagName, step) === 0;
    }

    goTo(recordNumber, tagId = 0, tagName = null) {
        return native.dbgoto(this.#handle, tagId, tagName, BigInt(recordNumber)) === 0;
    }

    goTop(tagId = 0, tagName = null) {
        return native.dbgotop(this.#handle, tagId, tagName) === 0;
    }

    goBottom(tagId = 0, tagName = null) {
        return native.dbgobottom(this.#handle, tagId, tagName) === 0;
    }

    isEof(tagId = 0, tagName = null) {
        return native.dbEof(this.#handle, tagId, tagName);
    }

    isBof(tagId = 0, tagName = null) {
        return native.dbBof(this.#handle, tagId, tagName);
    }

    isFound(tagId = 0, tagName = null) {
        return native.dbFound(this.#handle, tagId, tagName);
    }

    getRecNo(tagId = 0, tagName = null) {
        return Number(native.dbRecno(this.#handle, tagId, tagName));
    }

    getLastRec(tagId = 0, tagName = null) {
        return Number(native.dbLastrec(this.#handle, tagId, tagName));
    }

    getRecordSize() {
        return native.dbRecsize(this.#handle);
    }

    getRecordCount() {
        return Number(native.dbRecordCount(this.#handle));
    }

    // --- Indexing & Tag Search ---

    mountIndex(edxPath, slotId) {
        return native.dbMountIndex(this.#handle, edxPath, slotId) === 0;
    }

    createIndex(tagName, fieldsStr, isUnique = true) {
        return native.dbcreateIndex(this.#handle, tagName, fieldsStr, isUnique) === 0;
    }

    seekByTag(tagName, key) {
        return native.dbseekByTagArray(this.#handle, tagName, [key]) === 0;
    }

    locate(fieldName, targetValue, partialMatch = false) {
        return native.dblocate(this.#handle, fieldName, targetValue, partialMatch) === 0;
    }

    purgeDuplicates(tagId, keepRowId) {
        return native.dbPurgeDuplicates(this.#handle, tagId, BigInt(keepRowId)) === 0;
    }

    extractDuplicates(tagId) {
        return native.dbExtractDuplicates(this.#handle, tagId) === 0;
    }

    // --- Diagnostics ---

    debugDumpWorkarea() {
        native.dbDumpWorkarea(this.#handle);
    }

    dumpRecord(recordBuffer) {
        native.dbDumpRecord(this.#handle, recordBuffer);
    }
}

async function cleanOldFiles() {
    const files = ['ez_full_stress.ebf', 'ez_full_stress_idx_code.edx', 'ez_full_stress_idx_date.edx'];

    for (const file of files) {
        try {
            await fs.promises.unlink(file); // 刪除檔案 (unlink 即為 remove file)
            console.log(`已刪除: ${file}`);
        } catch (err) {
            if (err.code !== 'ENOENT') { // ENOENT 代表檔案原本就不存在，非 ENOENT 才印出錯誤
                console.error(`刪除 ${file} 失敗:`, err);
            }
        }
    }
}
// =============================================================================
// 3. Benchmarking & Stress Testing Script
// =============================================================================

async function main() {
    await cleanOldFiles();
    console.log("=== EDB 2.0 Node.js Physical Stress Master (Aligned SDK) ===");

    const totalStart = performance.now();

    // 1. Schema Definition
    const schema = [
        new FieldDefinition("date", FieldType.Character, 10, 0),
        new FieldDefinition("code", FieldType.Character, 12, 0),
        new FieldDefinition("name", FieldType.Character, 36, 0),
        new FieldDefinition("trade_volume", FieldType.Numeric, 10, 0),
        new FieldDefinition("trade_amount", FieldType.Numeric, 12, 2),
        new FieldDefinition("open", FieldType.Numeric, 8, 2),
        new FieldDefinition("high", FieldType.Numeric, 8, 2),
        new FieldDefinition("low", FieldType.Numeric, 8, 2),
        new FieldDefinition("close", FieldType.Numeric, 8, 2),
        new FieldDefinition("diff", FieldType.Numeric, 8, 2),
        new FieldDefinition("trade_count", FieldType.Numeric, 8, 0)
    ];

    // 2. Database Creation
    if (!fs.existsSync(TEST_DB)) {
        EzDbEngine.createDatabase(TEST_DB, schema);
    }

    // 3. Open Database
    const { db, report } = EzDbEngine.open(TEST_DB);
    db.debugDumpWorkarea();

    // 4. Run 4-Bucket Stress Test
    await run4BucketStressTest(db, CSV_FILE);

    // 5. Create Tag Index
    const idxStart = performance.now();
    db.createIndex("idx_code", "code", true);
    const idxElapsed = performance.now() - idxStart;
    console.log(`<<< ez_db_create_index | Tag: idx_code | Time: ${idxElapsed.toFixed(3)} ms`);

    // 6. Test Tag Seek & Iteration (0050)
    if (db.seekByTag("idx_code", "0050")) {
        let rollingCount = 0;

        while (true) {
            // 指定使用 "idx_code" 軌道讀取記錄
            const rawBuf = db.getRecord(false, 0, "idx_code");
            if (!rawBuf) break;

            const codeStr = rawBuf.toString('utf8', 10, 22).replace(/\0/g, '').trim();

            if (!codeStr.startsWith("0050")) break;

            rollingCount++;

            // 指定使用 "idx_code" 軌道跳至下一個節點
            if (!db.skip(1, 0, "idx_code")) break;
        }

        console.log(`>>> 0050 Rolling Read Count: ${rollingCount}`);
    }

    db.close();

    const totalElapsed = performance.now() - totalStart;
    console.log(`\nTotal Performance: ${totalElapsed.toFixed(3)} ms`);
}

async function run4BucketStressTest(db, csvFilename) {
    const buckets = Array.from({ length: NUM_THREADS }, () => []);
    let totalRecords = 0;

    console.log("\n=== [4-Bucket Stress] Parsing CSV and Distributing into Buckets ===");

    if (fs.existsSync(csvFilename)) {
        const fileStream = fs.createReadStream(csvFilename);
        const rl = readline.createInterface({ input: fileStream, crlfDelay: Infinity });

        let isHeader = true;
        for await (const line of rl) {
            if (isHeader) { isHeader = false; continue; }
            if (line.trim()) {
                buckets[totalRecords % NUM_THREADS].push(line);
                totalRecords++;
            }
        }
    } else {
        console.log("[WARNING] CSV file not found, generating 10,000 mock records...");
        for (let i = 0; i < 10000; i++) {
            buckets[i % NUM_THREADS].push("2026-03-19,0050,元大台灣50,1523000,213220000.00,140.00,141.50,139.80,141.00,1.00,1250");
            totalRecords++;
        }
    }

    buckets.forEach((bucket, i) => {
        console.log(`  ├─► Bucket [${i}] loaded with ${bucket.length.toLocaleString()} records`);
    });

    console.log("\n=== [4-Bucket Stress] Executing Native ez_db_append ===");

    const stressStart = performance.now();
    const workerTimes = new Array(NUM_THREADS);

    for (let t = 0; t < NUM_THREADS; t++) {
        const wStart = performance.now();
        const bucket = buckets[t];
        for (let i = 0; i < bucket.length; i++) {
            db.append(bucket[i], 1, ',');
        }
        workerTimes[t] = performance.now() - wStart;
    }

    db.commit();

    const totalMs = performance.now() - stressStart;
    const tps = totalMs > 0 ? (totalRecords * 1000.0) / totalMs : 0;

    console.log("╔═══════════════════════════════════════════════════════════════════╗");
    console.log("║  [4-THREAD BUCKET STRESS REPORT - NODE.JS STRICT ALIGNED SDK]     ║");
    console.log("╠═══════════════════════════════════════════════════════════════════╣");
    for (let i = 0; i < NUM_THREADS; i++) {
        console.log(`  │ Thread [${i}] Execution Time: ${workerTimes[i].toFixed(3).padStart(8)} ms (${buckets[i].length.toLocaleString()} recs)`);
    }
    console.log("  ├─────────────────────────────────────────────────────────────────┤");
    console.log(`  │ Total Injected Records : ${totalRecords.toLocaleString()}`);
    console.log(`  │ Total Elapsed Time     : ${totalMs.toFixed(3).padStart(8)} ms`);
    console.log(`  │ Overall Throughput     : ${tps.toFixed(2).padStart(8)} TPS`);
    console.log("╚═══════════════════════════════════════════════════════════════════╝");
}

main().catch(console.error);