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
    #include <pthread.h>
    #include <fcntl.h>
    #include <sys/stat.h>
    #include <unistd.h>
    /* Linux / Android / GCC 映射 [cite: 5, 2026-03-20] */
    #define EZ_ATOMIC_ADD(ptr, val)  __sync_fetch_and_add(ptr, val)
    #define EZ_ATOMIC_SUB(ptr, val)  __sync_fetch_and_sub(ptr, val)
    #define EZ_ATOMIC_GET(ptr)       __sync_val_compare_and_swap(ptr, 0, 0)
    #define EZ_ATOMIC_SET(ptr, val)  __sync_lock_test_and_set(ptr, val)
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
typedef const u8* ez_pcstr;   
typedef char* ez_pchar;
typedef u8* ez_pstr;    

#define ez_true  1
#define ez_false 0

/* --- [2] 物理保險：斷言工具 --- */
/* --- [1] 跨平台靜態斷言 (Static Assert) --- */
#ifndef ez_static_assert
    #if defined(__cplusplus)
        #define ez_static_assert static_assert
    #elif defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L)
        #define ez_static_assert _Static_assert
    #elif defined(_MSC_VER)
        #define ez_static_assert(expr, msg) static_assert(expr, msg)
    #else
        /* 舊版 C 語言保險寫法：利用陣列長度不能為負數 */
        #define ez_static_assert(expr, msg) typedef char ez_p_assert_##__LINE__[(expr) ? 1 : -1]
    #endif
#endif

/* --- [2] 跨平台結構體對齊 (Packing) --- */
/* 確保編譯器不會在結構體成員間私自安插 Padding [cite: 5, 2026-03-25] */
#if defined(_MSC_VER)
    #define EZ_PACKED_START __pragma(pack(push, 1))
    #define EZ_PACKED_END   __pragma(pack(pop))
#else
    #define EZ_PACKED_START
    #define EZ_PACKED_END   __attribute__((packed))
#endif

// 2. 轉型函式指標類型 (解決 EZ_CAST_FUNC 未定義)
typedef void (*EZ_CAST_FUNC)(char* dest, const void* val, unsigned int len, unsigned int dec);
// 一個 FIELD_NODE = 32 byte
EZ_PACKED_START
typedef struct {
    ez_u8   name[16];   // 16B: 欄位名稱 (UTF-8) [cite: 5, 2026-03-25]
    u8      type;       // 1B: 'C','N','D','L','I','M' [cite: 5, 2026-03-25]
    u8      len;        // 1B: 物理長度 [cite: 5, 2026-03-25]
    u8      dec;        // 1B: 小數位 [cite: 5, 2026-03-25]
    u8      storage;    // 1B: 0:Inline, 1:Remote [cite: 5, 2026-03-25]
    u32     offset;     // 4B: 在 104B 數據區中的起點 [cite: 5, 2026-03-25]
    u8      padding[8]; // 8B: 物理補丁，確保單個 Node 為 32B [cite: 5, 2026-03-25]
} EZ_FIELD_NODE;
EZ_PACKED_END

#define EZ_FIELD_NODE_SIZE 32
/* 物理保險：如果 sizeof 跟我不一樣，編譯直接失敗 */
ez_static_assert(sizeof(EZ_FIELD_NODE) == EZ_FIELD_NODE_SIZE, "NODE_SIZE_MUST_BE_32");

#pragma pack(push, 1)

/* --- [3] 索引標籤資訊 (64B) --- */
typedef struct {
    ez_char tag_name[32];
    u32     key_len;
    u32     key_type;
    u64     root_ptr;      
    u64     node_count;    
    u32     is_descending;    
    u32     h_slot;
} EZ_TAG_INFO;

/* --- 標頭物理空間分配審計 --- */
#define EZ_PAGE_SIZE          4096
#define EZ_RECORD_SIZE        128
#define EZ_DATA_SIZE          104
#define EZ_META_SIZE          (EZ_RECORD_SIZE - EZ_DATA_SIZE) // 24B

#define EZ_HEADER_BASE_SIZE   40   // magic(4)+rec(4)+total(8)+ptr(8)+hash(4)+count(4)+flags(4)+pad(4)
#define EZ_TAG_POOL_SIZE      512  // 8 * 64
#define EZ_MAX_FDT_NODES      110  // 為了保證 8192 對齊，縮減一組 FDT 空間 // 3520 / 32 = 110 [cite: 5, 2026-03-25]
#define EZ_FDT_POOL_SIZE      (EZ_MAX_FDT_NODES * 32) // 3520
#define EZ_HASH_KEY_SIZE    8                                    // _hash_key 佔用的位元組
#define EZ_FINGERPRINT_SIZE (EZ_RECORD_SIZE - EZ_HASH_KEY_SIZE)  // 120B: 實際參與 Hash 的物理長度

/* 剩餘 Padding 計算：4096 - 40 - 512 - 3520 = 24 */
#define EZ_HEADER_FINAL_PAD   (EZ_PAGE_SIZE - EZ_HEADER_BASE_SIZE - EZ_TAG_POOL_SIZE - EZ_FDT_POOL_SIZE)

/* --- [4] EBF 2.0 緩衝標頭 (4096B Metadata Cache) [cite: 5, 2026-03-25] --- */
/* * [物理校準] Page 0 絕對對齊 (4096 Bytes)
 * 1. 基礎 Meta (Base):    40 Bytes  (由 EZ_HEADER_BASE_SIZE 定義) [cite: 5, 2026-03-25]
 * 2. 索引池 (Tags):      512 Bytes  (8 組 * 64B) [cite: 5, 2026-03-25]
 * 3. 欄位池 (FDT):      3520 Bytes  (110 組 * 32B) [cite: 5, 2026-03-25]
 * 4. 尾部填充 (Pad):       24 Bytes  (由 EZ_HEADER_FINAL_PAD 定義) [cite: 5, 2026-03-25]
 * -----------------------------------------------------------
 * 總計 (Total):         4096 Bytes  (40 + 512 + 3520 + 24) [cite: 5, 2026-03-25]
 */
typedef struct {
    u32 magic;             // 0x00464245 [cite: 5, 2026-03-25]
    u32 rec_size;          // 鎖定 128 [cite: 5, 2026-03-25]
    u64 total_records;     // [cite: 5, 2026-03-25]
    u64 data_start_ptr;    // 固定 4096 [cite: 5, 2026-03-25]
    u32 schema_hash;       // [cite: 5, 2026-03-25]
    u32 field_count;       // 實體欄位計數器 [cite: 5, 2026-03-25]
    u32 flags;             // 髒標記 [cite: 5, 2026-03-25]
    u32 _reserved_align;   // 補足對齊位元 [cite: 5, 2026-03-25]
    
    EZ_TAG_INFO inline_tags[8]; // 內嵌 8 組 Tag (512B) [cite: 5, 2026-03-25]
    
    /* 正名：將 3552B 的 reserve 轉化為 111 個物理節點 */
    EZ_FIELD_NODE fdt_pool[EZ_MAX_FDT_NODES]; 
    /* 補齊最後的 32 Bytes 確保 Header 是 4096 */
    u8  _header_final_pad[EZ_HEADER_FINAL_PAD];
} EZ_HEADER;


/* --- [5] EBF 2.0 數據紀錄 (128B 物理鎖定) [cite: 5, 2026-03-25] --- */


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

/* [1] 幽靈計數器條目 (12B) [cite: 5, 2026-03-25] */
EZ_PACKED_START
typedef struct {
    u64 offset;      
    u32 hit_count;   
} EZ_GHOST_SLOT;

/* [2] 訂製 Catch Slot (144B) [cite: 5, 2026-03-25] */

typedef struct {
    u64 offset;      
    u32 hit_count;   
    u32 reserved;    
    u8  data[128];   
} EZ_CATCH_SLOT;

/* [3] 物理對齊工作區 (精確 1024B) [cite: 5, 2026-03-20, 2026-03-25] */
EZ_PACKED_START
typedef struct {
    /* [1] 完整標頭 (4096B) - 這裡是 FDT/FDL 的物理家園 [cite: 5, 2026-03-25] */
    // 包含 8 組 Tag 與 3.5K 的 Reserve，足以應對未來的欄位定義擴展
    EZ_HEADER header; 

    /* [2] 運行狀態與 IO 控點 (128B 對齊) [cite: 5, 2026-03-20] */
    struct {
        ez_pvoid  hFile;
        ez_pvoid  hIndex;
        u32       io_mode;
        ez_pvoid  hRing;
    } io;
    u64       data_start_ptr; 
    u64       total_recs;     
    u64       current_rec;    
    u32       rec_size;       
    u32       current_order;  
    ez_bool   eof;            
    ez_bool   bof;            
    ez_bool   found;          
    u8        _runtime_res[64]; // 預留空間給未來的動態 FDT 解析

    /* [3] 98% 命中率核心 (Ghost + Catch) [cite: 5, 2026-03-25] */
    EZ_GHOST_SLOT ghost_buffer[16]; 
    u32           ghost_ptr;
    u32           _res_align; 
    EZ_CATCH_SLOT catch_pool[20];
    
    /* [4] 物理自動填充 (確保總長度為 8192) [cite: 5, 2026-03-20] */
    // 這保證了 4096 % sizeof(WA) 在陣列佈局上的絕對對齊
    /* 物理對齊填充：原本是 908，現在減去 19 (64-45=19) */
    u8  __final_padding[889];
} EZ_WORKAREA EZ_PACKED_END;

/* 物理保險：這行過了，代表你的 EBF 2.0 藍圖進了保險箱 [cite: 5, 2026-03-20] */
ez_static_assert(sizeof(EZ_WORKAREA) == 8192, "WA_MUST_BE_EXACTLY_8192_BYTES");
ez_static_assert((sizeof(EZ_WORKAREA) % 4096) == 0, "WA_MUST_BE_PAGE_ALIGNED");

typedef int32_t EZ_STATUS;

#define EZ_SUCCESS             0

/* --- [A] 檔案與標頭錯誤 --- */
#define EZ_ERR_MAGIC        -100  // 檔案格式不符 (非 EBF/EDX)
#define EZ_ERR_VERIFY       -112  // 16B 隱藏頭 Hash 校驗失敗 [cite: 5, 2026-03-24, 2026-03-25]
#define EZ_ERR_SCHEMA       -113  // FDT 總長超過 112B 或欄位定義錯誤 [cite: 5, 2026-03-25]
#define EZ_ERR_NOT_FOUND    -104  // 找不到檔案或 SEEK 目標不存在 [cite: 5, 2026-03-25]
#define EZ_ERR_PARAM        -106  // 參數錯誤 欄位資料轉換 
/* --- [B] 物理對齊與記憶體 --- */
#define EZ_ERR_ALIGN        -103  // 非 128B 或 4K 邊界對齊錯誤 [cite: 5, 2026-03-25]
#define EZ_ERR_MALLOC       -107  // 8K WorkArea 或 FDT Catch 記憶體不足 [cite: 5, 2026-03-25]
#define EZ_ERR_INVALID_WA    -101  // 無效的工作區 (未開啟 dbuse) [cite: 5, 2026-03-25]

/* --- [C] 異步噴射 I/O (io_uring/IoRing) --- */
#define EZ_ERR_IO_INIT      -105  // 異步引擎初始化失敗
#define EZ_ERR_IO_SUBMIT    -102  // 64 Slot 提交請求失敗 [cite: 5, 2026-03-25]
#define EZ_ERR_IO_ERROR     -110  // 磁碟物理讀寫錯誤
#define EZ_ERR_IO_PENDING   -111  // Slot 忙碌中，請稍後檢查 (新增) [cite: 5, 2026-03-25]

/* --- [12] 數據遷移與自適應報告 (對齊 64-bit) [cite: 5, 2026-03-25] --- */
typedef struct {
    u32 status;          // 0: 正常, 1: 已自動回滾, 2: 已自動接續 [cite: 5, 2026-03-25]
    u32 error_code;      // 遷移過程中的最後一個錯誤代碼 [cite: 5, 2026-03-25]
    u64 total_recs;      // 應處理總筆數 [cite: 5, 2026-03-25]
    u64 recovered_recs;  // 實際修復/遷移成功的筆數 [cite: 5, 2026-03-25]
    ez_char message[128]; // 給 Flutter UI 的提示訊息 (UTF-8) [cite: 5, 2026-03-25]
} EZ_MIGRATE_REPORT;

/* 新增錯誤代碼：遷移相關 [cite: 5, 2026-03-25] */
#define EZ_ERR_MIGRATE_FAIL    -114  // 遷移中斷且無法自動修復 [cite: 5, 2026-03-25]
#define EZ_ERR_ROLLBACK        -115  // 偵測到中斷，已自動回滾至舊版 [cite: 5, 2026-03-25]

/* --- [10] 引擎物理指紋常量 [cite: 5, 2026-03-24] --- */
// 使用全 1 (0xFF...) 作為無效標記，這在 FNV-1a 運算中幾乎不會自然產生
#define EZ_INVALID_HASH     0xFFFFFFFFFFFFFFFFULL 

// 預設的空數據指紋 (當 112B 全為 0 時的預算值，可用於快速校驗)
#define EZ_EMPTY_HASH       0xcbf29ce484222325ULL
/* --- [8] EBF 2.0 物理規格定義 [cite: 5, 2026-03-25] --- */
#define EZ_RECORD_SIZE      128     // 物理紀錄總長 (128 Bytes) [cite: 5, 2026-03-25]
#define EZ_META_SIZE        24      // 隱藏頭長度 (Hash 8B + RowID 8B) 結構體內有 3 個 u64  (8+8+8=24)。請修改為 24 [cite: 5, 2026-03-25]。
#define EZ_DATA_SIZE        104     // 純數據區長度 (128 - 24) [cite: 5, 2026-03-25]

/* [2] 結構體定義：完全常數化 [cite: 5, 2026-03-25] */
/* --- [5] EBF 2.0 數據紀錄 (128B 物理鎖定 - Link 加強版) [cite: 5, 2026-03-25] --- */
#pragma pack(push, 1)
typedef struct {
    u64 _hash_key;         // 8B: 物理指紋 [cite: 5, 2026-03-24]
    u64 _row_id;           // 8B: 邏輯 ID [cite: 5, 2026-03-25]
    u64 _link;             // 8B: 鏈結指標 [cite: 5, 2026-03-25]
    ez_char data[EZ_DATA_SIZE]; // 104B: 這裡使用常數，確保物理對齊 [cite: 5, 2026-03-25]
} EZ_RECORD;
#pragma pack(pop)

/* [3] 物理驗證：確保整道牆沒有縫隙 [cite: 5, 2026-03-20, 2026-03-25] */
ez_static_assert(sizeof(EZ_RECORD) == EZ_RECORD_SIZE, "PHYSICAL_RECORD_SIZE_MISMATCH");

/* --- [11] 緩衝與分頁常量 [cite: 5, 2026-03-25] --- */
#define EZ_PAGE_SIZE        4096    // 基礎 4K 分頁 [cite: 5, 2026-03-25]
#define EZ_HEADER_SIZE      EZ_PAGE_SIZE  // EBF 標頭物理長度 (4K) [cite: 5, 2026-03-25]
#define EZ_DATA_START_PTR   EZ_HEADER_SIZE // 資料區物理起跑線 [cite: 5, 2026-03-25]
#define EZ_BATCH_CACHE      8192    // 向量化提貨緩衝大小 (2個 Page) [cite: 5, 2026-03-25]

/* 確保 WorkArea 總長與常量掛鉤 [cite: 5, 2026-03-20] */
#define EZ_WORKAREA_SIZE    (EZ_PAGE_SIZE * 2)

// 物理保險：確保 64 位元環境
ez_static_assert(sizeof(ez_pvoid) == 8, "EZ_ENGINE_REQUIRES_64BIT_ENVIRONMENT");
