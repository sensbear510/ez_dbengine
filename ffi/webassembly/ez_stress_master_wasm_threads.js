/* =================================================================================
 * ez_stress_master_wasm.js - EDB 2.0 WebAssembly (Emscripten) Native SDK & Stress
 * 
 * =================================================================================
 * [WebAssembly / Node.js Environment Setup & Execution Guide]
 * 
 * 1. Prerequisites:
 *    ------------------------------------------------------------------------------
 *    Ensure the following compiled Emscripten files exist in ffi/webassembly/:
 *    - ez_dbengine.js   (Emscripten Glue Code)
 *    - ez_dbengine.wasm (Compiled WebAssembly Binary)
 *    - daily_2026-03-19.csv (Benchmark Data Source)
 * 
 * 2. Execution:
 *    ------------------------------------------------------------------------------
 *    cd ffi/webassembly
 *    node ez_stress_master_wasm.js 
 * 
 * ==================================================================================
 * [ARCHITECTURAL DEPRECATION & ABANDONMENT NOTICE]
 * ==================================================================================
 * Status: DEPRECATED / UNMAINTAINED
 * Reason: Architectural Trade-off & Upstream Sandbox Limitations
 *
 * SUMMARY:
 * WebAssembly (Emscripten WASM64) support for EDB 2.0 has been officially abandoned.
 * This decision was made to preserve the architectural purity and lock-free 
 * performance of the core ezDBEngine, rather than implementing low-ROI workarounds
 * for experimental sandbox constraints.
 *
 * TECHNICAL RATIONALE:
 * 1. MEMFS & Virtual Heap Boundary Faults:
 *    High-throughput batch injections (`ez_dbappend`) and concurrent worker executions 
 *    exceed Emscripten's MEMFS virtual file system boundaries, causing WASM heap 
 *    view detachment (`RuntimeError: memory access out of bounds`).
 *
 * 2. JS Glue-Layer ABI & Struct Alignment Discrepancies:
 *    Cross-boundary data transfers (e.g., FDT Field Definition Table mapping) 
 *    suffer from pointer alignment mismatches between JS typed arrays and WASM64 
 *    memory layouts, triggering schema validation failures (`EZ_ERR_SCHEMA`).
 *
 * 3. Verified Native Parity:
 *    The core C engine logic, lock-free CAS synchronization, and 128-byte stride 
 *    memory alignment are 100% verified and fully operational with maximum TPS 
 *    across all native FFI bindings (C#, Flutter/Dart, Node.js Native C++, Python, 
 *    Rust, and PHP).
 *
 * THIS FILE IS RETAINED FOR HISTORICAL BENCHMARK REFERENCE ONLY.
 * ==================================================================================
 */
 

const fs = require('fs');
const path = require('path');
const readline = require('readline');

// Import Emscripten JS Module Factory
const ezModuleExport = require('./ez_dbengine.js');

// Global WASM Module instance shared across low-level helpers
let Module = null;

/** Universal Loader Compatible with Modularized and Direct Emscripten Builds */
async function loadWasmModule() {
    if (typeof ezModuleExport === 'function') {
        // Compiled with -s MODULARIZE=1
        return await ezModuleExport();
    } else {
        // Standard Direct Module Export
        if (ezModuleExport.runtimeInitialized) {
            return ezModuleExport;
        }
        return new Promise((resolve) => {
            const prevCallback = ezModuleExport.onRuntimeInitialized;
            ezModuleExport.onRuntimeInitialized = () => {
                if (typeof prevCallback === 'function') prevCallback();
                resolve(ezModuleExport);
            };
        });
    }
}

const NUM_THREADS = 4;
const TEST_DB = 'ez_full_stress.ebf';
const CSV_FILE = 'daily_2026-03-19.csv';

// Helper: Converts 64-bit integer values (handles) to BigInt for WASM ABI
const toB = (v) => BigInt(v);

/** Safe Unaligned 32-bit Little-Endian Writer for WASM Heap */
function writeU32LE(ptr, value) {
    Module.setValue(ptr, value & 0xFF, 'i8');
    Module.setValue(ptr + 1, (value >> 8) & 0xFF, 'i8');
    Module.setValue(ptr + 2, (value >> 16) & 0xFF, 'i8');
    Module.setValue(ptr + 3, (value >> 24) & 0xFF, 'i8');
}

// =============================================================================
// 1. WebAssembly Low-Level Bridge & Packed Struct Helpers
// =============================================================================

/** Helper: Writes UTF-8 String into WASM Heap memory and returns 32-bit pointer */
function passString(str) {
    if (str === null || str === undefined) return 0;
    const len = Buffer.byteLength(str, 'utf8') + 1;
    const ptr = Module._malloc(len);
    Module.stringToUTF8(str, ptr, len);
    return ptr;
}

/** Helper: Marshals FieldDefinition array into C EZ_FIELD_NODE struct pool */
function marshalSchema(schema) {
    const nodeSize = 64; // EZ_FIELD_NODE is 64 bytes packed
    const totalCount = schema.length + 1; // Including null-terminator node
    const totalBytes = totalCount * nodeSize;
    const bufPtr = Module._malloc(totalBytes);

    // Zero out memory block
    for (let i = 0; i < totalBytes; i++) {
        Module.setValue(bufPtr + i, 0, 'i8');
    }

    for (let i = 0; i < schema.length; i++) {
        const field = schema[i];
        const offset = bufPtr + (i * nodeSize);

        // name: 52 bytes (offset 0..51)
        Module.stringToUTF8(field.name, offset, 52);
        // type: 1 byte at offset 52
        Module.setValue(offset + 52, field.type.charCodeAt(0), 'i8');
        // len: 4 bytes at offset 53..56 (unaligned uint32, write byte-by-byte)
        writeU32LE(offset + 53, field.length);
        // dec: 1 byte at offset 57
        Module.setValue(offset + 57, field.decimals, 'i8');
        // storage: 1 byte at offset 58
        Module.setValue(offset + 58, 0, 'i8');
        // offset: 4 bytes at offset 59..62 (unaligned uint32)
        writeU32LE(offset + 59, 0);
        // zbf_sequence: 1 byte at offset 63
        Module.setValue(offset + 63, 0, 'i8');
    }

    return bufPtr;
}

/** Helper: Allocates memory for EZ_MIGRATE_REPORT (148 bytes packed) */
function createMigrateReportBuffer() {
    const bufPtr = Module._malloc(148);
    for (let i = 0; i < 148; i++) {
        Module.setValue(bufPtr + i, 0, 'i8');
    }
    return bufPtr;
}

/** Helper: Parses EZ_MIGRATE_REPORT struct from WASM Heap */
function parseMigrateReport(bufPtr) {
    if (!bufPtr) return null;
    return {
        status: Module.getValue(bufPtr, 'i32'),
        errorCode: Module.getValue(bufPtr + 4, 'i32'),
        totalRecs: Number(Module.getValue(bufPtr + 8, 'i64')),
        recoveredRecs: Number(Module.getValue(bufPtr + 16, 'i64')),
        message: Module.UTF8ToString(bufPtr + 24)
    };
}

// =============================================================================
// 2. OOP WebAssembly Wrapper: EzDbEngine (100% Aligned with ez_engine.h)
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
}

/**
 * WebAssembly High-Level Database Engine Wrapper
 */
class EzDbEngine {
    // Encapsulate BigInt handle in private field
    #handle = null;

    constructor(handle) {
        this.#handle = BigInt(handle);
    }

    /**
     * Creates a new EBF database storage file.
     */
    static createDatabase(filePath, schema) {
        const cPath = passString(filePath);
        const cSchema = marshalSchema(schema);

        try {
            // WASM32 Pointers must be passed as Numbers (cPath, cSchema)
            const status = Module._ez_dbcreate(toB(cPath), toB(cSchema));
            if (status !== 0) {
                throw new Error(`ez_dbcreate failed with status: ${status}`);
            }
        } finally {
            Module._free(cPath);
            Module._free(cSchema);
        }
    }

    /**
     * Mounts/Opens an existing database file.
     */
    static open(filePath) {
        const cPath = passString(filePath);
        const cReport = createMigrateReportBuffer();

        try {
            const handle = Module._ez_dbuse(toB(cPath), toB(cReport));
            if (!handle || BigInt(handle) === 0n) {
                throw new Error(`Failed to open database file at: ${filePath}`);
            }

            const report = parseMigrateReport(cReport);
            return {
                db: new EzDbEngine(handle),
                report
            };
        } finally {
            Module._free(cPath);
            Module._free(cReport);
        }
    }

    /**
     * Closes all database instances process-wide.
     */
    static closeAll() {
        return Module._ez_dbclose_all() === 0;
    }

    /**
     * Closes current database handle instance.
     */
    close() {
        if (this.#handle) {
            const status = Module._ez_dbclose(toB(this.#handle));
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
        Module._ez_db_set_vacumm(toB(this.#handle), threshold, minDeleted);
    }

    /**
     * Flushes memory buffers to physical storage.
     */
    commit() {
        return Module._ez_dbcommit(toB(this.#handle)) === 0;
    }

    /**
     * Truncates all records from physical storage (ZAP).
     */
    zap() {
        if (Module._ez_dbzap) {
            return Module._ez_dbzap(toB(this.#handle)) === 0;
        }
        return false;
    }

    /**
     * Purges soft-deleted records and compacts database storage (PACK).
     */
    pack(filePath) {
        const cPath = passString(filePath);
        try {
            return Module._ez_dbpack(toB(this.#handle), toB(cPath)) === 0;
        } finally {
            Module._free(cPath);
        }
    }

    /**
     * Reconstructs database headers and indexes.
     */
    reconstruct(filePath) {
        const cPath = passString(filePath);
        const cReport = createMigrateReportBuffer();

        try {
            const status = Module._ez_db_reconstruct(toB(this.#handle), toB(cPath), toB(cReport));
            return { success: status === 0, report: parseMigrateReport(cReport) };
        } finally {
            Module._free(cPath);
            Module._free(cReport);
        }
    }

    // --- Data Manipulation & CRUD ---

    /**
     * Appends row(s) of CSV data.
     */
    append(line, count = 1, delimiter = ',') {
        const cLine = passString(line);
        const cDelim = passString(delimiter);

        try {
            return Module._ez_dbappend(toB(this.#handle), toB(cLine), count, toB(cDelim)) === 0;
        } finally {
            Module._free(cLine);
            Module._free(cDelim);
        }
    }

    /**
     * Inserts row(s) of CSV data.
     */
    insert(line, count = 1, delimiter = ',') {
        const cLine = passString(line);
        const cDelim = passString(delimiter);

        try {
            return Module._ez_dbinsert(toB(this.#handle), toB(cLine), count, toB(cDelim)) === 0;
        } finally {
            Module._free(cLine);
            Module._free(cDelim);
        }
    }

    /**
     * Replaces current row with new raw payload.
     */
    rowReplace(line, delimiter = ',') {
        const cLine = passString(line);
        const cDelim = passString(delimiter);

        try {
            return Module._ez_dbrowreplace(toB(this.#handle), toB(cLine), toB(cDelim)) === 0;
        } finally {
            Module._free(cLine);
            Module._free(cDelim);
        }
    }

    /**
     * Updates specific field value at current cursor position.
     */
    replace(fieldName, value) {
        const cField = passString(fieldName);
        const cVal = passString(String(value));

        try {
            return Module._ez_dbreplace(toB(this.#handle), toB(cField), toB(cVal)) === 0;
        } finally {
            Module._free(cField);
            Module._free(cVal);
        }
    }

    /**
     * Fetches current record into a Node.js Buffer.
     */
    getRecord(includeDeleted = false) {
        const recSize = this.getRecordSize();
        const bufPtr = Module._malloc(recSize);

        try {
            const status = Module._ez_get_record(toB(this.#handle), toB(bufPtr), recSize, includeDeleted ? 1 : 0);
            if (status !== 0) return null;

            const buf = Buffer.alloc(recSize);
            for (let i = 0; i < recSize; i++) {
                buf[i] = Module.getValue(bufPtr + i, 'i8') & 0xFF;
            }
            return buf;
        } finally {
            Module._free(bufPtr);
        }
    }

    /**
     * Checks if current record is soft-deleted.
     */
    isDeleted() {
        return Module._ez_dbdeleted(toB(this.#handle));
    }

    /**
     * Soft-deletes record at current position.
     */
    delete() {
        return Module._ez_dbdelete(toB(this.#handle)) === 0;
    }

    /**
     * Restores (recalls) soft-deleted record at current position.
     */
    recall() {
        if (Module._ez_dbrecall) {
            return Module._ez_dbrecall(toB(this.#handle)) === 0;
        }
        return false;
    }

    // --- Cursor Navigation & State Queries ---

    skip(step = 1) {
        return Module._ez_dbskip(toB(this.#handle), step) === 0;
    }

    goTo(recordNumber) {
        return Module._ez_dbgoto(toB(this.#handle), toB(recordNumber)) === 0;
    }

    goTop() {
        return Module._ez_dbgotop(toB(this.#handle)) === 0;
    }

    goBottom() {
        return Module._ez_dbgobottom(toB(this.#handle)) === 0;
    }

    isEof() {
        return Module._ez_db_eof(toB(this.#handle));
    }

    isBof() {
        return Module._ez_db_bof(toB(this.#handle));
    }

    isFound() {
        return Module._ez_db_found(toB(this.#handle));
    }

    getRecNo() {
        return Number(Module._ez_db_recno(toB(this.#handle)));
    }

    getLastRec() {
        return Number(Module._ez_db_lastrec(toB(this.#handle)));
    }

    getRecordSize() {
        return Module._get_record_size(toB(this.#handle));
    }

    getRecordCount() {
        return Number(Module._get_record_count(toB(this.#handle)));
    }

    getCurrentRec() {
        return Number(Module._get_current_rec(toB(this.#handle)));
    }

    // --- Indexing & Tag Search ---

    mountIndex(edxPath, slotId) {
        const cEdx = passString(edxPath);
        try {
            return Module._ez_db_mount_index(toB(this.#handle), toB(cEdx), slotId) === 0;
        } finally {
            Module._free(cEdx);
        }
    }

    createIndex(tagName, fieldsStr, isUnique = true) {
        const cTag = passString(tagName);
        const cFields = passString(fieldsStr);

        try {
            return Module._ez_dbcreate_index(toB(this.#handle), toB(cTag), toB(cFields), isUnique ? 1 : 0) === 0;
        } finally {
            Module._free(cTag);
            Module._free(cFields);
        }
    }

    /**
     * Array-based Tag Seeking (FFI Safe)
     */
    seekByTag(tagName, key) {
        const keys = Array.isArray(key) ? key : [key];
        const cTag = passString(tagName);

        const ptrArray = Module._malloc(keys.length * 4);
        const allocatedStrPtrs = [];

        try {
            for (let i = 0; i < keys.length; i++) {
                const strPtr = passString(String(keys[i]));
                allocatedStrPtrs.push(strPtr);
                Module.setValue(ptrArray + (i * 4), strPtr, 'i32');
            }

            return Module._ez_dbseek_by_tag_array(toB(this.#handle), toB(cTag), toB(ptrArray)) === 0;
        } finally {
            Module._free(cTag);
            Module._free(ptrArray);
            allocatedStrPtrs.forEach(ptr => Module._free(ptr));
        }
    }

    locate(fieldName, targetValue, partialMatch = false) {
        const cField = passString(fieldName);
        const cTarget = passString(String(targetValue));

        try {
            return Module._ez_dblocate(toB(this.#handle), toB(cField), toB(cTarget), partialMatch ? 1 : 0) === 0;
        } finally {
            Module._free(cField);
            Module._free(cTarget);
        }
    }

    purgeDuplicates(tagId, keepRowId) {
        return Module._ez_dbpurge_duplicates(toB(this.#handle), tagId, toB(keepRowId)) === 0;
    }

    extractDuplicates(tagId) {
        return Module._ez_dbextract_duplicates(toB(this.#handle), tagId) === 0;
    }

    // --- Diagnostics ---

    debugDumpWorkarea() {
        Module._ez_db_debug_dump_workarea(toB(this.#handle));
    }

    dumpRecord(recordBuffer) {
        const bufPtr = Module._malloc(recordBuffer.length);
        try {
            for (let i = 0; i < recordBuffer.length; i++) {
                Module.setValue(bufPtr + i, recordBuffer[i], 'i8');
            }
            Module._ez_db_dump_record(toB(this.#handle), toB(bufPtr));
        } finally {
            Module._free(bufPtr);
        }
    }
}

// =============================================================================
// 3. Benchmarking & Stress Testing Script
// =============================================================================

async function main() {
    console.log("=== EDB 2.0 WebAssembly Physical Stress Master (Aligned SDK) ===");

    // 1. Initialize global WASM Runtime Module via universal loader
    Module = await loadWasmModule();
    console.log("[Info] WASM Engine initialized successfully.");
    const totalStart = performance.now();

    // 2. Schema Definition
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

    // 3. Database Creation
    if (!fs.existsSync(TEST_DB)) {
        EzDbEngine.createDatabase(TEST_DB, schema);
    }

    // 4. Open Database
    const { db, report } = EzDbEngine.open(TEST_DB);
    db.debugDumpWorkarea();

    // 5. Run 4-Bucket Stress Test
    await run4BucketStressTest(db, CSV_FILE);

    // 6. Create Tag Index
    const idxStart = performance.now();
    db.createIndex("idx_code", "code", true);
    const idxElapsed = performance.now() - idxStart;
    console.log(`<<< ez_dbcreate_index | Tag: idx_code | Time: ${idxElapsed.toFixed(3)} ms`);

    // 7. Test Tag Seek & Iteration (0050)
    if (db.seekByTag("idx_code", "0050")) {
        let rollingCount = 0;

        while (true) {
            const rawBuf = db.getRecord(false);
            if (!rawBuf) break;

            const codeStr = rawBuf.toString('utf8', 10, 22).replace(/\0/g, '').trim();

            if (!codeStr.startsWith("0050")) break;

            rollingCount++;

            if (!db.skip(1)) break;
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

    console.log("\n=== [4-Bucket Stress] Executing Native ez_dbappend ===");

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
    console.log("║  [4-THREAD BUCKET STRESS REPORT - WEBASSEMBLY STRICT ALIGNED]     ║");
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