/* =================================================================================
 * ez_db_adapter.js - Shared Pool Data Mapper for Node.js Services
 * ================================================================================= */

const { EzDbEngine } = require('./ez_dbengine');
const path = require('path');

class EzDbAdapter {
    static #instance = null;

    constructor() {
        this.engine = EzDbEngine.getInstance();
        this.handles = new Map();
    }

    static getInstance() {
        if (!EzDbAdapter.#instance) {
            EzDbAdapter.#instance = new EzDbAdapter();
        }
        return EzDbAdapter.#instance;
    }

    getHandle(tableName) {
        const filePath = path.join('data', `${tableName}.ebf`);
        if (!this.handles.has(filePath)) {
            const h = this.engine.use(filePath);
            this.handles.set(filePath, h);
        }
        return this.handles.get(filePath);
    }

    insert(tableName, data) {
        const h = this.getHandle(tableName);
        const fields = this.engine.getFdt(h);

        const values = fields.map(f => (data[f.name] !== undefined ? data[f.name] : ''));
        const csvPayload = values.join(',');

        const status = this.engine.append(h, csvPayload, 1, ',');
        if (status !== 0) {
            throw new Error(`Atomic append failed on table ${tableName} | ${this.engine.getDetailedError(status)}`);
        }

        this.engine.commit(h);
        return this.engine.getRecordCount(h);
    }

    getBlobData(tableName, rowId, fieldName, sequence = 0, maxBufSize = 4 * 1024 * 1024) {
        const h = this.getHandle(tableName);
        return this.engine.getBlobData(h, rowId, fieldName, sequence, maxBufSize);
    }

    getBlobDataByPtr(tableName, blobPtr) {
        const h = this.getHandle(tableName);
        return this.engine.getBlobDataByPtr(h, blobPtr);
    }

    quantCompressF32To4Bit(inVec) {
        const vec = inVec instanceof Float32Array ? inVec : Float32Array.from(inVec);
        const dim = vec.length;
        if (dim === 0 || (dim & (dim - 1)) !== 0) return null;

        const res = this.engine.quantCompressF32(vec, dim);
        return res.success ? { packed: res.packed, minVal: res.min, maxVal: res.max } : null;
    }

    quantDecompress4BitToF32(inPacked, minVal, maxVal, dim) {
        if (!inPacked || dim <= 0 || (dim & (dim - 1)) !== 0 || inPacked.length < (dim >> 1)) {
            return null;
        }

        const res = this.engine.quantDecompressF32(inPacked, minVal, maxVal, dim);
        return res.success ? res.vec : null;
    }
    
}

module.exports = EzDbAdapter;