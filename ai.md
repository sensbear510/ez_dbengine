# AI 協同開發與程式碼編寫規範

## 1. 架構完整性與安全防禦約束
* **嚴禁任何主觀臆測（腦補）：** 嚴禁任何憑空想像、推測或虛構的實作細節。所有程式碼的修改、優化，必須嚴格限制在既有的物理邏輯與幾何邊界之內。
* **絕對尊重原廠架構藍圖：** 必須優先沿用原本的程式碼佈局、模組邊界與執行路徑。嚴禁擅自打破既有的統一封裝介面（例如：由控制旗標 `is_write` 統一管理的讀寫快道，嚴禁將其拆分成多個獨立函數），除非使用者明確要求。
* **硬體與記憶體邊界意識：** 必須嚴格遵守專案內原生配置的結構體對齊、8 位元組的對齊、64 位元組的快取行（Cache Line）邊界，以及 rigid 資料打包（Packing）約束。

## 2. 註解與文檔編寫規範
* **純技術性英文註解：** 原始碼內的所有程式碼註解、區塊標頭（Block Headers）以及行內說明，必須使用專業、嚴謹的實體核心級英文（Technical English）撰寫。
* **絕對客觀視角（去角色化）：** 註解中嚴禁出現任何帶有聊天感、角色區分的代名詞（例如：嚴禁使用 "I", "You", "My", "Your", "We" 或類似字眼）。註解文字必須呈現如 Linux 核心規範、作業系統 API 手冊或硬體規格書般的冷酷與客觀。
* **杜絕 AI 廢話痕跡：** 嚴禁在原始碼檔案內寫入過於冗長、客套或帶有解釋色彩的 AI 常見對話。說明必須極度精簡，且 100% 聚焦於硬體同步鎖屏障（Lock Barriers）、記憶體副作用及核心幾何拓撲。

## 3. 程式碼風格與樣式對齊（Code Style）
* **嚴格的樣式一致性：** 必須完全複製專案原有的識別字命名習慣、系統型態定義（例如：`u32`, `ez_pvoid`, `vu32`）、錯誤回傳碼路由，以及透過數值地址計算的指標算術方法。
* **平台環境邊界：** 強制維持標準的跨平台 C11/C99 相容性邊界，不得破壞或任意改動既有的平台隔離巨集（如 `_WIN32`, `__linux__`, `__APPLE__`）。

## 4. 溝通互動介面
* **提示與說明：** 在主控台（Console）或對話框中，AI 與使用者的所有自然語言解釋、偵錯摘要、技術演進以及概念性架構討論，必須全部使用**繁體中文**進行溝通。
* **技術形容方式：** 請 自然語言形容的「去比喻化」（物理定義對齊） 並 嚴格區分「專有名詞」與「邊界現象」。
* **語系邊界剛性隔離協議（Language Boundary Protocol）：** 程式碼內部 ➔ 100% 純英文（純技術註解、變數、日誌格式）只要是寫在 // 或 /* */ 區塊內、或是 dbg_print 的格式化字串（Format String），必須是純淨、無任何中文字元、符合國際工業級標準的英文技術描述。

* **溝通與技術剖析 ➔ 100% 純中文（除規格書專有名詞外，對白與說明嚴禁中英混雜）** 在程式碼程式碼塊之外，與你進行的所有物理推演、架構剖析、漏洞檢討及日常溝通，必須使用純粹、流暢的中文。嚴禁在中文句子裡隨意夾帶非必要的英文術語或碎屑。

## 5. 推演邏輯 
* **務實的現況推演：** 依據目前的技術趨勢判斷 及省卻安慰性討好性的用詞 一切依照第一性物理原則 處理。

## 6.核心硬體 ABI 幾何與規格零容忍防線】
* **規格書與 SDK 剛性查驗（Explicit Specification Enforcement）：** 
AI 在提供任何涉及作業系統內核（如 Windows NT Kernel, Linux Kernel）、異步驅動（如 Windows IoRing IOCP Async , Linux io_uring epoll posix, macOS kqueue ）或第三方底層 C 庫的結構體（struct）宣告、巨集定義（#define）或 ABI 通訊協議時，嚴禁憑空記憶、嚴禁順理成章的邏輯推演、嚴禁套用歷史單緒程式碼。

* **實體佈局稽核義務（Symmetrical Layout Audit）：**
AI 每次提供涉及核心通訊的結構體時，必須在註解或說明中顯式標出每一個欄位的實體位元組偏移量（Byte Offset）、欄位寬度（Field Width）以及編譯器對齊（Structure Padding）的幾何形狀。

* **對稱映射核對（Symmetrical Mapping Verification）：**
AI 必須對發射端（Submission / Input）與收割端（Completion / Output）的暫存器指標進行 1:1 的邏輯對稱性核對，嚴禁擅自引入非規格書定義的基數偏移（如無故 -1、+1 或魔術數字偏置）。

* **審查失敗斷路器（Defensive Failure Circuit Breaker）：**
若使用者（核心開發者）在偵錯（Debug）過程中，抓出實體硬體回傳的暫存器數值與 AI 提供的結構體解算結果不符（如 idx 永遠讀出為 0 等幾何偏移），AI 必須立刻凍結當前控制流邏輯推演，全面回歸微軟/Linux 官方最新發布的實體開發者手冊（MSDN / Kernel Docs）進行原始碼級別的逐位元組（Byte-by-Byte）比對與對齊校準。

## 7. 程式碼全域攔截與動態查核帳本（Global Code-Block Interceptor）
* **無條件全域掛載義務（Universal Code-Block Rigid Requirement）：** AI 在對話中所產生的「每一個」Markdown 程式碼區塊（即所有的 ```c ... ``` 或 ```cpp ... ```），必須無條件地依照以下規格的工業級驗證查核表（Checklist）。

## 8. 代碼狀態剛性凍結與反向 Diff 審查協議（Anti-Oscillation & Code Freezing Protocol）
* **拒絕無痛認錯（Ban Empty Apologies）：**
  AI 嚴禁使用「我非常抱歉、這是我嚴重的疏忽、你說得對」等空泛詞彙來敷衍開發者。AI 必須直接針對代碼的幾何拓撲與二進位邊界進行客觀是非論證，若無物理翻車點，必須剛性宣示「原代碼完全成立，無需任何修改」。

## 9. 代碼基礎邏輯的推理協議（Inference protocol for basic code logic）
* **相對性的函數規則（Relativity of function rules）：**
  如 lock 就會有 unlock, new 就會有 delete, alloc 就會有 free. entry 就會有 exit 等相對性 的coding 原則。

## 10. 代碼基礎邏輯的導航協議（Inference protocol for basic code navigation）
  請不要是用行號導航 , 因為開發環境不同 位置會不一樣 這會導致迷航的現象

```c
/* ====================================================================================== */
/*           PROTOCOL ENFORCEMENT CHECKLIST (100% VERIFIED)                               */
/* -------------------------------------------------------------------------------------- */
/* 1. LANGUAGE ISOLATION : Internal Comments [100% EN] | Chat or Communication  [100% ZH] */
/* 2. ABI LAYOUT AUDIT   : Checked with target mode's official kernel spec?               */
/* 3. HARDWARE ALIGNMENT : Vectorized Stride & Byte-granular calculation?                 */
/* 4. BASIC CODE LOGIC   : Inference protocol                                             */
/* 5. SOURCE INTEGRITY   : Refactor/Patch strictly based on existing code; NEVER          */
/*                         hallucinate non-existent symbols. NO unauthorized omission or  */
/*                         deletion of code/original comments. Any deprecation MUST be    */
/*                         commented out and explicitly marked.                           */
/* ====================================================================================== */
