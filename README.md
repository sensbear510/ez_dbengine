
# ez_engine 0.9 🚀

![Language](https://img.shields.io/badge/Language-C%2F%2B%2B-blue.svg)
![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20Linux%20%7C%20Android%20%7C%20macOS-lightgrey.svg)
![Architecture](https://img.shields.io/badge/Arch-64--bit-critical.svg)


**ez_engine** **ez_engine** 是一個輕量、高效能的區域型資料庫操作套件 (Local Database Engine)，使用 C/C++ 語言打造，專為極致 I/O 效能與跨平台 FFI,Python  (如 Flutter/Dart,Python...) 整合 對於 Edge 端的 AI 資料處理 而設計。

本專案的核心目標，是採用直覺、方便的資料庫操作哲學帶入現代 AI 應用中。我們保留了資料處理常用的邏輯語義，同時在底層替換了現代化的自定義索引結構與高併發 I/O 與多工多執行緒模型，徹底解決了傳統桌面資料庫的歷史痛點。

---

📄 License / 授權聲明
Copyright (C) 2026 CHI HSIUNG YANG(楊啟雄). Licensed under the MIT License.  
本專案採用 MIT 授權條款。您可以自由地使用、修改及商業化，唯須保留原作者之版權聲明。

---

## 💡 核心設計理念

### 1. 直覺快速的資料操作語義
不再需要繁瑣的 SQL 語句組裝與 ORM 映射。ez_engine 提供原生、直覺的游標操作指令。這讓資料處理邏輯更加緊湊，特別適合需要對本地端大量數據進行逐筆掃描、即時計算的商務邏輯場景。

### 2. 終結「索引斷鍊」的歷史痛點
資料的處理最痛苦的是肥大的處理模型 很簡單的一個應用 都必需要背上很重且用不到的過度封裝功能 。本引擎採用了**自定義的強健索引資料結構**與**物理指紋驗證機制**，確保資料紀錄與索引標籤之間的絕對綁定。即使在異常斷電或頻繁寫入的情況下，也能維持索引的穩定性，大幅降低維護成本。呼叫 ez_dbuse 時，引擎會根據標頭定義自動掃描並掛載最多 8 組 .edx 檔案，徹底實現索引管理自動化。 

數據一致性物理鎖: ez_dbappend 嚴格校驗索引控點，若定義的索引檔缺失，將強制拒絕寫入，從根源確保數據與索引的絕對同步。

### 3.自適應非同步 I/O 實裝 作業系統級高併發 I/O 模型
傳統的區域資料庫受限於單執行緒的同步 I/O。`ez_engine` 在底層深度整合了現代作業系統的非同步噴射 I/O 技術，並針對不同核心提供自適應的降級機制：
* **Windows**: 支援 `IoRing` (Win 11) / `IOCP` / `ReadFileEx`
* **Linux / Android**: 支援 cutting-edge `io_uring`, 並向下相容 高併發的 `epoll` 與 標準的 `AIO` 事件驅動機制.
* **macOS / iOS**: 支援  `kqueue` / `POSIX aio`

透過底層 64 Slots 的環形緩衝 (Ring Buffer) 與 Lock-free 原子輪詢叫號機制，實現無阻塞的資料吞吐，讓本地資料處理速度（特別是在行動裝置的快閃記憶體上）達到硬體極限。

本系統將支援多工多緒的 操作 並新增了一些符合這些新增特性的函數功能 

---
## 🏗️ 系統架構圖

![ez_engine 0.9 系統架構圖](./docs/ebf_architecture05.png)

> **Figure 1**: ez_engine 物理儲存與非同步 I/O 引擎架構。展示了從前端 FFI (Flutter/Python) 到核心 16 個 WorkArea Slots，再透過 64-Slot Ring Buffer 噴射至各平台原生 I/O (io_uring/kqueue/IORing/IOCP/epoll/POSIX ) 的完整流程。

## ✨ 底層技術特性

* **🧱 絕對物理對齊 (空間換取效率)**
  採用動態對齊長度推進IO效能，全表採用 `0x20` (Space) 實體填充，避免檔案系統空洞，所有紀錄根據結構大小，精確鎖定於 4K 因數邊界 (128B ~ 4096B)或4K倍數，實現極致的快閃記憶體分頁對齊。

* **🛡️ 物理指紋防禦 (FNV-1a)**
  每筆紀錄自帶 64-bit Hash 驗證。防禦範圍涵蓋 `_row_id`、`_timestamp` 與 `用戶數據區`，任何硬碟層級的靜默損壞皆無所遁形。

* **🔄 動態結構演進**

##  核心級別效能優化 (L1 快取與 CPU 對齊)

* 64 位元快取行對齊 (Cache Line Alignment)：所有核心數據結構均強制對齊至 64 位元邊界，確保紀錄完美鎖定在單一 L1 快取行中，極大化預取效率。

* 物理區塊分頁定位：採用 8KB 分頁對齊 與 4K 物理塊 鎖定，避免數據搬運過程中的記憶體碎片化，減少 CPU 等待週期。

* 硬體友善數據填充：使用 0x20 (Space) 進行實體填充，確保搜尋與讀取操作始終落在可預測的記憶體偏移量上。

### 📂 目錄結構

```text
.
├── source/           # 核心引擎 (.c, .h)
├── test/             # 壓力測試與測試數據 (.ebf, .edx)
├── include/          # 公開標頭檔 (選用)
├── build_win/        # Windows 建構輸出
├── build_linux/      # Linux 建構輸出
├── build_android/    # Android 建構輸出
├── build_macos/      # Macos/iOS 建構輸出
├── ffi/              # Python & Flutter & rust 操作介面 
├── docs/             # 文件/圖檔
└── CMakeLists.txt    # 全域跨平台編譯設定

```


## 📚 核心指令集 

本引擎的 API 設計高度資料操作 語義，並針對 C 語言特性進行了物理層級的優化。以下為核心支援的指令一覽：

### 📂 1. 資料庫與工作區管理 
| 函式 (API)        | 功能對應         | 說明 
| :---              | :---            | :---                               
| `ez_dbcreate`     | `CREATE`        | 建立全新 ebs 資料庫與 4K 物理標頭。
| `ez_dbuse`        | `USE`           | 開啟資料庫，自動掛載 8 組影子索引，具備斷電自動修復機制。
| `ez_dbclose_all`  | `CLOSE ALL`     | 安全關閉所有工作區，同步釋放所有索引 Handle 防止洩漏。
| `ez_dbselect`     | `SELECT`        | 切換當前的工作區 (支援 0~15 共 16 個獨立 WorkArea)。 
| `ez_dbsetorder`   | `SET ORDER TO`  | 切換當前使用的索引標籤 (支援 8 組內嵌 Tag)。 

### 🧭 2. 游標導航 
完全無縫接軌逐筆掃描哲學，結合 16 Physical WorkArea Slots 快取，導航幾乎是零延遲。

| 函式 (API)        | 功能對應          | 說明 
| :---              | :---             | :--- 
| `ez_dbgotop`      | `GO TOP`         | 游標移至首筆
| `ez_dbgobottom`   | `GO BOTTOM`      | 游標移至末筆
| `ez_dbskip`       | `SKIP n`         | 游標相對移動 n 筆 (支援正負數)。 
| `ez_dbgoto`       | `GOTO n`         | 游標絕對定位至指定實體紀錄編號 (RecNo)。 
| `ez_db_eof`       | `EOF()`          | 判斷是否已達檔案尾端
| `ez_db_bof`       | `BOF()`          | 判斷是否已達檔案開頭。 
| `ez_db_recno`     | `RECNO()`        | 取得當前紀錄編號
| `ez_db_lastrec`   | `LASTREC()`      | 取得當前總筆數。 

### 📝 3. 資料操作與查詢 
所有的寫入與讀取皆受 **物理指紋** 保護，確保資料的絕對純淨。

| 函式 (API)            | 功能對應          | 說明 
| :---                  | :---             | :--- 
| `ez_dbseek`           | `SEEK`           | O(log N) 極速二分搜尋，自動利用當前設定的索引樹。 
| `ez_dbseek_by_tag`    | `SEEK`           | O(log N) 極速二分搜尋，直接指定 NDX TagName 不需要 SELECT 。 
| `ez_dbseek_by_tag_id` | `SEEK`           | O(log N) 極速二分搜尋，直接指定 NDX TagId 不需要 SELECT。 
| `ez_dbappend`         | `APPEND BLANK`   | 尾部新增紀錄，含索引缺失禁寫保護與自動 Hash 封裝。 [
| `ez_dbreplace`        | `REPLACE`        | 更新指定欄位內容，並觸發 指紋重鑄。 
| `ez_dbrowreplace`     | `REPLACE`        | 更新整筆內容，並觸發 指紋重鑄。
| `ez_get_record`       | `Scatter Memvar` | 讀取當前紀錄的純淨 用戶數據，自帶 Hash 攔截防禦。 
| `ez_dbdelete`         | `DELETE`         | 邏輯刪除 (標記 `_row_id` 最高位元)。 
| `ez_dbget_batch_alloc`| (現代擴充)        | 向量化批量交割，一次性提取大量匹配資料 (支援 1% 物理抽樣校驗)。 

### 🏗️ 4. 結構演進與維護 
| 函式 (API)            | 功能對應           | 說明
| :---                  | :---              | :--- 
| `ez_dbalter`          | `MODIFY STRUCTURE`| 動態修改欄位結構。自動判定輕量改名或啟動重量級重組。 
| `ez_dbpack`           | `PACK`            | 物理清除被邏輯刪除的紀錄，並重新壓實檔案。 
| `ez_db_reconstruct`   | (引擎底層)         | 處理資料搬家、Offset 重新映射與 索引同步重生 的核心重組器。
| `ez_dbcommit`         | `COMMIT`          | 將 WorkArea 中髒掉的 4K Header 強制噴射同步至硬碟 (fsync)。 

### 🗂️ 5. 索引建立與管理 
解決傳統索引易損壞的痛點。本引擎採用與 物理指紋深度綁定的 `.edx` 結構，確保資料庫 (`.ebf`) 與索引檔 (`.edx`) 之間的絕對一致性。


**【.edx 實體節點規格】**
每個索引節點 (Node) 長度固定為 `Key_Length + 8 Bytes`：

* `Key`：實體萃取出的欄位值 (例如 10B 的字串)。
* `RowID` (8B)：對應 `.ebf` 中的 `_row_id`，確保 100% 精確定位。

| 函式 (API)            | 功能對應           | 說明 
| :---                  | :---              | :--- 
| `ez_dbcreate_index`   | `INDEX ON`        | **【造樹】** 掃描 `.ebs` 實體資料，萃取 `[Key + RowID]` 於記憶體中排序後，連續寫入 `.pma` 檔。完成後，將該 `.pma` 的實體起點 (`root_ptr`) 與筆數 (`node_count`) 寫回 `.ebs` 的 4K 標頭 (`inline_tags`) 陣列
| `ez_dbsetorder`       | `SET ORDER TO`    | **【掛載】** 讀取 `.ebs` 標頭的 `inline_tags[n]`，將對應的 `.pma` 控制項 (Handle)、`root_ptr` 與 `key_len` 載入當前 `WorkArea` 記憶體中，準備進行檢索。 
| `ez_dbreindex`        | `REINDEX`         | **【自癒】** 讀取 `.ebs` 標頭中記錄的所有索引定義，無視現有的 `.pma` 檔案，強制重新掃描 `.ebs` 128B 磚塊，並由上而下覆寫重建所有 `.pma` 檔案，達成物理級的斷鍊修復。
| `ez_dbseek`           | `SEEK`            | **【尋址】** 依賴當前 WorkArea 中掛載的 `.pma` 資訊，使用 `io_safe_read` 直接在 `.pma` 檔案上進行 O(log N) 的實體二分搜尋 (Binary Search)，命中後返回對應的 `RowID`。 

物理資源生命週期

(_platform_close 確保 _runtime_res 池中的 8 組索引控點完全關閉，防止在頻繁開關資料庫時耗盡系統資源。)

### 🚀 現代化操作建議 (Modern Best Practices)

為了發揮 `ez_dbengine` 的 Jet Mode 物理噴射效能，建議開發者轉向「原子化、整筆處理」的現代 API 設計：

| 操作場景 | 傳統 (Legacy) | EZENGINE 0.9 推薦 (High Performance) | 效能與安全優勢 |
| :--- | :--- | :--- | :--- |
| **新增資料** | APPEND BLANK + REPLACE | **ez_dbappend(data_ptr)** | 原子性寫入，避免中間態髒數據。 |
| **索引搜尋** | SET ORDER TO + SEEK | **ez_dbseek_by_tag_id(id, key)** | 無狀態尋址，適合多執行緒。 |
| **更新資料** | 逐一欄位 REPLACE | **ez_dbrowreplace(data_ptr)** | 指紋重鑄，實現 4K 區塊高速更新。 |
| **快速查詢** | SELECT + SEEK | **ez_dbseek_by_tag(name, key)** | 解耦操作，降低程式碼耦合度。 |

## 💡 為什麼要這樣設計？
這套 API 的演進是為了對應現代作業系統的核心技術：
減少系統調用 (Syscall)：ez_dbappend 直接將完整數據包送入 _io_internal_submit，避免了多次小筆寫入導致的內核上下文切換。  
物理指紋保護：整筆處理確保了 SHA-256 握手與 FNV-1a 雜湊能涵蓋完整的數據生命週期。 
數據一致性物理鎖：ez_dbappend 最終校驗索引控點，若索引缺失將強制拒絕寫入，從根源確保數據與索引絕對同步。  
零拷貝友善：現代推薦 API 完美對接 IORing 與 io_uring 的 Buffer 註冊機制，實現數據從記憶體到硬碟的「瞬殺」體驗。


## 須知公告 : 

**【Windows 11 IoRing 效能與完整性處理說明】**

* 雖然 Windows 11 引入了 IoRing API（模式 0 / 噴射模式）來對標 Linux 的 io_uring，但本引擎實作了嚴格的物理完整性握手機制，而非盲目信任作業系統的可用性標記。
* 核心問題：
*   「假」噴射模式部分 Windows 11 環境雖然回報 IoRing 可用，但缺乏對「核心端緩衝區註冊」（Kernel-side Buffer Registration）的有效支援。
*   這會導致「假噴射模式」，其 I/O 效能因內部的記憶體複製開銷，反而比傳統的 IOCP 還要差。
* 我們的實作策略：
*   能力鑑定：在 ez_io_init 階段，引擎會動態載入 BuildIoRingRegisterBuffers 指標。
* 零拷貝驗證 (Zero-Copy Validation)：
*   在建立 IoRing 後立即嘗試物理緩衝區註冊。若作業系統無法註冊緩衝區，引擎會將該環境鑑定為高速 I/O 的「不可靠環境」。
* 自動熔斷退路：
*   一旦驗證失敗，引擎會自動關閉 IoRing 句柄，並誠實地退回 模式 1 (IOCP/Overlapped) 運行。
* 指令排序鎖定：
*   我們加入 MemoryBarrier() 確保原子狀態更新（EZ_IO_PENDING）在任何系統 I/O 呼叫前已完成多核同步，防止 DBU 在高併發掃描時產生 Seek 錯位。
*   這確保了引擎始終以硬體實質支援的最高「真實」速度運行。
* 所謂的 IORing 其實就是以前常用的 DMA 不透過 CPU 搬運的模式 所以叫做Zero Copy 是MS 對標 linux 的 io_uring 做出來的, 但是有安全性的 issue 這點是必需要說明的。

### 各平台的 Build 方法

| 平台    | 建構方法  |
| ---     | --- |
| Windows | 直接在 Project Root 下 cmake --build build_win --config Debug (Debug/Release) |
| Linux   | 進入 Linux 環境後 再 Project Root 下 cd build_linux -> cmake .. -> make -j$(nproc) |
| Android | 直接在 Project Root 下 cd build_android_arm64 -> cmake .. (請參照下面 因為我的 NDK 已經設定好了) |
|         | cmake .. \ |
|         | -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK/build/cmake/android.toolchain.cmake \ |
|         |  -DANDROID_ABI=arm64-v8a \ |
|         |  -DANDROID_PLATFORM=android-26|
| MacOS   | 直接在 Project Root cd build_apple -> cmake .. |

* 自動 Build 的bat檔 build_windows_android.bat 和 build_linux.sh 幫助自動建立的作業
