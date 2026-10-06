# EDB 2.0 C# (.NET) High-Concurrency FFI Subsystem

本模組提供 ez_dbengine 原生動態庫（C-Core）在 C# / .NET 環境下的極速 FFI 介面與高併發架構支援。

---

## 目錄結構說明

```text
ffi/cs/
├── build_windows.bat           # 專屬 Windows 一鍵編譯腳本 (輸出至 run_win)
├── build_linux.sh              # 專屬 Linux 一鍵編譯腳本 (輸出至 run_linux)
├── run_win/                    # Windows 執行環境 (ez_dbengine.dll + ez_stress_master.exe)
├── run_linux/                  # Linux 執行環境 (libez_dbengine.so + ez_stress_master)
├── ez_stress_master.csproj     # .NET 專案檔
├── ez_dbengine.cs              # 核心驅動 (Native P/Invoke 原始宣告 + EzDBEngine 無狀態單例)
├── ez_db_adapter.cs            # 業務適配層 (Shared Instance 句柄池 + 欄位自動映射)
└── ez_stress_master.cs         # 核心極限壓測基準 (直接調用 EzDBEngine + 跨執行緒句柄調度)
```

# 核心設計與角色分工 (Architecture Roles)
* 1. ez_dbengine.cs (底層無狀態單例驅動)
職責：封裝所有原生 C-API（P/Invoke）符號、記憶體封裝結構體（EZ_FIELD_NODE、EZ_TAG_INFO）以及 EzDBEngine.Instance 無狀態單例。

特性：

完全無狀態（Stateless）：所有 CRUD、導航與檢索 API 皆需顯式傳入 ulong handle，驅動本身不保存任何 Table 或 Cursor 狀態。

線程安全（Thread-Safe）：支援多執行緒並行發起原子 Append 與就地 Row Replace，直接對接底層 OS 的極速異步佇列（Windows IOCP / Linux io_uring）。

* 2. ez_db_adapter.cs (業務層 Shared Instance 適配器)
職責：專為 WebAPI / SaaS（如 ASP.NET Core、微服務）設計的資料映射與快取池層。

特性：

句柄快取（Handle Registry）：內部維護 ConcurrentDictionary<string, ulong>，確保同一張資料表在 Process 生命週期內只開啟一次，杜絕每個 Request/Session 重複 Use/Close。

自動封裝 Payload：接收高階資料字典（如 Dictionary<string, string>），自動根據 FDT 結構組裝 CSV Payload 進行原子寫入。

* 3. ez_stress_master.cs (驅動極限壓力測試)
注意：ez_stress_master 預設直接調用 EzDBEngine.Instance，不透過 ez_db_adapter。

原因：壓測的主要目標是量測 C-Core + FFI 驅動管線 本身的極限吞吐量（Throughput）與硬體並發效能。測試程式自行管理 4-Worker 執行緒並將同一組 ulong handle 傳入各執行緒，以驗證底層無鎖與原子寫入的極限 TPS；若需測試業務層快取池機制，可另外參考 EzDbAdapter 的調用方式。

# 編譯與執行說明 (Execution Guide)

* 1. 準備原生動態庫與資料檔
請確認專案目錄（ffi/cs）或輸出目錄下具備：

ez_dbengine.dll (Windows) 或 libez_dbengine.so (Linux)

daily_2026-03-19.csv (測試用真實盤後資料)

* 2. Windows 一鍵編譯與執行
```text
build_windows.bat
cd run_win
ez_stress_master.exe
```
* 3. Linux 一鍵編譯與執行
```text
chmod +x build_linux.sh
./build_linux.sh
cd run_linux
./ez_stress_master
```
* 4. 使用 .NET CLI 直接執行
```text
dotnet run -c Release
```

# ffi 說明
```text
 =================================================================
 ez_stress_master.cs - EDB 2.0 C# (.NET) Physical Stress Master & Benchmark
 
 =================================================================
 [C# / .NET 原生 P/Invoke 環境配置與執行說明 / Execution Guide]
 
 1. 專案初始化與檔名切換 (Project Setup & Rename):
    --------------------------------------------------------------
    cd ffi/cs
    dotnet new console --force && ren Program.cs ez_stress_master.cs
 
 2. 檔名與資料檔準備 (Native Library & Data Files):
    --------------------------------------------------------------
    請確認專案目錄 (ffi/cs) 下已包含：
    - ez_dbengine.dll (或 libez_dbengine.so)
    - daily_2026-03-19.csv
 
 3. 執行極速壓力測試 (Release Run Mode):
    --------------------------------------------------------------
    dotnet run -c Release
 =================================================================
 ```