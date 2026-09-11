using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

/* =================================================================
 * ez_stress_master.cs - EDB 2.0 C# (.NET) Physical Stress Master & Benchmark
 * 
 * =================================================================
 * [C# / .NET 原生 P/Invoke 環境配置與執行說明 / Execution Guide]
 * 
 * 1. 專案初始化與檔名切換 (Project Setup & Rename):
 *    --------------------------------------------------------------
 *    cd ffi/cs
 *    dotnet new console --force && ren Program.cs ez_stress_master.cs
 * 
 * 2. 檔名與資料檔準備 (Native Library & Data Files):
 *    --------------------------------------------------------------
 *    請確認專案目錄 (ffi/cs) 下已包含：
 *    - ez_dbengine.dll (或 libez_dbengine.so)
 *    - daily_2026-03-19.csv
 * 
 * 3. 執行極速壓力測試 (Release Run Mode):
 *    --------------------------------------------------------------
 *    dotnet run -c Release
 * ================================================================= */

namespace EzDbEngineBenchmark
{
    // -----------------------------------------------------------------
    // [1. 實體記憶體結構體定義] 嚴格 1-Byte 緊密對齊 (Pack = 1)
    // -----------------------------------------------------------------
    [StructLayout(LayoutKind.Sequential, Pack = 1)]
    public struct EZ_FIELD_NODE
    {
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 52)]
        public byte[] name;        /* 52 Bytes UTF-8 Field Name */
        public byte type;          /* 1 Byte Data Type ('C', 'N', etc.) */
        public uint len;           /* 4 Bytes Physical Length */
        public byte dec;           /* 1 Byte Decimal Places */
        public byte storage;       /* 1 Byte (0: Inline, 1: Remote) */
        public uint offset;        /* 4 Bytes Start Offset */
        public byte zbf_sequence;  /* 1 Byte Padding */

        public static EZ_FIELD_NODE Create(string fieldName, char fieldType, uint length, byte decimalPlaces)
        {
            var node = new EZ_FIELD_NODE
            {
                name = new byte[52],
                type = (byte)fieldType,
                len = length,
                dec = decimalPlaces,
                storage = 0,
                offset = 0,
                zbf_sequence = 0
            };
            byte[] nameBytes = Encoding.UTF8.GetBytes(fieldName);
            Array.Copy(nameBytes, node.name, Math.Min(nameBytes.Length, 52));
            return node;
        }
    }

    [StructLayout(LayoutKind.Sequential, Pack = 1)]
    public struct EZ_MIGRATE_REPORT
    {
        public ulong total_records;
        public uint field_count;
        public uint record_size;
    }

    // -----------------------------------------------------------------
    // [2. P/Invoke Native C DLL 宣告區]
    // -----------------------------------------------------------------
    internal static class NativeEngine
    {
        /*
        #if DEBUG
            // 🟢 Debug 模式：明確載入 debug 目錄下的 DLL
            private const string LIB_NAME = "debug/ez_dbengine.dll";
        #else
            // 🔴 Release 模式：明確載入 release 目錄下的 DLL
            private const string LIB_NAME = "release/ez_dbengine.dll";
        #endif
        */
        private const string LIB_NAME = "ez_dbengine"; // 自動匹配 ez_dbengine.dll 或 libez_dbengine.so

        [DllImport(LIB_NAME, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Ansi)]
        public static extern int ez_db_create(string filename, [In] EZ_FIELD_NODE[] fdt);

        [DllImport(LIB_NAME, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Ansi)]
        public static extern ulong ez_db_open(string filename, ref EZ_MIGRATE_REPORT rep);

        [DllImport(LIB_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern void ez_db_dump_workarea(ulong handle);

        [DllImport(LIB_NAME, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Ansi)]
        public static extern int ez_db_append(ulong handle, string line, uint count, string delim);

        [DllImport(LIB_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int ez_db_commit(ulong handle);

        [DllImport(LIB_NAME, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Ansi)]
        public static extern int ez_db_create_index(ulong handle, string idx_name, string field_name, int is_unique);

        [DllImport(LIB_NAME, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Ansi)]
        public static extern int ez_db_seek_by_tag(ulong handle, string idx_name, string key);

        [DllImport(LIB_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern uint ez_db_recsize(ulong handle);

        [DllImport(LIB_NAME, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Ansi)]
        public static extern int ez_db_get_record(ulong handle, uint tag_id, string tag_name, [Out] byte[] record_buf, uint rec_size, int include_deleted);

        [DllImport(LIB_NAME, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Ansi)]
        public static extern int ez_db_skip(ulong handle, uint tag_id, string tag_name, int step);

        [DllImport(LIB_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int ez_db_close_all();
    }

    // -----------------------------------------------------------------
    // [3. 主測試邏輯與 Benchmarking 引擎]
    // -----------------------------------------------------------------
    class Program
    {
        private const string TEST_DB = "ez_full_stress.ebf";
        private const string CSV_FILE = "daily_2026-03-19.csv";
        private const int NUM_THREADS = 4;

        static Program()
        {
            NativeLibrary.SetDllImportResolver(typeof(NativeEngine).Assembly, (libraryName, assembly, searchPath) =>
            {
                if (libraryName == "ez_dbengine")
                {
                    string subDir = "release";
#if DEBUG
                    subDir = "debug";
#endif
                    string extension = RuntimeInformation.IsOSPlatform(OSPlatform.Windows) ? ".dll" : ".so";
                    string fileName = $"ez_dbengine{extension}";

                    // 1. 優先尋找當前工作目錄下的 subDir (例如 ffi/cs/debug/ez_dbengine.dll)
                    string pathFromCwd = Path.Combine(Directory.GetCurrentDirectory(), subDir, fileName);
                    if (File.Exists(pathFromCwd)) return NativeLibrary.Load(pathFromCwd);

                    // 2. 備援尋找 BaseDirectory 下的 subDir
                    string pathFromBase = Path.Combine(AppContext.BaseDirectory, subDir, fileName);
                    if (File.Exists(pathFromBase)) return NativeLibrary.Load(pathFromBase);

                    // 3. 備援直接尋找 BaseDirectory 同級目錄 (若 .csproj 已將 OutputPath 設為 debug/ 或 release/)
                    string pathDirect = Path.Combine(AppContext.BaseDirectory, fileName);
                    if (File.Exists(pathDirect)) return NativeLibrary.Load(pathDirect);
                }
                return IntPtr.Zero;
            });
        }

        static void Main(string[] args)
        {
            Console.WriteLine("=== EDB 2.0 C# (.NET 9) Physical Stress Master & Benchmark ===");

            if (File.Exists(TEST_DB)) File.Delete(TEST_DB);
            if (File.Exists("ez_full_stress_dx_code.edx")) File.Delete("ez_full_stress_dx_code.edx");
            if (File.Exists("ez_full_stress_dx_date.edx")) File.Delete("ez_full_stress_dx_date.edx");

            Stopwatch totalSw = Stopwatch.StartNew();

            // 1. 初始化 Schema FDT (11 欄位 + 1 結尾節點)
            EZ_FIELD_NODE[] fdt = new EZ_FIELD_NODE[12];
            fdt[0]  = EZ_FIELD_NODE.Create("date",         'C', 10, 0);
            fdt[1]  = EZ_FIELD_NODE.Create("code",         'C', 12, 0);
            fdt[2]  = EZ_FIELD_NODE.Create("name",         'C', 36, 0);
            fdt[3]  = EZ_FIELD_NODE.Create("trade_volume", 'N', 10, 0);
            fdt[4]  = EZ_FIELD_NODE.Create("trade_amount", 'N', 12, 2);
            fdt[5]  = EZ_FIELD_NODE.Create("open",         'N',  8, 2);
            fdt[6]  = EZ_FIELD_NODE.Create("high",         'N',  8, 2);
            fdt[7]  = EZ_FIELD_NODE.Create("low",          'N',  8, 2);
            fdt[8]  = EZ_FIELD_NODE.Create("close",        'N',  8, 2);
            fdt[9]  = EZ_FIELD_NODE.Create("diff",         'N',  8, 2);
            fdt[10] = EZ_FIELD_NODE.Create("trade_count",  'N',  8, 0);
            fdt[11] = new EZ_FIELD_NODE(); // 結尾 Node (type = 0)

            // 2. 建立 EBF 物理資料庫檔案
            if (!File.Exists(TEST_DB))
            {
                int status = NativeEngine.ez_db_create(TEST_DB, fdt);
                Console.WriteLine($"[DEBUG] ez_db_create status: {status}");
                if (status != 0) return;
            }

            // 3. 掛載資料庫 Handle
            var mRep = new EZ_MIGRATE_REPORT();
            ulong handle = NativeEngine.ez_db_open(TEST_DB, ref mRep);
            if (handle == 0)
            {
                Console.WriteLine("🚨 [ERROR] Cannot open DB handle via Native ez_dbengine.");
                return;
            }

            NativeEngine.ez_db_dump_workarea(handle);

            // 4. 執行 4-Bucket 壓力測試
            Run4BucketStressTest(handle, CSV_FILE);

            // 5. 建立 Tag 索引測試
            Stopwatch idxSw = Stopwatch.StartNew();
            NativeEngine.ez_db_create_index(handle, "idx_code", "code", 1);
            idxSw.Stop();
            Console.WriteLine($"<<< ez_db_create_index | Tag: idx_code | Time: {idxSw.Elapsed.TotalMilliseconds:F3} ms");

            // 6. 測試 Tag 檢索與迴圈讀取 (Seeking 0050)
            if (NativeEngine.ez_db_seek_by_tag(handle, "idx_code", "0050") == 0)
            {
                uint recSize = NativeEngine.ez_db_recsize(handle);
                byte[] rawBuf = new byte[recSize];
                int rollingCount = 0;

                // ✅ 透過指定的 Tag 軌道讀取資料 (tag_id = 0, tag_name = "idx_code")
                while (NativeEngine.ez_db_get_record(handle, 0, "idx_code", rawBuf, recSize, 0) == 0)
                {
                    // ✅ 解析股票代碼 (date 佔 10 Bytes，code 佔 12 Bytes，從 Offset 10 開始)
                    string code = Encoding.UTF8.GetString(rawBuf, 10, 12).TrimEnd('\0', ' ');

                    // ✅ 只要股票代碼不是 "0050"，代表索引相符區段已結束，立即退出迴圈！
                    if (!code.StartsWith("0050")) break;
                    rollingCount++;
                    // ✅ 依據該 Tag 軌道向下前進一個節點
                    if (NativeEngine.ez_db_skip(handle, 0, "idx_code", 1) != 0) break;
                }
                Console.WriteLine($">>> 0050 Rolling Read Count: {rollingCount}");
            }

            NativeEngine.ez_db_close_all();
            totalSw.Stop();

            Console.WriteLine($"\nTotal Performance: {totalSw.Elapsed.TotalMilliseconds:F3} ms");
        }

        private static void Run4BucketStressTest(ulong handle, string csvFilename)
        {
            List<string>[] buckets = new List<string>[NUM_THREADS];
            for (int i = 0; i < NUM_THREADS; i++) buckets[i] = new List<string>();

            int totalRecords = 0;
            Console.WriteLine("\n=== [4-Bucket Stress] Parsing CSV and Distributing into Buckets ===");

            if (File.Exists(csvFilename))
            {
                using (var reader = new StreamReader(csvFilename))
                {
                    reader.ReadLine(); // Skip header
                    string? line;
                    while ((line = reader.ReadLine()) != null)
                    {
                        buckets[totalRecords % NUM_THREADS].Add(line);
                        totalRecords++;
                    }
                }
            }
            else
            {
                Console.WriteLine("[WARNING] CSV file not found, generating 10,000 mock records...");
                for (int i = 0; i < 10000; i++)
                {
                    buckets[i % NUM_THREADS].Add("2026-03-19,0050,元大台灣50,1523000,213220000.00,140.00,141.50,139.80,141.00,1.00,1250");
                    totalRecords++;
                }
            }

            for (int i = 0; i < NUM_THREADS; i++)
            {
                Console.WriteLine($"  ├─► Bucket [{i}] loaded with {buckets[i].Count:N0} records");
            }

            Console.WriteLine("\n=== [4-Bucket Stress] Executing Native ez_db_append ===");

            Stopwatch stressSw = Stopwatch.StartNew();
            double[] workerTimes = new double[NUM_THREADS];

            for (int t = 0; t < NUM_THREADS; t++)
            {
                Stopwatch wSw = Stopwatch.StartNew();
                foreach (var line in buckets[t])
                {
                    NativeEngine.ez_db_append(handle, line, 1, ",");
                }
                wSw.Stop();
                workerTimes[t] = wSw.Elapsed.TotalMilliseconds;
            }

            stressSw.Stop();
            NativeEngine.ez_db_commit(handle);

            double totalMs = stressSw.Elapsed.TotalMilliseconds;
            double tps = totalMs > 0 ? (totalRecords * 1000.0) / totalMs : 0;

            Console.WriteLine("╔═══════════════════════════════════════════════════════════════════╗");
            Console.WriteLine("║  [4-THREAD BUCKET STRESS REPORT - C# .NET NATIVE]                 ║");
            Console.WriteLine("╠═══════════════════════════════════════════════════════════════════╣");
            for (int i = 0; i < NUM_THREADS; i++)
            {
                Console.WriteLine($"  │ Thread [{i}] Execution Time: {workerTimes[i],8:F3} ms ({buckets[i].Count:N0} recs)");
            }
            Console.WriteLine("  ├─────────────────────────────────────────────────────────────────┤");
            Console.WriteLine($"  │ Total Injected Records : {totalRecords:N0}");
            Console.WriteLine($"  │ Total Elapsed Time     : {totalMs,8:F3} ms");
            Console.WriteLine($"  │ Overall Throughput     : {tps,8:F2} TPS");
            Console.WriteLine("╚═══════════════════════════════════════════════════════════════════╝");
        }
    }
}