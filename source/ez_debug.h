#pragma once

#ifndef __EZ_DEBUG_H
#define __EZ_DEBUG_H

#include <stdio.h>
#include <time.h>
#include <stdarg.h>

/**
 * Global debug log output stream. 
 * Can be explicitly overridden by assigning a custom FILE* pointer.
 */
extern FILE* g_debug_log_out; 

#ifdef _DEBUG
    #include <assert.h>

    #if defined(_MSC_VER)
        #define debug_break() __debugbreak()
    #elif defined(__GNUC__) || defined(__clang__)
        #include <signal.h>
        #define debug_break() raise(SIGTRAP)
    #else
        #define debug_break() assert(0)
    #endif
#else
    #define debug_break() ((void)0)
#endif


/* ====================================================================
 * Last Error Storage Subsystem (Thread-Local)
 * Stores recent error context for FFI / UI dialog display without file I/O.
 * ==================================================================== */

#ifndef EZ_MAX_ERR_MSG_LEN
#define EZ_MAX_ERR_MSG_LEN 512
#endif

#if defined(_MSC_VER)
    #define EZ_THREAD_LOCAL __declspec(thread)
#elif defined(__GNUC__) || defined(__clang__)
    #define EZ_THREAD_LOCAL __thread
#else
    #define EZ_THREAD_LOCAL
#endif


extern void _ez_record_last_error(const char* fmt, ...);

/**
 * Core Logging Logic (Internal)
 * Handles timestamping, level marking, file/line info, and stream flushing.
 * Defaults to stderr (Console).
 */
#define _log_output(level, fmt, ...) do { \
    time_t _now = time(NULL); \
    struct tm* _t = localtime(&_now); \
    FILE* _out = g_debug_log_out ? g_debug_log_out : stderr; \
    fprintf(_out, "[%02d:%02d:%02d] [%s] %s:%d: " fmt "\n", \
            _t->tm_hour, _t->tm_min, _t->tm_sec, \
            level, __FILE__, __LINE__, ##__VA_ARGS__); \
    fflush(_out); \
} while (0)

/* ====================================================================
 * Public Logging & Error Capture Macros
 * ==================================================================== */

#ifdef _DEBUG
    /* Debug Mode: Output directly to Console, while saving error text */
    #define dbg_print(fmt, ...) _log_output("DEBUG", fmt, ##__VA_ARGS__)
    #define err_log(fmt, ...) do { \
        _ez_record_last_error(fmt, ##__VA_ARGS__); \
        _log_output("ERROR", fmt, ##__VA_ARGS__); \
    } while (0)

    #define dbg_assert(condition) do { \
        if (!(condition)) { \
            err_log("ASSERT FAILED: %s", #condition); \
            debug_break(); \
        } \
    } while (0)
#else
    /* Release Mode: Non-blocking in-memory capture, no file writes */
    #define debug_break()       ((void)0)
    #define dbg_print(fmt, ...) ((void)0)
    #define err_log(fmt, ...)   _ez_record_last_error(fmt, ##__VA_ARGS__)

    #define dbg_assert(condition) do { \
        if (!(condition)) { \
            err_log("ASSERT FAILED: %s", #condition); \
        } \
    } while (0)
#endif

/**
 * Cross-platform __FILENAME__ helper
 */
#if defined(_WIN32)
    #define __FILENAME__ (strrchr(__FILE__, '\\') ? strrchr(__FILE__, '\\') + 1 : __FILE__)
#else
    #define __FILENAME__ (strrchr(__FILE__, '/') ? strrchr(__FILE__, '/') + 1 : __FILE__)
#endif

/**
 * EZ_AUDIT_LOG
 * System-wide unified audit logger for database field validation.
 */
#define EZ_AUDIT_LOG(f, fmt, ...) \
    err_log("<%s:%d> Field '%s' Error: " fmt, \
            __FUNCTION__, (int)__LINE__, f->name, ##__VA_ARGS__)
            

#endif