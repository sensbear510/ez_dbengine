#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* --- [1] 平台 Header 與型別定義 (遵守您的規範) --- */
#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #include <windows.h>
    #define __sync_fetch_and_add(ptr, val) InterlockedExchangeAdd((long volatile*)(ptr), (long)(val))
    #define EZ_ATOMIC_ADD(ptr, val)  InterlockedExchangeAdd((long volatile*)(ptr), (long)(val))
    #define EZ_ATOMIC_SUB(ptr, val)  InterlockedExchangeAdd((long volatile*)(ptr), -(long)(val))
    #define EZ_ATOMIC_GET(ptr)       InterlockedCompareExchange((long volatile*)(ptr), 0, 0)
    #define EZ_ATOMIC_SET(ptr, val)  InterlockedExchange((long volatile*)(ptr), (long)(val))
#else
    /* 🌟 必須放在所有 include 之前，開啟 Linux 噴射模式與 POSIX 宣告 */
    #ifndef _GNU_SOURCE
        #define _GNU_SOURCE
    #endif
    #include <string.h>    /* strtok_r 與 strdup 的家 */
    #include <pthread.h>
    #include <fcntl.h>
    #include <sys/types.h>  /* 補上型別定義 */
    #include <sys/stat.h>
    #include <unistd.h>
    #include <stdarg.h>     /* 必須包含這個，Linux 才能識別 va_start, va_arg, va_end */

    /* Linux / Android / GCC 映射  */
    #define INVALID_HANDLE_VALUE ((ez_pvoid)-1)
    #define ssize_t long     /* 修正 ssize_t 匹配問題 [cite: 39] */
    #define EZ_ATOMIC_ADD(ptr, val)  __sync_fetch_and_add(ptr, val)
    #define EZ_ATOMIC_SUB(ptr, val)  __sync_fetch_and_sub(ptr, val)
    #define EZ_ATOMIC_GET(ptr)       __sync_val_compare_and_swap(ptr, 0, 0)
    #define EZ_ATOMIC_SET(ptr, val)  __sync_lock_test_and_set(ptr, val)
    #define strtok_s(buf, delim, context) strtok_r(buf, delim, context)
    #define _strdup(s) strdup(s)    
#endif

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4200) // 暫時關閉零長度陣列警告
#endif

#ifndef EZ_NULL
    #ifdef __cplusplus
        #define EZ_NULL 0
    #else
        #define EZ_NULL ((void *)0)
    #endif
#endif

typedef uint8_t   u8;    typedef int8_t    s8;
typedef uint16_t  u16;   typedef int16_t   s16;
typedef uint32_t  u32;   typedef int32_t   s32;
typedef uint64_t  u64;   typedef int64_t   s64;
typedef float     f32;   typedef double    f64;
typedef bool      ez_bool;
typedef volatile u32 vu32;
typedef vu32* pvu32;

typedef char           ez_char;    
typedef unsigned char  ez_u8;      
typedef char           ez_utf8;    
typedef void* ez_pvoid;         
typedef const void* ez_pcvoid;  
typedef void           ez_void;
typedef char* ez_pchar;
typedef const char* ez_pcstr; 

typedef u8* ez_pstr;    

#define ez_true  1
#define ez_false 0

/* --- [ez_def.h] 跨平台靜態斷言 - 物理避雷針版 --- */
#ifdef ez_static_assert
    #undef ez_static_assert
#endif

#if defined(_MSC_VER)
    /* Windows MSVC 環境保持原生支援 */
    #define ez_static_assert(expr, msg) static_assert(expr, msg)
#else
    /* 🌟 Ubuntu / GCC / Android / Embedded 萬用正直寫法 */
    /* 原理：如果 expr 為假，陣列長度為 -1，編譯器會報錯且不佔用記憶體 */
    #define ez_static_assert(expr, msg) \
        typedef char ez_p_assert_##__LINE__[(expr) ? 1 : -1]
#endif

/* --- [ez_def.h] 跨平台編譯器屬性對位 --- */
#if defined(_MSC_VER)
    /* Windows / MSVC 方案 */
    #define EZ_UNUSED          /* MSVC 習慣在函式內使用 (void)var */
    #define EZ_ATTR_UNUSED     /* MSVC 較少使用標籤，通常用警告屏蔽 */
#elif defined(__GNUC__) || defined(__clang__)
    /* Linux / Ubuntu / GCC 方案 */
    #define EZ_UNUSED          __attribute__((unused))
    #define EZ_ATTR_UNUSED     __attribute__((unused))
#else
    #define EZ_UNUSED
    #define EZ_ATTR_UNUSED
#endif

/* --- [2] 跨平台結構體對齊 (Packing) --- */
/* 確保編譯器不會在結構體成員間私自安插 Padding  */
#if defined(_MSC_VER)
    #define EZ_PACKED_START __pragma(pack(push, 1))
    #define EZ_PACKED_END   __pragma(pack(pop))
    #define EZ_ATTR_PACKED  /* MSVC 不需要這個 */    
#else
    #define EZ_PACKED_START
    #define EZ_PACKED_END   
    #define EZ_ATTR_PACKED  __attribute__((packed))    
#endif

typedef uintptr_t ez_addr;  /* 物理位址數值化，繞過指標對齊警告 */

/* --- [ez_def.h] 物理提貨門神：解決跨平台對齊警告 --- */
#if defined(_MSC_VER)
    /* Windows MSVC 較寬鬆，直接轉型即可 */
    #define EZ_GET_H_POOL(wa) ((ez_pvoid*)(wa)->_runtime_res)
#else    
    /* 🌟 Linux GCC 正直修正：先將結構體指標轉為 ez_addr，再偏移出成員位址 */
    /* 這樣編譯器會視其為純粹的記憶體計算，不會觸發 packed-member 警告 */
    #define EZ_GET_H_POOL(wa) \
        ((ez_pvoid*)((ez_addr)(wa) + offsetof(EZ_WORKAREA, _runtime_res)))    
#endif

/* --- [驗證] Handle 物理准入開關 --- */
/* * 邏輯：傳入要檢查的 h (u64) 與當前 wa。
 * 只有當外部傳入的指紋與 wa 內部 FDT 即時算的指紋完全吻合時，才准許動磁碟。
 */
#define EZ_VALID_FDT_HANDLE(check_h, wa) \
    ((ez_bool)((check_h) != EZ_INVALID_HASH && \
               (check_h) == _ez_internal_compute_fdt_hash(wa)))

// 2. 轉型函式指標類型 (解決 EZ_CAST_FUNC 未定義)
typedef void (*EZ_CAST_FUNC)(char* dest, const void* val, unsigned int len, unsigned int dec);
// 一個 FIELD_NODE = 32 byte
EZ_PACKED_START
typedef struct EZ_ATTR_PACKED {
    ez_u8   name[16];   // 16B: 欄位名稱 (UTF-8) 
    u8      type;       // 1B: 'C','N','D','L','I','M','B'
    u8      len;        // 1B: 物理長度 
    u8      dec;        // 1B: 小數位 
    u8      storage;    // 1B: 0:Inline, 1:Remote 
    u32     offset;     // 4B: 在 104B 數據區中的起點 
    u8      padding[8]; // 8B: 物理補丁，確保單個 Node 為 32B 
} EZ_FIELD_NODE;
EZ_PACKED_END

#define EZ_FIELD_NODE_SIZE 32
/* 物理保險：如果 sizeof 跟我不一樣，編譯直接失敗 */
ez_static_assert(sizeof(EZ_FIELD_NODE) == EZ_FIELD_NODE_SIZE, "NODE_SIZE_MUST_BE_32");

/* --- [3] 索引標籤資訊 (64B) --- */
#pragma pack(push, 1)
typedef struct {
    /* --- [00-63] 擴張後的索引名稱 (64 Bytes) --- */
    ez_char tag_name[64];      // 🌟 空間倍增，減少無意義 Padding

    /* --- [64-79] 原始核心元數據 (16 Bytes) --- */
    u32     key_len;           // 複合鍵總長
    u32     key_type;          // 索引類型
    u64     root_ptr;          // 索引起點

    /* --- [80-95] 導航與控點 (16 Bytes) --- */
    u64     node_count;        // 節點總數
    u32     is_descending;     // 排序方向
    u32     h_slot;            // 🚀 重要：控制項派發槽位

    /* --- [96-127] 複合鍵物理坑位 (32 Bytes) --- */
    u16     field_offsets[8];  // 8 組欄位偏移量
    u8      field_lens[8];     // 8 組欄位長度
    u8      field_count;       // 實際欄位數
    u8      _final_pad[7];     // 🌟 最後的物理修整，達成 128B
} EZ_TAG_INFO;
#pragma pack(pop)

/* 物理保險：這行沒過，代表 Page 1 標頭會崩塌 */
ez_static_assert(sizeof(EZ_TAG_INFO) == 128, "TAG_INFO_MUST_BE_128_BYTES");


/* --- 標頭物理空間分配審計 --- */
#define EZ_PAGE_SIZE            4096
#define EZ_MAX_RECORD_SIZE      EZ_PAGE_SIZE
#define EZ_META_SIZE            24      // 隱藏頭固定為 24 Bytes (_hash + _row + _link)
#define EZ_MIN_RECORD_SIZE      128     // 系統支援的最小實體 Size

#define EZ_HEADER_BASE_SIZE     40   // magic(4)+rec(4)+total(8)+ptr(8)+hash(4)+count(4)+flags(4)+pad(4)
#define EZ_TAG_POOL_SIZE        1024  // 8 * 128
#define EZ_MAX_FDT_NODES        94   // 為了保證 8192 對齊，縮減一組 FDT 空間 // 3008 / 32 = 94 
#define EZ_FDT_NODE_SIZE        32 
#define EZ_FDT_POOL_SIZE        (EZ_MAX_FDT_NODES * EZ_FDT_NODE_SIZE) // 94 X 32 = 3008
#define EZ_HASH_KEY_SIZE        8                                    // _hash_key 佔用的位元組
#define EZ_MAX_TAGS             8
// 物理動態MACRO (邏輯運算 - 供函式內部使用)
#define EZ_RECORD_SIZE_BY(wa)      ((wa)->rec_size)
#define EZ_FINGERPRINT_SIZE_BY(wa) ((wa)->rec_size - 8)
#define EZ_RECORD_OFFSET(wa, n)    ((u64)(wa)->data_start_ptr + (((u64)(n) - 1) * (u64)(wa)->rec_size))
// 🌟 動態數據區長度：可用空間 = 總跨距 - 24B 隱藏頭
#define EZ_DATA_SIZE_BY(wa)  (EZ_RECORD_SIZE_BY(wa) - EZ_META_SIZE)


/* 剩餘 Padding 計算：4096 - 40 - 1024 - 3008 = 24 */
#define EZ_HEADER_FINAL_PAD   (EZ_PAGE_SIZE - EZ_HEADER_BASE_SIZE - EZ_TAG_POOL_SIZE - EZ_FDT_POOL_SIZE)

/* --- [4] EBF 2.0 緩衝標頭 (4096B Metadata Cache)  --- */
/* * [物理校準] Page 0 絕對對齊 (4096 Bytes)
 * 1. 基礎 Meta (Base):    40 Bytes  (由 EZ_HEADER_BASE_SIZE 定義) 
 * 2. 索引池 (Tags):     1024 Bytes  (8 組 * 128B) 
 * 3. 欄位池 (FDT):      3008 Bytes  (94 組 * 32B) 
 * 4. 尾部填充 (Pad):       24 Bytes  (由 EZ_HEADER_FINAL_PAD 定義) 
 * -----------------------------------------------------------
 * 總計 (Total):         4096 Bytes  (40 + 1024 + 3008 + 24) 
 */
typedef struct {
    u32 magic;             // 0x00464245 
    u32 rec_size;          // 鎖定 128 
    u64 total_records;     // 
    u64 data_start_ptr;    // 固定 4096 
    u32 schema_hash;       // 
    u32 field_count;       // 實體欄位計數器 
    u32 flags;             // 髒標記 
    u32 _reserved_align;   // 補足對齊位元 
    
    EZ_TAG_INFO inline_tags[EZ_MAX_TAGS]; // 內嵌 8  組 Tag (8 X 128B = 1024B) 
    
    /* 正名：將 3008B 的 reserve 轉化為 94 個物理節點 */
    EZ_FIELD_NODE fdt_pool[EZ_MAX_FDT_NODES]; 
    /* 補齊最後的 32 Bytes 確保 Header 是 4096 */
    u8  _header_final_pad[EZ_HEADER_FINAL_PAD];
} EZ_HEADER;

/* 物理保險：這行過了，Page 1 才算真正正直 */
ez_static_assert(sizeof(EZ_HEADER) == 4096, "HEADER_ALIGNMENT_FAILURE_MUST_BE_4096");
/* --- [5] EBF 2.0 數據紀錄 (128B 物理鎖定)  --- */


/* --- [6] 數據脫鉤提貨單 (對齊 64-bit 物理邊界) --- */
typedef struct {
    ez_pvoid data_ptr;     // 物理記憶體起點 (malloc)
    u32      actual_count; // 匹配總筆數
    u32      total_bytes;  // 總位元組數
    u32      reserved;     // 物理對齊預留
} EZ_RESULT_SET;

/* --- [7] 跨平台 I/O 模型 (保留您的原生結構) --- */
#if defined(_WIN32)
    typedef struct {
        HANDLE      hFile;      // Windows 原生控制項
        HANDLE      hIOCP;      // Win10 降級模式
        ez_pvoid    hRing;      // Win11 噴射模式 (使用 ez_pvoid)
        u32         io_mode;    // 0:IOCP, 1:IORing, 3:mmap
        CRITICAL_SECTION cs;    // Windows 同步鎖
    } EZ_IO_CTX;
#else
    typedef struct {
        s32         fd;         // Linux/Apple 原生 fd (對齊 s32)
        ez_pvoid    ring_ptr;   // Linux io_uring (使用 ez_pvoid)
        ez_pvoid    mmap_ptr;   // Mobile mmap 起點
        u64         mmap_sz;    // mmap 大小 (使用 u64 對齊 64-bit)
        u32         io_mode;    // 2:io_uring, 3:mmap
        pthread_mutex_t lock;   // POSIX 同步鎖
    } EZ_IO_CTX;
#endif


/* --- [8] 統一工作區 (WorkArea) --- */

/* [1] 幽靈計數器條目 (12B)  */
EZ_PACKED_START
typedef struct {
    u64 offset;      
    u32 hit_count;   
} EZ_GHOST_SLOT;

/* [2] 訂製 Catch Slot (144B)  */

typedef struct {
    u64 offset;      
    u32 hit_count;   
    u32 reserved;    
    u8  data[128];   
} EZ_CATCH_SLOT;

/* [3] 物理對齊工作區 (精確 1024B)  */
/* --- [8] 統一工作區 (WorkArea) - 物理黑盒子自動對齊版 --- */
EZ_PACKED_START
typedef union EZ_ATTR_PACKED {
    /* [1] 邏輯成員區 (匿名結構：保持原始存取語法) */
    struct EZ_ATTR_PACKED {
        EZ_HEADER header;           // 4096B
        struct EZ_ATTR_PACKED {
            ez_pvoid  hFile;
            ez_pvoid  hIndex;
            u32       io_mode;
            ez_pvoid  hRing;
        } io;                       //
        u64       data_start_ptr; 
        u64       total_recs;     
        u64       current_rec;    
        u32       rec_size;       
        u32       current_order;  
        ez_bool   eof;            
        ez_bool   bof;            
        ez_bool   found;          
        u8        _runtime_res[64]; 
        EZ_GHOST_SLOT ghost_buffer[16]; 
        u32           ghost_ptr;
        u32           _res_align; 
        EZ_CATCH_SLOT catch_pool[20];
    }; 

    /* [2] 物理硬殼區 (自動補齊至 8KB) */
    u8 _raw_padding[8192]; 
} EZ_WORKAREA; 
EZ_PACKED_END


/* 物理保險：這行過了，代表你的 EBF 2.0 藍圖進了保險箱  */
ez_static_assert(sizeof(EZ_WORKAREA) == 8192, "WA_MUST_BE_EXACTLY_8192_BYTES");
ez_static_assert((sizeof(EZ_WORKAREA) % 4096) == 0, "WA_MUST_BE_PAGE_ALIGNED");

EZ_PACKED_START
typedef struct EZ_ATTR_PACKED {
    u64          m_fdthandle;   // 8B: 結構 DNA 指紋
    ez_pvoid     m_pwork;       // 8B: 指向 8KB WorkArea 的實體指標
    u32          m_ref_count;   // 4B: 引用計數 (針對 FFI 多重開啟防護)
    u32          reserved;      // 4B: 物理對齊預留
    u8           padding[8];    // 8B: 填充補丁，確保單個 Slot 為 32 Bytes
} EZ_WORKTABLE;
EZ_PACKED_END

/* 物理保險：確保對照表不會造成 Cache Line 跨越污染 */
ez_static_assert(sizeof(EZ_WORKTABLE) == 32, "WORKTABLE_MUST_BE_32_BYTES");


typedef int32_t EZ_STATUS;

#define EZ_SUCCESS             0

/* --- [A] 檔案與標頭錯誤 --- */
#define EZ_ERR_MAGIC        -100  // 檔案格式不符 (非 EBF/EDX)
#define EZ_ERR_VERIFY       -112  // 16B 隱藏頭 Hash 校驗失敗 
#define EZ_ERR_SCHEMA       -113  // FDT 總長超過 112B 或欄位定義錯誤 
#define EZ_ERR_NOT_FOUND    -104  // 找不到檔案或 SEEK 目標不存在 
#define EZ_ERR_PARAM        -106  // 參數錯誤 欄位資料轉換 
/* --- [B] 物理對齊與記憶體 --- */
#define EZ_ERR_ALIGN        -103  // 非 128B 或 4K 邊界對齊錯誤 
#define EZ_ERR_MALLOC       -107  // 8K WorkArea 或 FDT Catch 記憶體不足 
#define EZ_ERR_INVALID_WA    -101  // 無效的工作區 (未開啟 dbuse) 

/* --- [C] 異步噴射 I/O (io_uring/IoRing) --- */
#define EZ_ERR_IO_INIT      -105  // 異步引擎初始化失敗
#define EZ_ERR_IO_SUBMIT    -102  // 64 Slot 提交請求失敗 
#define EZ_ERR_IO_ERROR     -110  // 磁碟物理讀寫錯誤
#define EZ_ERR_IO_PENDING   -111  // Slot 忙碌中，請稍後檢查 (新增) 

/* --- [12] 數據遷移與自適應報告 (對齊 64-bit)  --- */
typedef struct {
    u32 status;          // 0: 正常, 1: 已自動回滾, 2: 已自動接續 
    u32 error_code;      // 遷移過程中的最後一個錯誤代碼 
    u64 total_recs;      // 應處理總筆數 
    u64 recovered_recs;  // 實際修復/遷移成功的筆數 
    ez_char message[128]; // 給 Flutter UI 的提示訊息 (UTF-8) 
} EZ_MIGRATE_REPORT;

/* 新增錯誤代碼：遷移相關  */
#define EZ_ERR_MIGRATE_FAIL    -114  // 遷移中斷且無法自動修復 
#define EZ_ERR_ROLLBACK        -115  // 偵測到中斷，已自動回滾至舊版 

/* --- [10] 引擎物理指紋常量  --- */
// 使用全 1 (0xFF...) 作為無效標記，這在 FNV-1a 運算中幾乎不會自然產生
#define EZ_INVALID_HASH     0xFFFFFFFFFFFFFFFFULL 

// 預設的空數據指紋 (當 112B 全為 0 時的預算值，可用於快速校驗)
#define EZ_EMPTY_HASH       0xcbf29ce484222325ULL

/* [2] 結構體定義：完全常數化  */
/* --- [5] EBF 2.0 數據紀錄 (128B 物理鎖定 - Link 加強版)  --- */
#pragma pack(push, 1)
typedef struct {
    u64 _hash_key;          // 8B: 物理指紋 
    u64 _row_id;            // 8B: 邏輯 ID 
    u64 _timestamp;         // 🌟 8B: 原為 _link，現在作為寫入時的時間戳記 後來又棄用 因為單靠 row_id 就可以保持唯一性了
    u8 data[];              // 🌟 柔性陣列：純二進位無底洞，長度由 Header 決定 
} EZ_RECORD;
#pragma pack(pop)

/* [3] 物理驗證：確保整道牆沒有縫隙  */
ez_static_assert(sizeof(EZ_RECORD) == EZ_META_SIZE, "META_HEADER_MUST_BE_24_BYTES");
ez_static_assert(offsetof(EZ_RECORD, data) == EZ_META_SIZE, "DATA_PAYLOAD_MUST_START_AT_OFFSET_24");

/* --- [11] 緩衝與分頁常量  --- */
//#define EZ_PAGE_SIZE        4096    // 基礎 4K 分頁 
#define EZ_HEADER_SIZE      EZ_PAGE_SIZE  // EBF 標頭物理長度 (4K) 
#define EZ_DATA_START_PTR   EZ_HEADER_SIZE // 資料區物理起跑線 
#define EZ_BATCH_CACHE      8192    // 向量化提貨緩衝大小 (2個 Page) 

/* 確保 WorkArea 總長與常量掛鉤  */
#define EZ_WORKAREA_SIZE    (EZ_PAGE_SIZE * 2)

// 物理保險：確保 64 位元環境F
ez_static_assert(sizeof(ez_pvoid) == 8, "EZ_ENGINE_REQUIRES_64BIT_ENVIRONMENT");
typedef enum {
    EZ_ERR_TYPE_MISMATCH  = -30,    // 踢回：這不是合法的布林文字
    EZ_ERR_INVALID_DATE   = -31,    // 踢回：日期格式不對    
    /* --- 🧭 游標與導航例外 (Navigation Exceptions) --- */
    EZ_ERR_EOF            = -40, // 已達檔案末端 (End of File)，無法繼續 SKIP 
    EZ_ERR_BOF            = -41, // 已達檔案開頭 (Beginning of File) 
    EZ_ERR_RECNO_OOB      = -42, // 紀錄編號越界 (Record Number Out of Bounds)，GOTO 失敗 

    /* --- 🔍 搜尋與索引例外 (Seek & Index Exceptions) --- */
    EZ_ERR_SEEK_NOT_FOUND = -50, // SEEK 未命中目標 
    EZ_ERR_ORDER_NOT_SET  = -51, // 尚未設定索引順序 (SET ORDER)，無法執行 SEEK 
    EZ_ERR_KEY_MISMATCH   = -52, // 搜尋鍵值長度與索引定義不符 

    /* --- ✍️ 寫入與修改例外 (Write & Modify Exceptions) --- */
    EZ_ERR_READ_ONLY      = -60, // 資料庫以唯讀模式開啟，拒絕 REPLACE/APPEND 
    EZ_ERR_FIELD_NOT_FOUND= -61, // REPLACE 時找不到指定的欄位名稱 
    EZ_ERR_LOCK_FAILED    = -62, // 物理鎖定失敗，該筆紀錄正被其他 WorkArea 修改中 

    /* --- 🔋 系統資源與異常 (System & Resource) --- */
    EZ_ERR_IO_JET_FAIL    = -70, // 非同步噴射 I/O (io_uring/IoRing) 提交失敗 
    EZ_ERR_WORKAREA_FULL  = -71, // 16 組 WorkArea 已全部佔滿 
    /* --- 每筆資料大小大於 4K */
    EZ_ERR_ROW_OVERFLOW   = -80  // 發現每筆料的大小超過 4K 或沒對齊
} EZ_RUNTIME_STATUS;

#define MAX_WORKAREAS    16


// 告訴編譯器：這些變數在別的地方（core.obj），請去那裡找
extern EZ_WORKAREA g_workareas[MAX_WORKAREAS]; 
extern u32 g_current_area;
extern u64 _ez_internal_compute_fdt_hash(EZ_WORKAREA* wa);


// --- 🎯 這裡就是你想要的全系統門神 Macro ---
#define CUR_WA  (&g_workareas[g_current_area])

// 🛡️ 門神進化：TAKE_GATE_LOCK
// 不再只是看 Index，而是每一次操作都要現場計算 FDT Hash 與傳入的 h 比對。

/* --- ez_def.h --- */

#define EZ_TAKE_GATE_LOCK(check_h) \
    do { \
        /* 1. 邊界防禦 (攔截 -1 或 16+) */ \
        if (g_current_area >= MAX_WORKAREAS) return EZ_ERR_INVALID_WA; \
        \
        EZ_WORKAREA* _wa = &g_workareas[g_current_area]; \
        \
        /* 2. 生存檢查 (Magic Number) */ \
        if (_wa->header.magic != 0x00464245) return EZ_ERR_INVALID_WA; \
        \
        /* 3. 🚀 進化驗證：數位指紋對位 */ \
        /* 這裡調用你 extern 的 _ez_internal_compute_fdt_hash 進行現場核擊 */ \
        if ((u64)(check_h) != _ez_internal_compute_fdt_hash(_wa)) { \
            err_log("攔截: 結構指紋不符！Slot %u 操作遭拒絕", g_current_area); \
            return EZ_ERR_VERIFY; \
        } \
    } while (0)


/* 🌟 重要：請在檔案最後多留 1~2 個空白行，避免 GCC 報錯 */
/* --- 建議增加的觀測數據結構 --- */
typedef struct {
    u64 rec_no;          // 當前處理的紀錄編號
    u64 physical_offset; // 檔案中的絕對位址
    u32 io_mode;         // 噴射模式 (kqueue/IORing/...)
    u32 burst_count;     // 向量化提貨的批次大小
    u64 fdt_hash;        // 當前 Table 的 DNA 指紋
} EZ_IO_TELEMETRY;