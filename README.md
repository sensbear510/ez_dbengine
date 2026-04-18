<<<<<<< HEAD
# ez_dbengine (EBF 2.0) 🚀

![Language](https://img.shields.io/badge/Language-C%2F%2B%2B-blue.svg)
![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20Linux%20%7C%20Android%20%7C%20macOS-lightgrey.svg)
![Paradigm](https://img.shields.io/badge/Paradigm-Xbase%20%2F%20Clipper-orange.svg)
![Architecture](https://img.shields.io/badge/Arch-64--bit-critical.svg)

**ez_dbengine** is an ultra-lightweight, high-performance local database engine written in C/C++. It is designed for extreme I/O performance and seamless cross-platform FFI,Python (e.g., Flutter/Dart, Python) AI integration.  
**ez_dbengine** 是一個輕量、高效能的區域型資料庫操作套件 (Local Database Engine)，使用 C/C++ 語言打造，專為極致 I/O 效能與跨平台 FFI,Python  (如 Flutter/Dart,Python...) 整合 對於 Edge 端的 AI 處理 而設計。

The core objective of this project is to bring the intuitive, blazing-fast database operation philosophy of the early **Clipper / FoxPro** era into modern AI applications. We retained the familiar Xbase cursor navigation 
semantics while replacing the underlying layer with a modern, customized index structure and high-concurrency I/O models, completely solving the historical pain points of traditional desktop databases.  
本專案的核心目標，是將早期 **Clipper / FoxPro** 那套直覺、方便的資料庫操作哲學帶入現代AI應用中。我們保留了開發者最熟悉的 Xbase 游標導航語義，同時在底層替換了現代化的自定義索引結構與高併發 I/O 模型，徹底解決了傳統桌面資料庫的歷史痛點。

---

📄 License / 授權聲明
Copyright (C) 2026 CHI HSIUNG YANG(楊啟雄). Licensed under the MIT License.  
本專案採用 MIT 授權條款。您可以自由地使用、修改及商業化，唯須保留原作者之版權聲明。

---

## 💡 Core Philosophy / 核心設計理念

### 1. Resurrecting Clipper / FoxPro Semantics (復刻 Clipper / FoxPro 操作語義)
No need for tedious SQL query assembly or ORM mapping. `ez_dbengine` provides native, intuitive cursor operation commands (e.g., `SKIP`, `GOTO`, `SEEK`, `EOF`, `BOF`). This makes data processing logic highly compact, especially suitable for business logic scenarios requiring record-by-record scanning and real-time calculations on massive local datasets.  
不再需要繁瑣的 SQL 語句組裝與 ORM 映射。`ez_dbengine` 提供原生、直覺的游標操作指令（如 `SKIP`, `GOTO`, `SEEK`, `EOF`, `BOF`）。這讓資料處理邏輯更加緊湊，特別適合需要對本地端大量數據進行逐筆掃描、即時計算的商務邏輯場景。

### 2. Ending the "Broken Index" Nightmare (終結「索引斷鍊」的歷史痛點)
The greatest pain point for early Clipper/FoxPro developers was frequent "index corruption" and endless `REINDEX`ing. This engine utilizes a **custom robust index data structure** coupled with a **physical fingerprint verification mechanism**, ensuring an absolute binding between data records and index tags. Even under unexpected power losses or heavy write scenarios, index stability is maintained.  
早期的 Clipper/FoxPro 開發者最痛苦的莫過於頻繁的「索引損壞」與無止盡的 `REINDEX`。本引擎採用了**自定義的強健索引資料結構**與**物理指紋驗證機制**，確保資料紀錄與索引標籤之間的絕對綁定。即使在異常斷電或頻繁寫入的情況下，也能維持索引的穩定性，大幅降低維護成本。
Automated Shadow Mounting (全自動影子掛載): When calling ez_dbuse, the engine automatically scans and mounts up to 8 corresponding .edx files based on the header's inline_tags, eliminating manual index management.  
(呼叫 ez_dbuse 時，引擎會根據標頭定義自動掃描並掛載最多 8 組 .edx 檔案，徹底實現索引管理自動化。) 


Integrity Write Lock (數據一致性物理鎖): ez_dbappend strictly verifies index handles; if a defined index file is missing, the write operation is rejected to ensure data-index synchronization.  
(ez_dbappend 嚴格校驗索引控點，若定義的索引檔缺失，將強制拒絕寫入，從根源確保數據與索引的絕對同步。)

### 3. OS-Level High-Concurrency I/O Models (自適應非同步 I/O 實裝 作業系統級高併發 I/O 模型)
Traditional local databases are bottlenecked by single-threaded synchronous I/O. `ez_dbengine` deeply integrates modern OS asynchronous I/O technologies with adaptive fallback mechanisms:  
傳統的區域資料庫受限於單執行緒的同步 I/O。`ez_dbengine` 在底層深度整合了現代作業系統的非同步噴射 I/O 技術，並針對不同核心提供自適應的降級機制：
* **Windows**: Supports `IoRing` (Win 11) / `IOCP` / `ReadFileEx`
* **Linux / Android**: Supports the cutting-edge `io_uring`, with backward compatibility for rock-solid `epoll` and `AIO` event-driven mechanisms.
* **macOS / iOS**: Supports `kqueue` / `POSIX aio`

Through an underlying 64-Slot Ring Buffer and Lock-free atomic polling mechanism, it achieves non-blocking data throughput, pushing local data processing speeds to hardware limits.  
透過底層 64 Slots 的環形緩衝 (Ring Buffer) 與 Lock-free 原子輪詢叫號機制，實現無阻塞的資料吞吐，讓本地資料處理速度（特別是在行動裝置的快閃記憶體上）達到硬體極限。

---
## 🏗️ System Architecture / 系統架構圖

![EBF 2.0 Architecture](./docs/ebf_architecture03.png)

> **Figure 1**: EBF 2.0 Physical Storage & Asynchronous I/O Engine Architecture. This diagram illustrates the complete data flow, starting from front-end FFI (Flutter/Python) to the core 16-WorkArea slots. Data is then "jetted" through a 64-slot Ring Buffer to native OS-level I/O models, including io_uring (Linux), kqueue (macOS/iOS), and IORing (Windows).  
> **Figure 1**: EBF 2.0 物理儲存與非同步 I/O 引擎架構。展示了從前端 FFI (Flutter/Python) 到核心 16 個 WorkArea Slots，再透過 64-Slot Ring Buffer 噴射至各平台原生 I/O (io_uring/kqueue/IORing) 的完整流程。
## ✨ Technical Features / 底層技術特性

* **🧱 Absolute Physical Alignment / 絕對物理對齊 (空間換取效率)**
  Leverages dynamic length alignment to boost I/O performance. The entire table utilizes 0x20 (Space) physical padding to eliminate file system sparse holes. Every record is precisely locked to a 4K-factor boundary (ranging from 128B to 4096B) based on its schema size, achieving extreme flash memory page alignment.  
  採用動態對齊長度推進IO效能，全表採用 `0x20` (Space) 實體填充，避免檔案系統空洞，所有紀錄根據結構大小，精確鎖定於 4K 因數邊界 (128B ~ 4096B)，實現極致的快閃記憶體分頁對齊。
* **🛡️ Physical Fingerprint / 物理指紋防禦 (FNV-1a)**
  Every record carries a 64-bit Hash verification covering `_row_id`, `_timestamp`, and the `user data[]`. Silent corruption is strictly prevented.
  每筆紀錄自帶 64-bit Hash 驗證。防禦範圍涵蓋 `_row_id`、`_timestamp` 與 `用戶數據區`，任何硬碟層級的靜默損壞皆無所遁形。
* **🔄 Dynamic Schema Evolution / 動態結構演進**

### 📂 Project Layout / 目錄結構

```text
.
├── source/           # Core Engine Source Code (.c, .h)
├── test/             # Unit Tests & Sample Data (.ebf, .edx)
├── include/          # Public API Headers (Optional)
├── build_win/        # Build Artifacts & Binaries in Windows
├── build_linux/      # Build Artifacts & Binaries in Linux
├── docs/             # Documentation & README images
└── CMakeLists.txt    # Global Build Configuration

.
├── source/           # 核心引擎 (.c, .h)
├── test/             # 壓力測試與測試數據 (.ebf, .edx)
├── include/          # 公開標頭檔 (選用)
└── CMakeLists.txt    # 全域跨平台編譯設定

```


## 📚 核心指令集 (Core API Reference)
This engine's API design pays close attention to Xbase semantics and has undergone physical-level optimizations for C language features. The following is a list of the core supported commands:  
本引擎的 API 設計高度致敬 Xbase 語義，並針對 C 語言特性進行了物理層級的優化。以下為核心支援的指令一覽：

### 📂 1. 資料庫與工作區管理 (Database & Workspace)
| 函式 (API)        | 功能對應 (Xbase) | 說明 
| :---              | :---            | :---                               
| `ez_dbcreate`     | `CREATE`        | 建立全新 EBF 資料庫與 4K 物理標頭。
| `ez_dbuse`        | `USE`           | 開啟資料庫，自動掛載 8 組影子索引，具備斷電自動修復機制。
| `ez_dbclose_all`  | `CLOSE ALL`     | 安全關閉所有工作區，同步釋放所有索引 Handle 防止洩漏。
| `ez_dbselect`     | `SELECT`        | 切換當前的工作區 (支援 0~15 共 16 個獨立 WorkArea)。 
| `ez_dbsetorder`   | `SET ORDER TO`  | 切換當前使用的索引標籤 (支援 8 組內嵌 Tag)。 

### 🧭 2. 游標導航 (Cursor Navigation)
完全無縫接軌 Clipper 的逐筆掃描哲學，結合 16 Physical WorkArea Slots 快取，導航幾乎是零延遲。

| 函式 (API)        | 功能對應 (Xbase)  | 說明 
| :---              | :---             | :--- 
| `ez_dbgotop`      | `GO TOP`         | 游標移至首筆
| `ez_dbgobottom`   | `GO BOTTOM`      | 游標移至末筆
| `ez_dbskip`       | `SKIP n`         | 游標相對移動 n 筆 (支援正負數)。 
| `ez_dbgoto`       | `GOTO n`         | 游標絕對定位至指定實體紀錄編號 (RecNo)。 
| `ez_db_eof`       | `EOF()`          | 判斷是否已達檔案尾端
| `ez_db_bof`       | `BOF()`          | 判斷是否已達檔案開頭。 
| `ez_db_recno`     | `RECNO()`        | 取得當前紀錄編號
| `ez_db_lastrec`   | `LASTREC()`      | 取得當前總筆數。 

### 📝 3. 資料操作與查詢 (Data Manipulation & Query)
所有的寫入與讀取皆受 **物理指紋** 保護，確保資料的絕對純淨。

| 函式 (API)            | 功能對應 (Xbase)  | 說明 
| :---                  | :---             | :--- 
| `ez_dbseek`           | `SEEK`           | O(log N) 極速二分搜尋，自動利用當前設定的索引樹。 
| `ez_dbseek_by_tag`    | `SEEK`           | O(log N) 極速二分搜尋，直接指定 NDX TagName 不需要 SELECT 。 
| `ez_dbseek_by_tag_id` | `SEEK`           | O(log N) 極速二分搜尋，直接指定 NDX TagId 不需要 SELECT。 
| `ez_dbappend`         | `APPEND BLANK`   | 尾部新增紀錄，含索引缺失禁寫保護與自動 Hash 封裝。 [
| `ez_dbreplace`        | `REPLACE`        | 更新指定欄位內容，並觸發 指紋重鑄。 
| `ez_get_record`       | `Scatter Memvar` | 讀取當前紀錄的純淨 用戶數據，自帶 Hash 攔截防禦。 
| `ez_dbdelete`         | `DELETE`         | 邏輯刪除 (標記 `_row_id` 最高位元)。 
| `ez_dbget_batch_alloc`| (現代擴充)        | 向量化批量交割，一次性提取大量匹配資料 (支援 1% 物理抽樣校驗)。 

### 🏗️ 4. 結構演進與維護 (Schema Evolution & Maintenance)
| 函式 (API)            | 功能對應 (Xbase)   | 說明
| :---                  | :---              | :--- 
| `ez_dbalter`          | `MODIFY STRUCTURE`| 動態修改欄位結構。自動判定輕量改名或啟動重量級重組。 
| `ez_dbpack`           | `PACK`            | 物理清除被邏輯刪除的紀錄，並重新壓實檔案。 
| `ez_db_reconstruct`   | (引擎底層)         | 處理資料搬家、Offset 重新映射與 索引同步重生 的核心重組器。
| `ez_dbcommit`         | `COMMIT`          | 將 WorkArea 中髒掉的 4K Header 強制噴射同步至硬碟 (fsync)。 

### 🗂️ 5. 索引建立與管理 (Indexing & `.edx` Physical Alignment)
This engine addresses the pain point of traditional Xbase indexes being prone to corruption. It employs a `.edx` structure that is deeply bound to a 120-byte physical fingerprint, ensuring absolute consistency between the database (`.ebf`) and the index file (`.edx`).  
解決傳統 Xbase 索引易損壞的痛點。本引擎採用與 物理指紋深度綁定的 `.edx` 結構，確保資料庫 (`.ebf`) 與索引檔 (`.edx`) 之間的絕對一致性。

**【.edx entity node specifications】**
Each index node (Node) has a fixed length of `Key_Length + 8 Bytes`:
* `Key`: The field value extracted from the entity (e.g., a 10-byte string).
* `RowID` (8 bytes): Corresponds to `_row_id` in `.ebf`, ensuring 100% accurate positioning.

| Function (API)        | Functional Correspondence (Xbase) | Description
| :---                  | :---                              | :---
| `ez_dbcreate_index`   | `INDEX ON`                        | **【Tree Creation】** Scans `.ebf` entity data, extracts `[Key + RowID]` into memory, sorts it at high speed, and then continuously writes it to `.edx` files. After completion, the root_ptr and node_count of the `.edx` file are written back to the 4K header (inline_tags array) of the `.ebf` file.
| `ez_dbsetorder`       | `SET ORDER TO`                    | **[Mounting]** Reads the `inline_tags[n]` of the `.ebf` header, loads the corresponding `.edx` control items (Handle), `root_ptr`, and `key_len` into the current `WorkArea` memory, ready for retrieval.
| `ez_dbreindex`        | `REINDEX`                         | **[Self-Healing]** Reads all index definitions recorded in the `.ebf` header, ignores existing `.edx` files, forces a rescan of the `.ebf` 128B blocks, and overwrites and rebuilds all `.edx` files from top to bottom, achieving physical-level link break repair.
| `ez_dbseek`           | `SEEK`                            | **[Addressing]** Relies on the `.edx` information mounted in the current WorkArea, and uses `io_safe_read` to perform an O(log N) binary search on the `.edx` file. If a match is found, the corresponding `RowID` is returned.

**【.edx 實體節點規格】**
每個索引節點 (Node) 長度固定為 `Key_Length + 8 Bytes`：
* `Key`：實體萃取出的欄位值 (例如 10B 的字串)。
* `RowID` (8B)：對應 `.ebf` 中的 `_row_id`，確保 100% 精確定位。

| 函式 (API)            | 功能對應 (Xbase)   | 說明 
| :---                  | :---              | :--- 
| `ez_dbcreate_index`   | `INDEX ON`        | **【造樹】** 掃描 `.ebf` 實體資料，萃取 `[Key + RowID]` 於記憶體中高速排序後，連續寫入 `.edx` 檔。完成後，將該 `.edx` 的實體起點 (`root_ptr`) 與筆數 (`node_count`) 寫回 `.ebf` 的 4K 標頭 (`inline_tags` 陣
| `ez_dbsetorder`       | `SET ORDER TO`    | **【掛載】** 讀取 `.ebf` 標頭的 `inline_tags[n]`，將對應的 `.edx` 控制項 (Handle)、`root_ptr` 與 `key_len` 載入當前 `WorkArea` 記憶體中，準備進行檢索。 
| `ez_dbreindex`        | `REINDEX`         | **【自癒】** 讀取 `.ebf` 標頭中記錄的所有索引定義，無視現有的 `.edx` 檔案，強制重新掃描 `.ebf` 128B 磚塊，並由上而下覆寫重建所有 `.edx` 檔案，達成物理級的斷鍊修復。
| `ez_dbseek`           | `SEEK`            | **【尋址】** 依賴當前 WorkArea 中掛載的 `.edx` 資訊，使用 `io_safe_read` 直接在 `.edx` 檔案上進行 O(log N) 的實體二分搜尋 (Binary Search)，命中後返回對應的 `RowID`。 

Physical Resource Lifecycle (物理資源生命週期)

Handle Recycling (控點回收): _platform_close ensures that all 8 index handles in the _runtime_res pool are properly closed, preventing system resource exhaustion during frequent database cycling.  
(_platform_close 確保 _runtime_res 池中的 8 組索引控點完全關閉，防止在頻繁開關資料庫時耗盡系統資源。)
=======
# ezdbengine
ez_dbengine is an ultra-lightweight, high-performance local database engine written in pure C/C++. It is designed for extreme I/O performance and seamless cross-platform FFI,Python (e.g., Flutter/Dart, Python) integration. 
>>>>>>> 28e7e766c60b543d9ced7e875d7d2003f75d1822
