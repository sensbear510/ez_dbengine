/*
 * Copyrights (c) 2026 ezLink.io All rights reserved.
 * This source code may not be redistributed without the copyright owner's
 * written consent.
 *
 * @ Author : CHI-HSIUNG YANG
 * @ File   : ez_stress_master_wasm.js
 * 
 * * 1. Prerequisites:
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

// Import Emscripten Factory Module
const ezEngineModule = require('./ez_dbengine.js');

let Module = null;

/** Helper: Converts numbers/BigInts to BigInt safely for WASM64 */
const toB = (v) => BigInt(v || 0);

/** Helper: Passes JS string to WASM Heap memory and returns 64-bit pointer */
function passString(str) {
    if (str === null || str === undefined) return 0n;
    const len = Buffer.byteLength(str, 'utf8') + 1;
    const ptr = Module._malloc(len);
    Module.stringToUTF8(str, ptr, len);
    return BigInt(ptr);
}

/** Pre-allocated reusable string memory pointer to minimize malloc/free overhead */
let g_reusableLinePtr = 0n;
let g_reusableDelimPtr = 0n;
const MAX_LINE_BYTES = 4096;

function getReusableLinePtr(str) {
    if (!g_reusableLinePtr) {
        g_reusableLinePtr = BigInt(Module._malloc(MAX_LINE_BYTES));
    }
    const len = Buffer.byteLength(str, 'utf8') + 1;
    if (len < MAX_LINE_BYTES) {
        Module.stringToUTF8(str, Number(g_reusableLinePtr), len);
        return g_reusableLinePtr;
    }
    return passString(str);
}

function getReusableDelimPtr(delim) {
    if (!g_reusableDelimPtr) {
        g_reusableDelimPtr = passString(delim);
    }
    return g_reusableDelimPtr;
}

/** Field Node Structure Definition for Database Creation */
function createFieldDefinitionTable() {
    const fdt = [
        { name: "date", type: 'C', len: 10, dec: 0 },
        { name: "code", type: 'C', len: 12, dec: 0 },
        { name: "name", type: 'C', len: 36, dec: 0 },
        { name: "trade_volume", type: 'N', len: 10, dec: 0 },
        { name: "trade_amount", type: 'N', len: 12, dec: 2 },
        { name: "open", type: 'N', len: 8, dec: 2 },
        { name: "high", type: 'N', len: 8, dec: 2 },
        { name: "low", type: 'N', len: 8, dec: 2 },
        { name: "close", type: 'N', len: 8, dec: 2 },
        { name: "diff", type: 'N', len: 8, dec: 2 },
        { name: "trade_count", type: 'N', len: 8, dec: 0 },
        { name: "", type: 0, len: 0, dec: 0 } // Sentinel Node
    ];

    const structSize = 32; // sizeof(EZ_FIELD_NODE)
    const totalBytes = structSize * fdt.length;
    const ptr = Module._malloc(totalBytes);
    const ptrNum = Number(ptr);

    /* Zero-fill memory buffer safely */
    if (Module.HEAPU8) {
        Module.HEAPU8.fill(0, ptrNum, ptrNum + totalBytes);
    }

    /* Populate FDT fields into WASM memory */
    fdt.forEach((node, i) => {
        const offset = ptrNum + (i * structSize);

        if (node.name && node.name.length > 0) {
            Module.stringToUTF8(node.name, offset, 16);
        }

        if (node.type) {
            const typeCode = typeof node.type === 'string' ? node.type.charCodeAt(0) : node.type;
            Module.setValue(offset + 16, typeCode, 'i8'); // type
            Module.setValue(offset + 17, node.len, 'i8');  // len
            Module.setValue(offset + 18, node.dec, 'i8');  // dec
        }
    });

    return BigInt(ptr);
}

class EzDbEngine {
    #handle = 0n;

    constructor(handle) {
        this.#handle = BigInt(handle);
    }

    static createDatabase(filePath, schemaPtr) {
        const cPath = passString(filePath);
        try {
            return Module._ez_dbcreate(cPath, schemaPtr);
        } finally {
            Module._free(cPath);
        }
    }

    static openDatabase(filePath) {
        const cPath = passString(filePath);
        try {
            const h = Module._ez_dbuse(cPath, 0n);
            return h ? new EzDbEngine(h) : null;
        } finally {
            Module._free(cPath);
        }
    }

    append(line, count = 1, delimiter = ',') {
        const isReusable = Buffer.byteLength(line, 'utf8') + 1 < MAX_LINE_BYTES && delimiter === ',';
        const cLine = isReusable ? getReusableLinePtr(line) : passString(line);
        const cDelim = isReusable ? getReusableDelimPtr(delimiter) : passString(delimiter);

        try {
            return Module._ez_dbappend(this.#handle, cLine, BigInt(count), cDelim) === 0;
        } finally {
            if (!isReusable) {
                Module._free(cLine);
                Module._free(cDelim);
            }
        }
    }

    closeAll() {
        Module._ez_dbclose_all();
    }
}

/** Synchronous Single-Threaded CSV Batch Data Injection */
function runSingleThreadStressTest(dbEngine, csvFilePath) {
    if (!fs.existsSync(csvFilePath)) {
        console.error(`[ERROR] CSV file not found: ${csvFilePath}`);
        return;
    }

    const fileContent = fs.readFileSync(csvFilePath, 'utf8');
    const lines = fileContent.split(/\r?\n/);

    if (lines.length === 0) {
        console.error("Error: Cannot read CSV header.");
        return;
    }

    console.log("=== [Single-Threaded Stress] Batch CSV Data Injection ===");

    let total = 0;
    const startTime = Date.now();

    /* Skip CSV Header (index 0) and inject remaining records */
    for (let i = 1; i < lines.length; i++) {
        const line = lines[i];
        if (line && line.trim().length > 0) {
            dbEngine.append(line, 1, ',');
            total++;
        }
    }

    const endTime = Date.now();
    const durationMs = endTime - startTime;

    console.log(`>>> Total Injected (${total} records) Time: ${durationMs.toFixed(3)} ms`);
    console.log(`>>> Overall Throughput: ${((total * 1000) / durationMs).toFixed(2)} TPS`);
}

async function main() {
    console.log("=== EDB 2.0 WebAssembly Physical Stress Master (Aligned SDK) ===");

    /* Wait for WASM Runtime Initialization to complete */
    Module = await ezEngineModule();
    console.log("[Info] WASM Engine initialized successfully.\n");

    const TEST_DB = "ez_full_stress.ebf";
    const CSV_FILE = "daily_2026-03-19.csv";

    /* Create Database if file does not exist */
    if (!fs.existsSync(TEST_DB)) {
        const schemaPtr = createFieldDefinitionTable();
        const status = EzDbEngine.createDatabase(TEST_DB, schemaPtr);
        Module._free(schemaPtr);
        console.log(`[DEBUG] ez_dbcreate status: ${status}`);
        if (status !== 0) {
            console.error(`ez_dbcreate failed with status: ${status}`);
            return;
        }
    }

    /* Open Database Workarea */
    const dbEngine = EzDbEngine.openDatabase(TEST_DB);
    if (!dbEngine) {
        console.error("Failed to open database file.");
        return;
    }

    /* Run Single-Threaded CSV Stress Test */
    runSingleThreadStressTest(dbEngine, CSV_FILE);

    /* System Resource Cleanup */
    dbEngine.closeAll();
    console.log("\n[SUCCESS] Stress test and resource cleanup completed.");
}

main().catch(console.error);