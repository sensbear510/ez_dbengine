# ez_dbengine (EBF 2.0) 🚀

![Language](https://img.shields.io/badge/Language-C%2F%2B%2B-blue.svg)
![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20Linux%20%7C%20Android%20%7C%20macOS-lightgrey.svg)
![Paradigm](https://img.shields.io/badge/Paradigm-Xbase%20%2F%20Clipper-orange.svg)
![Architecture](https://img.shields.io/badge/Arch-64--bit-critical.svg)

**ez_dbengine** 是一個極致輕量、高效能的區域型資料庫操作套件 (Local Database Engine)，使用純 C/C++ 語言打造，專為極致 I/O 效能與跨平台 FFI (如 Flutter/Dart) 整合而設計。

本專案的核心目標，是將早期 **Clipper / FoxPro** 那套直覺、極速的資料庫操作哲學帶入現代應用中。我們保留了開發者最熟悉的 Xbase 游標導航語義，同時在底層替換了現代化的自定義索引結構與高併發 I/O 模型，徹底解決了傳統桌面資料庫的歷史痛點。

---

## 💡 核心設計理念 (Core Philosophy)

### 1. 復刻 Clipper / FoxPro 操作語義
不再需要繁瑣的 SQL 語句組裝與 ORM 映射。`ez_dbengine` 提供原生、直覺的游標操作指令（如 `SKIP`, `GOTO`, `SEEK`, `EOF`）。這讓資料處理邏輯更加緊湊，特別適合需要對本地端大量數據進行逐筆掃描、即時計算的商務邏輯場景。

### 2. 終結「索引斷鍊」的歷史痛點
早期的 Clipper/FoxPro 開發者最痛苦的莫過於頻繁的「索引損壞」與無止盡的 `REINDEX`。
本引擎採用了**自定義的強健索引資料結構**與**120B 物理指紋驗證機制**，確保資料紀錄與索引標籤之間的絕對綁定。即使在異常斷電或頻繁寫入的情況下，也能維持索引的穩定性，大幅降低維護成本。

### 3. 作業系統級高併發 I/O 模型
傳統的區域資料庫受限於單執行緒的同步 I/O，遇到大數據量時容易卡頓。`ez_dbengine` 在底層深度整合了現代作業系統的非同步噴射 I/O 技術，並針對不同核心提供自適應的降級機制：
* **Windows**: 支援 `IoRing` (Win 11) / `IOCP` / `ReadFileEx`
* **Linux / Android**: 支援前瞻的 `io_uring`，並向下相容穩如泰山的 `epoll` 與 `AIO` 事件驅動機制。
* **macOS / iOS**: 支援 `kqueue` / `POSIX aio`

透過底層 64 Slots 的環形緩衝 (Ring Buffer) 與 Lock-free 原子輪詢叫號機制，實現無阻塞的資料吞吐，讓本地資料處理速度（特別是在行動裝置的快閃記憶體上）達到硬體極限。

---

## ✨ 底層技術特性 (Technical Features)

* **🧱 絕對物理對齊 (空間換取效率)**：捨棄動態長度帶來的效能損耗，全表採用 `0x20` (Space) 實體填充