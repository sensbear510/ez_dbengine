#pragma once

#include <stdio.h>
#include <time.h>

// 定義日誌目標，預設為 stderr，你可以在 main 初始化時改為某個文件指針
extern FILE* g_debug_log_out; 

#ifdef _DEBUG
    #include <assert.h>

    // 1. 跨平台中斷
    #if defined(_MSC_VER)
        #define debug_break() __debugbreak()
    #elif defined(__GNUC__) || defined(__clang__)
        #include <signal.h>
        #define debug_break() raise(SIGTRAP)
    #else
        #define debug_break() assert(0)
    #endif

    // 2. 核心日誌邏輯 (私有，供內部巨集使用)
    #define _log_output(level, fmt, ...) do { \
        time_t now = time(NULL); \
        struct tm* t = localtime(&now); \
        FILE* out = g_debug_log_out ? g_debug_log_out : stderr; \
        fprintf(out, "[%02d:%02d:%02d] [%s] %s:%d: " fmt "\n", \
                t->tm_hour, t->tm_min, t->tm_sec, \
                level, __FILE__, __LINE__, ##__VA_ARGS__); \
        fflush(out); \
    } while (0)

    // 3. 公開巨集
    #define dbg_print(fmt, ...) _log_output("DEBUG", fmt, ##__VA_ARGS__)
    #define err_log(fmt, ...)   _log_output("ERROR", fmt, ##__VA_ARGS__)

    #define dbg_assert(condition) do { \
        if (!(condition)) { \
            err_log("ASSERT FAILED: %s", #condition); \
            debug_break(); \
        } \
    } while (0)

#else
    #define debug_break()       ((void)0)
    #define dbg_print(fmt, ...) ((void)0)
    #define err_log(fmt, ...)   ((void)0)
    #define dbg_assert(cond)    ((void)0)
#endif

/* 在 ez_debug.h 中 */
#if defined(_WIN32)
    #define __FILENAME__ (strrchr(__FILE__, '\\') ? strrchr(__FILE__, '\\') + 1 : __FILE__)
#else
    #define __FILENAME__ (strrchr(__FILE__, '/') ? strrchr(__FILE__, '/') + 1 : __FILE__)
#endif

// 全系統統一叫號：自動帶入檔名、行號、函數名
// 簡化定義，讓 err_log 處理底層格式，我們只負責業務邏輯
#define EZ_AUDIT_LOG(f, fmt, ...) \
    err_log("<%s:%d> Field '%s' Error: " fmt, \
            __FUNCTION__, (int)__LINE__, f->name, ##__VA_ARGS__)
            
typedef void (*EZ_LOG_CALLBACK)(const char* msg);
extern EZ_LOG_CALLBACK g_flutter_log_cb; // 這是給 Flutter 用的專線
