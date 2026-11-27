using System;
using System.IO;
using System.Collections.Concurrent;
using System.Collections.Generic;

namespace EzDbEngine
{
    public sealed class EzDbAdapter
    {
        private static readonly Lazy<EzDbAdapter> _lazy = new Lazy<EzDbAdapter>(() => new EzDbAdapter());
        public static EzDbAdapter Instance => _lazy.Value;

        private readonly EzDBEngine _engine;
        private readonly ConcurrentDictionary<string, ulong> _handles;

        private EzDbAdapter()
        {
            _engine = EzDBEngine.Instance;
            _handles = new ConcurrentDictionary<string, ulong>();
        }

        public ulong GetHandle(string tableName)
        {
            string filePath = Path.Combine("data", $"{tableName}.ebf");
            return _handles.GetOrAdd(filePath, path => _engine.Use(path));
        }

        public ulong Insert(string tableName, Dictionary<string, string> data)
        {
            ulong h = GetHandle(tableName);
            var fdt = _engine.GetFdt(h);

            var values = new List<string>(fdt.Count);
            foreach (var f in fdt)
            {
                string name = f.GetName();
                values.Add(data.TryGetValue(name, out var val) ? val : "");
            }

            string csvPayload = string.Join(",", values);
            int st = _engine.Append(h, csvPayload, 1, ",");
            if (st != 0)
            {
                throw new InvalidOperationException($"Atomic append failed on table: {tableName} | Detail: {_engine.GetDetailedError(st)}");
            }
            _engine.Commit(h);
            return _engine.GetRecordCount(h);
        }

        public byte[]? GetBlobData(string tableName, ulong rowId, string fieldName, uint sequence = 0, uint maxBufSize = 4 * 1024 * 1024)
        {
            ulong h = GetHandle(tableName);
            return _engine.GetBlobData(h, rowId, fieldName, sequence, maxBufSize);
        }

        public byte[]? GetBlobDataByPtr(string tableName, EZ_BLOB_PTR blobPtr)
        {
            ulong h = GetHandle(tableName);
            if (blobPtr.logical_length == 0) return Array.Empty<byte>();

            byte[] buf = new byte[blobPtr.logical_length];
            int st = _engine.GetBlobDataByPtr(h, ref blobPtr, buf);
            return st == 0 ? buf : null;
        }

        public (byte[] Packed, float MinVal, float MaxVal)? QuantCompressF32To4Bit(float[] inVec)
        {
            if (inVec == null || inVec.Length == 0) return null;
            uint dim = (uint)inVec.Length;
            if ((dim & (dim - 1)) != 0) return null;

            byte[] packed = new byte[dim / 2];
            float minVal = 0f;
            float maxVal = 0f;

            int st = _engine.QuantCompressF32(inVec, dim, packed, ref minVal, ref maxVal);
            return st == 0 ? (packed, minVal, maxVal) : null;
        }

        public float[]? QuantDecompress4BitToF32(byte[] inPacked, float minVal, float maxVal, uint dim)
        {
            if (inPacked == null || dim == 0 || (dim & (dim - 1)) != 0 || inPacked.Length < (dim / 2))
            {
                return null;
            }

            float[] outVec = new float[dim];
            int st = _engine.QuantDecompressF32(inPacked, minVal, maxVal, dim, outVec);
            return st == 0 ? outVec : null;
        }

    }
}