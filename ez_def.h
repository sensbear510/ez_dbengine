#ifndef EZ_DEF_H
#define EZ_DEF_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* --- [1] 這裡就先處理平台相關的 Header --- */
#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN  // 減少編譯負擔，這很重要
    #include <windows.h>
#else
    #include <pthread.h>
    #include <fcntl.h>
    #include <unistd.h>
#endif

/* --- [1] 精確長度型別 (原生 UTF-8) --- */
typedef uint8_t   u8;    
typedef int8_t    s8;
typedef uint16_t  u16;
typedef int16_t   s16;
typedef uint32_t  u32;
typedef int32_t   s32;
typedef uint64_t  u64;
typedef int64_t   s64;
typedef float f32;
typedef double f64;
typedef bool ez_bool;
typedef volatile u32 vu32;
typedef vu32* pvu32;

// --- [ 2. 字串與字元定義 (強制 UTF-8) ] ---
typedef u8 ez_char;             // 強制 8-bit 無符號，對齊 UTF-8
typedef ez_char* ez_pchar;
typedef const u8* ez_pcstr;     // 您原先的定義：唯讀 UTF-8 字串
typedef u8* ez_pstr;            // 可變 UTF-8 字串
typedef const ez_pchar ez_cpchar;
/* [1] 基礎類型定義：顯化 UTF-8 屬性 [cite: 2026-03-24] */
typedef char           ez_char;    // 標準 8-bit 字元
typedef unsigned char  ez_u8;      // 無符號 8-bit (Byte)

// 定義代表 UTF-8 編碼的專用型別
// 雖然底層仍是 char，但在語義上代表它是 Unicode 序列 [cite: 2026-03-24]
typedef char           ez_utf8;    
#define EZ_U8(str)     ((ez_utf8*)(str))

// --- [ 3. 通用指標 (用於 DB 記錄與 Buffer) ] ---
typedef void* ez_pvoid;         // 通用資料指標
typedef const void* ez_pcvoid;  // 唯讀資料指標 (dbSeek, dbAppend 使用)
typedef void ez_void;

#define true  1
#define false 0

/* --- 物理相容：定義編譯期斷言 --- */
#if !defined(__cplusplus)
    #if defined(_MSC_VER) && (_MSC_VER < 1910)
        // 舊版 MSVC 不支援 _Static_assert，使用特殊的結構體位移技巧
        #define ez_static_assert(expr, msg) typedef char ez_assert_##__LINE__[(expr) ? 1 : -1]
    #elif defined(__GNUC__) || defined(__clang__) || defined(_MSC_VER)
        // C11 或現代編譯器支援 _Static_assert
        #define ez_static_assert _Static_assert
    #else
        #define ez_static_assert(expr, msg)
    #endif
#else
    // C++ 環境直接使用原生關鍵字
    #define ez_static_assert static_assert
#endif


/* --- [4] 物理標頭 (64 Bytes) --- */
#pragma pack(push, 1)
struct ez_header {
    u32 magic;          // 0x455A5301
    u32 rec_size;       // 物理長度
    u64 total_records;  // 總筆數
    u64 last_update;    // yyyymmdd 格式
    u32 schema_hash;    // 驗證欄位一致性
    u8  padding[36];
};
#pragma pack(pop)

/* --- [5] 跨平台 I/O 聯合體 (核心分離邏輯) --- */
#if defined(_WIN32)
    #include <windows.h>
    typedef struct {
        HANDLE hFile;
        HANDLE hIOCP;       // Win10 降級
        void* hRing;       // Win11 噴射模式
        u32    io_mode;     // 0:IOCP, 1:IORing, 3:mmap
        CRITICAL_SECTION cs; 
    } EZ_IO_CTX;
#else
    #include <pthread.h>
    typedef struct {
        int fd;
        void* ring_ptr;     // Linux io_uring
        void* mmap_ptr;     // Mobile mmap
        size_t mmap_sz;
        u32   io_mode;      // 2:io_uring, 3:mmap
        pthread_mutex_t lock;
    } EZ_IO_CTX;
#endif

/* --- [6] 工作區 (WorkArea) --- */
// [2] 索引標籤資訊 (必須在 WORKAREA 之前)
typedef struct {
    ez_char tag_name[32];
    u32     key_len;
    u32     key_type;
    u64     root_ptr;
    u64     node_count;
    u32     is_descending;
    u32     reserved;
} EZ_TAG_INFO;

// [3] 統一工作區 (WorkArea) - 這是引擎的心臟
#define MAX_WA   1024  // 最大支援 1024 個工作區 (或是 256，視您的需求而定)
#define MAX_TAGS 10    // 每個 .ezx 檔案支援 10 個索引標籤 (Tag)

typedef struct {
    // --- [ 這裡就是 io 層級 ] ---
    struct {
        ez_pvoid  hFile;      // 對應您 image_2 第 23 行使用的 io.hFile
        ez_pvoid  hIndex;     // 對應索引控點
    } io;
    u32         rec_size;   
    u64         total_recs; 
    u64         current_rec; // 對齊您的命名
    u32         current_order;    
    // 您截圖中的狀態位 (關鍵！)
    bool        eof;            
    bool        bof;            
    bool        found;          
    
    EZ_TAG_INFO tags[MAX_TAGS]; // 索引清單
} EZ_WORKAREA;

// [數據脫鉤提貨單]：對齊 64-bit 物理邊界
typedef struct {
    ez_pvoid data_ptr;     // 物理記憶體起點 (malloc 出來的位址)
    u32      actual_count; // 實際符合 Key 值 (如日期) 的總筆數
    u32      total_bytes;  // 總位元組數 (actual_count * rec_size)
    u32      reserved;     // 物理對齊預留 (64-bit alignment)
} EZ_RESULT_SET;

/* --- [7] 引擎物理錯誤碼 (FFI 判定依據) --- */
#define EZ_SUCCESS              0   // 執行成功

// 系統與環境類 (-100 ~ -109)
#define EZ_ERR_MAGIC          -100  // 檔案標頭 Magic Code 錯誤
#define EZ_ERR_INVALID_WA     -101  // 無效的工作區或控點為空
#define EZ_ERR_IO_SUBMIT      -102  // 非同步 I/O 投遞失敗
#define EZ_ERR_ALIGN          -103  // 物理對齊檢查失效 (非 64-byte)
#define EZ_ERR_MALLOC         -107  // 記憶體分配失敗 (Out of Memory)

// 數據邏輯與校驗類 (-110 ~ -120)
#define EZ_ERR_NOT_FOUND      -104  // B-Tree 找不到對應的 Key
#define EZ_ERR_IO_ERROR       -110  // 物理磁碟讀取異常
#define EZ_ERR_VERIFY         -112  // Hash 簽章校驗失敗 (數據遭竄改)
#define EZ_ERR_SCHEMA         -113  // Schema Hash 不匹配 (版本衝突)

// 物理保險：確保目前是 64 位元環境編譯 (對齊您的 u64 與指標要求)
ez_static_assert(sizeof(ez_pvoid) == 8, "EZ_ENGINE_REQUIRES_64BIT_ENVIRONMENT");

#endif