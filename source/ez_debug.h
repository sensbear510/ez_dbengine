#pragma once

#ifndef __EZ_DEBUG_H
#define __EZ_DEBUG_H

#include <stdio.h>
#include <time.h>

/**
 * Global debug log output stream. 
 * Defaults to stderr. Can be redirected to a file pointer during initialization.
 */
extern FILE* g_debug_log_out; 

#ifdef _DEBUG
    #include <assert.h>

    /**
     * Cross-platform Debug Break
     * Triggers a hardware breakpoint or signal to pause execution for debugging.
     */
    #if defined(_MSC_VER)
        #define debug_break() __debugbreak()
    #elif defined(__GNUC__) || defined(__clang__)
        #include <signal.h>
        #define debug_break() raise(SIGTRAP)
    #else
        #define debug_break() assert(0)
    #endif

    /**
     * Core Logging Logic (Internal)
     * Handles timestamping, level marking, file/line info, and stream flushing.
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

    /**
     * Public Debugging Macros
     */
    #define dbg_print(fmt, ...) _log_output("DEBUG", fmt, ##__VA_ARGS__)    
    #define err_log(fmt, ...)   _log_output("ERROR", fmt, ##__VA_ARGS__)    

    /**
     * Runtime Assertion with Logging
     * Logs the failed condition and triggers a debug break if the condition is false.
     */
    #define dbg_assert(condition) do { \
        if (!(condition)) { \
            err_log("ASSERT FAILED: %s", #condition); \
            debug_break(); \
        } \
    } while (0)

#else
    /**
     * Release Mode: Strip all debugging overhead
     */
    #define debug_break()       ((void)0)
    #define dbg_print(fmt, ...) ((void)0)
    #define err_log(fmt, ...)   ((void)0)
    #define dbg_assert(cond)    ((void)0)
#endif

/**
 * Cross-platform __FILENAME__ helper
 * Extracts the file name from the full path for cleaner logging.
 */
#if defined(_WIN32)
    #define __FILENAME__ (strrchr(__FILE__, '\\') ? strrchr(__FILE__, '\\') + 1 : __FILE__)
#else
    #define __FILENAME__ (strrchr(__FILE__, '/') ? strrchr(__FILE__, '/') + 1 : __FILE__)
#endif

/**
 * EZ_AUDIT_LOG
 * System-wide unified audit logger for database field validation.
 * Automatically captures function name, line number, and field context.
 */
#define EZ_AUDIT_LOG(f, fmt, ...) \
    err_log("<%s:%d> Field '%s' Error: " fmt, \
            __FUNCTION__, (int)__LINE__, f->name, ##__VA_ARGS__)
            
/**
 * External Log Callback
 * Specifically designed for Flutter FFI integration to pipe logs back to the UI/Dart layer.
 */
typedef void (*EZ_LOG_CALLBACK)(const char* msg);
extern EZ_LOG_CALLBACK g_flutter_log_cb;

#endif