#define EZ_ENGINE_EXPORTS 
#define EZ_ENGINE_CORE_C

#include "ez_engine.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern s32 io_safe_read(HANDLE hFile, u64 offset, ez_pvoid buffer, u32 size);

/* --- [1. 內部私有原型宣告] 解決 C4013 順序與亂碼問題 --- */
static s32  _ez_internal_verify(EZ_WORKAREA* wa);
static u64  _platform_get_fsize(EZ_WORKAREA* wa);
static s32  _platform_read_sync(EZ_WORKAREA* wa, u64 offset, void* buf, u32 len);
static s32  _platform_write_sync(EZ_WORKAREA* wa, u64 offset, const void* buf, u32 len);

/* --- [2. 全域工作區管理] --- */
EZ_WORKAREA g_workareas[16]; // 支援 16 個工作區 (Clipper 語義)
u32 g_current_area = 0;

// 在 ez_engine_core.c 底部實作內部搜尋
s64 _internal_find_first(EZ_WORKAREA* wa, EZ_TAG_INFO* tag, ez_pcvoid key, ez_char* cmp_buf) {
    if (!wa || !tag || wa->io.hIndex == INVALID_HANDLE_VALUE) return -1;

    u32 node_size = tag->key_len + 8;
    s64 low = 0;
    s64 high = (s64)tag->node_count - 1;
    s64 result = -1;

    while (low <= high) {
        s64 mid = low + (high - low) / 2;
        u64 pos = tag->root_ptr + (mid * node_size);
        
        // 呼叫您的 io_safe_read
        if (io_safe_read(wa->io.hIndex, pos, cmp_buf, tag->key_len) != 0) break;

        int cmp = memcmp(key, cmp_buf, tag->key_len);
        if (cmp <= 0) {
            if (cmp == 0) result = mid; // 找到匹配，繼續往左找第一個
            high = mid - 1;
        } else {
            low = mid + 1;
        }
    }
    return result;
}

/* --- [3. 公開 API 實作 - 基礎與導航] --- */

EZ_API s32 ez_dbuse(ez_pcstr path, u32 rec_size) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    
    wa->io.hFile = CreateFileA((LPCSTR)path, GENERIC_READ | GENERIC_WRITE, 
                              FILE_SHARE_READ, NULL, OPEN_EXISTING, 
                              FILE_ATTRIBUTE_NORMAL, NULL);

    if (wa->io.hFile == INVALID_HANDLE_VALUE) return EZ_ERR_IO_ERROR;
    wa->rec_size = rec_size;
    return _ez_internal_verify(wa); 
}

EZ_API ez_void ez_dbclose_all(ez_void) {
    for(u32 i=0; i<16; i++) {
        if(g_workareas[i].io.hFile != INVALID_HANDLE_VALUE) {
            CloseHandle(g_workareas[i].io.hFile);
            g_workareas[i].io.hFile = INVALID_HANDLE_VALUE;
        }
    }
}

EZ_API ez_void ez_dbgotop(ez_void) {
    g_workareas[g_current_area].current_rec = 1;
    g_workareas[g_current_area].bof = true;
    g_workareas[g_current_area].eof = false;
}

EZ_API ez_void ez_dbgobottom(ez_void) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    wa->current_rec = wa->total_recs;
    wa->eof = (wa->total_recs == 0);
}

EZ_API s32 ez_dbskip(s32 n) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    s64 target = (s64)wa->current_rec + n;
    
    if (target < 1) { ez_dbgotop(); return EZ_SUCCESS; }
    if (target > (s64)wa->total_recs) { ez_dbgobottom(); wa->eof = true; return EZ_SUCCESS; }
    
    wa->current_rec = (u64)target;
    wa->eof = false;
    wa->bof = false;
    return EZ_SUCCESS;
}

/* --- [3. 公開 API 實作 - 擴充 Clipper 指令] --- */

/**
 * [Clipper: SELECT] 切換當前工作區
 * 定位：支援多表操作（如同時開啟 mops_data 與 mops_history） [cite: 2026-02-21]
 */
EZ_API s32 ez_dbselect(u32 area) {
    if (area >= 16) return EZ_ERR_INVALID_WA; // 邊界防禦：僅支援 16 個工作區
    g_current_area = area;
    return EZ_SUCCESS;
}

/**
 * [Clipper: RECNO] 獲取當前紀錄編號
 */
EZ_API u64 ez_db_recno(ez_void) {
    return g_workareas[g_current_area].current_rec;
}

/**
 * [Clipper: LASTREC] 獲取總筆數
 */
EZ_API u64 ez_db_lastrec(ez_void) {
    return g_workareas[g_current_area].total_recs;
}

/**
 * [Clipper: EOF] 檢查是否抵達檔案末端
 */
EZ_API ez_bool ez_db_eof(ez_void) {
    return g_workareas[g_current_area].eof;
}

/**
 * [Clipper: BOF] 檢查是否抵達檔案開端
 */
EZ_API ez_bool ez_db_bof(ez_void) {
    return g_workareas[g_current_area].bof;
}

/**
 * [Clipper: FOUND] 檢查最後一次 SEEK 是否成功
 */
EZ_API ez_bool ez_db_found(ez_void) {
    return g_workareas[g_current_area].found;
}

/**
 * [Clipper: DBSETORDER] 設定當前索引編號
 * 定位：對接標籤資訊 (TAG_INFO)，切換搜尋路徑 [cite: 2026-03-20]
 */
EZ_API s32 ez_dbsetorder(u32 order) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (order > 8) return EZ_ERR_INVALID_WA; // 假設最多支援 8 個標籤
    wa->current_order = order;
    return EZ_SUCCESS;
}

/* --- [4. 核心資料操作 - 向量化與搜尋] --- */

EZ_API s32 ez_dbseek(ez_pcstr key) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (wa->current_order == 0) return EZ_ERR_INVALID_WA; // 必須有索引才能 Seek [cite: 2026-03-20]

    EZ_TAG_INFO* tag = &wa->tags[wa->current_order - 1];
    ez_char* cmp_buf = (ez_char*)malloc(tag->key_len);
    
    // 嚴禁低效迴圈：改用已實作的二分搜尋 [cite: 2026-03-20]
    s64 first_idx = _internal_find_first(wa, tag, key, cmp_buf);
    free(cmp_buf);

    if (first_idx != -1) {
        wa->found = true;
        wa->current_rec = (u64)first_idx + 1; // 物理鎖定定位 [cite: 2026-03-20]
        wa->eof = false;
        return EZ_SUCCESS;
    }

    wa->found = false;
    return EZ_ERR_NOT_FOUND;
}

EZ_API s32 ez_get_record(ez_pvoid buffer) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (wa->current_rec > wa->total_recs) { wa->eof = true; return EZ_ERR_ALIGN; }
    
    u64 offset = 64 + ((wa->current_rec - 1) * (u64)wa->rec_size);
    s32 res = _platform_read_sync(wa, offset, buffer, wa->rec_size);
    if (res == EZ_SUCCESS) wa->current_rec++;
    return res;
}

EZ_API s32 ez_dbappend(ez_pcvoid buffer) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    u64 offset = 64 + (wa->total_recs * (u64)wa->rec_size);
    
    s32 res = _platform_write_sync(wa, offset, buffer, wa->rec_size);
    if (res == EZ_SUCCESS) {
        wa->total_recs++;
        wa->current_rec = wa->total_recs;
        
        // 防禦為主：讀取、修改、回寫標頭，避免位移假設錯誤 [cite: 2026-03-20]
        struct ez_header head;
        if (_platform_read_sync(wa, 0, &head, 64) == EZ_SUCCESS) {
            head.total_records = wa->total_recs;
            _platform_write_sync(wa, 0, &head, 64); 
        }
    }
    return res;
}

/**
 * [Clipper: DBGOTO] 直接跳轉至指定紀錄
 * 定位：Edge 端隨機存取優化，避免 skip 循環 [cite: 2026-03-20]
 */
EZ_API s32 ez_dbgoto(u64 recno) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (recno < 1 || recno > wa->total_recs) {
        wa->eof = (recno > wa->total_recs);
        wa->bof = (recno < 1);
        return EZ_ERR_ALIGN;
    }
    wa->current_rec = recno;
    wa->eof = false;
    wa->bof = false;
    return EZ_SUCCESS;
}

/**
 * [Clipper: DBCOMMIT] 強制物理落地
 * 定位：Edge 端斷電保護，確保 Hash 簽章實體寫入磁碟 [cite: 2026-03-20]
 */
EZ_API s32 ez_dbcommit(ez_void) {
    EZ_WORKAREA* wa = &g_workareas[g_current_area];
    if (wa->io.hFile == INVALID_HANDLE_VALUE) return EZ_ERR_INVALID_WA;

#ifdef _WIN32
    if (FlushFileBuffers(wa->io.hFile)) return EZ_SUCCESS;
#else
    // iOS / Android / Ubuntu 全通用 [cite: 2026-02-26, 2026-03-24]
    if (fsync((int)(intptr_t)wa->io.hFile) == 0) return EZ_SUCCESS;
#endif
    return EZ_ERR_IO_ERROR;
}

/**
 * [Clipper: RECSIZE] 獲取單筆紀錄大小
 * 定位：供外部 FFI 分配正確的 Buffer 長度 [cite: 2026-03-20]
 */
EZ_API u32 ez_db_recsiz(ez_void) {
    return g_workareas[g_current_area].rec_size;
}

/* --- [5. 內部私有實作 - 跨平台物理地基] --- */

/**
 * [來源把關] 驗證檔案標頭與物理完整性
 * 定位：開啟檔案後的首要防禦，確保 Magic 與 物理對齊正確 [cite: 2026-03-20]
 */
static s32 _ez_internal_verify(EZ_WORKAREA* wa) {
    struct ez_header head = {0};
    
    // 1. 物理讀取 64-byte 標頭
    if (_platform_read_sync(wa, 0, &head, 64) != EZ_SUCCESS) {
        return EZ_ERR_IO_ERROR;
    }

    // 2. Magic Code 驗證 (0x455A5301) [cite: 2026-03-20]
    if (head.magic != 0x455A5301) return EZ_ERR_MAGIC;

    // 3. 物理對齊檢查：防止人為損壞、下載不全或非法編輯 [cite: 2026-03-20]
    u64 real_fsize = _platform_get_fsize(wa);
    u64 expected_fsize = 64 + ((u64)head.total_records * head.rec_size);
    
    // 穩定防禦：若實體大小小於理論大小，判定為物理損壞 [cite: 2026-03-20]
    if (real_fsize < expected_fsize) {
        return EZ_ERR_ALIGN; 
    }

    // 4. 同步屬性：鎖定工作區邊界，拒絕假設 [cite: 2026-03-20]
    wa->total_recs = head.total_records;
    wa->rec_size = head.rec_size;
    wa->current_rec = 1;

    return EZ_SUCCESS;
}

/**
 * [物理層] 獲取檔案大小 (支援 Windows / Linux / iOS / Android)
 */
static u64 _platform_get_fsize(EZ_WORKAREA* wa) {
#ifdef _WIN32
    LARGE_INTEGER li;
    if (GetFileSizeEx(wa->io.hFile, &li)) return (u64)li.QuadPart; 
#else
    struct stat st;
    if (fstat((int)(intptr_t)wa->io.hFile, &st) == 0) return (u64)st.st_size; 
#endif
    return 0;
}

/**
 * [物理層] 跨平台同步讀取 (一般化實作)
 * Windows 走 Overlapped；其他平台走 POSIX pread [cite: 2026-02-26]
 */
static s32 _platform_read_sync(EZ_WORKAREA* wa, u64 offset, void* buf, u32 len) {
#ifdef _WIN32
    DWORD read_bytes = 0;
    OVERLAPPED ov = {0};
    ov.Offset = (DWORD)(offset & 0xFFFFFFFF);
    ov.OffsetHigh = (DWORD)(offset >> 32);

    if (ReadFile(wa->io.hFile, buf, len, &read_bytes, &ov) || GetLastError() == ERROR_IO_PENDING) {
        if (GetOverlappedResult(wa->io.hFile, &ov, &read_bytes, TRUE)) {
            return (read_bytes == len) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
        }
    }
#else
    // iOS/Android/Ubuntu: pread 支援多執行緒安全且不改 fd 指標 [cite: 2026-03-24]
    ssize_t res = pread((int)(intptr_t)wa->io.hFile, buf, (size_t)len, (off_t)offset);
    if (res == (ssize_t)len) return EZ_SUCCESS;
#endif
    return EZ_ERR_IO_ERROR;
}

/**
 * [物理層] 跨平台同步寫入
 */
static s32 _platform_write_sync(EZ_WORKAREA* wa, u64 offset, const void* buf, u32 len) {
#ifdef _WIN32
    DWORD written = 0;
    OVERLAPPED ov = {0};
    ov.Offset = (DWORD)(offset & 0xFFFFFFFF);
    ov.OffsetHigh = (DWORD)(offset >> 32);

    if (WriteFile(wa->io.hFile, buf, len, &written, &ov) || GetLastError() == ERROR_IO_PENDING) {
        if (GetOverlappedResult(wa->io.hFile, &ov, &written, TRUE)) {
            return (written == len) ? EZ_SUCCESS : EZ_ERR_IO_ERROR;
        }
    }
#else
    // pwrite 同樣支援 iOS/Android 全系統 [cite: 2026-03-24]
    ssize_t res = pwrite((int)(intptr_t)wa->io.hFile, buf, (size_t)len, (off_t)offset);
    if (res == (ssize_t)len) return EZ_SUCCESS;
#endif
    return EZ_ERR_IO_ERROR;
}

/**
 * [公共接口封裝] io_safe_read
 * 定位：作為 dba.c 呼叫的統一入口，內部調用平台實作 [cite: 2026-03-20]
 */
s32 io_safe_read(ez_pvoid hFile, u64 offset, ez_pvoid buffer, u32 size) {
    // 建立臨時 Workarea 映射來複用平台函式 (或直接重寫)
    EZ_WORKAREA tmp_wa;
    tmp_wa.io.hFile = hFile;
    return _platform_read_sync(&tmp_wa, offset, buffer, size);
}