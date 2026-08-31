#pragma once

#include <stdint.h>
#include <stdbool.h>
// --- 1. 跨平台動態載入 (DLL / SO) 巨集與型態定義 ---
#ifdef _WIN32
    #include <windows.h>
    typedef HMODULE LibHandle;
    #define LOAD_LIB(path) LoadLibraryA(path)
    #define GET_FUNC(lib, name) (void*)GetProcAddress(lib, name)
    #define CLOSE_LIB(lib) FreeLibrary(lib)
#else
    #include <dlfcn.h>
    #include <dirent.h>
    typedef void* LibHandle;
    #define LOAD_LIB(path) dlopen(path, RTLD_LAZY)
    #define GET_FUNC(lib, name) dlsym(lib, name)
    #define CLOSE_LIB(lib) dlclose(lib)
#endif

#ifdef _WIN32
    #include <direct.h>
    #define CHDIR(path) _chdir(path)
    #define GETCWD(buf, size) _getcwd(buf, size)
#else
    #include <unistd.h>
    #define CHDIR(path) chdir(path)
    #define GETCWD(buf, size) getcwd(buf, size)
#endif

#include <strings.h>
#include <string.h>

#ifndef _WIN32
    #ifndef _stricmp
        #define _stricmp(s1, s2) strcasecmp(s1, s2)
    #endif
#endif

#include "ez_def.h"
#include "ez_relation_mgr.h"

/* --- 1. 定義所有 API 的函式指標型態 (Function Pointer Typedefs) --- */

typedef int (*pfn_ez_dbcreate)(ez_pcstr path, const EZ_FIELD_NODE* map);
typedef int (*pfn_ez_dbalter)(const u64 h, ez_pcstr path, EZ_FIELD_NODE* new_map, EZ_MIGRATE_REPORT* report);
typedef int (*pfn_ez_db_reconstruct)(const u64 h, ez_pcstr path, EZ_MIGRATE_REPORT* report);
typedef u64 (*pfn_ez_dbuse)(ez_pcstr path, EZ_MIGRATE_REPORT* report);

typedef int (*pfn_ez_dbclose)(const u64 h);
typedef int (*pfn_ez_dbclose_all)(void);
typedef void (*pfn_ez_db_set_vacumm)(const u64 h, f32 threshold, u32 min_deleted);

/* Group B: Navigation and State */
typedef int (*pfn_ez_dbgotop)(const u64 h);
typedef int (*pfn_ez_dbgobottom)(const u64 h);
typedef int (*pfn_ez_dbskip)(const u64 h, s32 n);
typedef ez_bool (*pfn_ez_db_eof)(const u64 h);
typedef ez_bool (*pfn_ez_db_bof)(const u64 h);
typedef ez_bool (*pfn_ez_db_found)(const u64 h);
typedef s64 (*pfn_ez_db_recno)(const u64 h);
typedef s64 (*pfn_ez_db_lastrec)(const u64 h);
typedef int (*pfn_ez_dbgoto)(const u64 h, u64 recno);
typedef int (*pfn_ez_db_recsiz)(const u64 h);
typedef u32 (*pfn_get_record_size)(const u64 h);
typedef u64 (*pfn_get_current_rec)(const u64 h);

/* Group C: Data Manipulation & Seek */
typedef int (*pfn_ez_dbseek_by_tag_array)(const u64 h, ez_pcstr tag_name, ez_pcvoid* values);
typedef int (*pfn_ez_dbseek_by_tag_id_array)(const u64 h, u32 tag_id, ez_pcvoid* values);
typedef int (*pfn_ez_dblocate)(const u64 h, ez_pcstr fieldname, ez_pcvoid target_value, ez_bool partial_match);

typedef int (*pfn_ez_dbappend)(const u64 h, ez_pcvoid data, u32 rec_count, ez_pstr delim);
typedef int (*pfn_ez_dbrowreplace)(const u64 h, ez_pcvoid data, ez_pcstr delim);
typedef int (*pfn_ez_dbinsert)(const u64 h, ez_pcvoid data, u32 rec_count, ez_pstr delim);
typedef int (*pfn_ez_dbreplace)(const u64 h, ez_pcstr fieldname, ez_pcvoid val);

typedef int (*pfn_ez_get_record)(const u64 h, ez_pvoid buffer, u32 buffer_size, ez_bool include_deleted);
typedef ez_bool (*pfn_ez_dbdeleted)(const u64 h);
typedef int (*pfn_ez_dbdelete)(const u64 h);
typedef int (*pfn_ez_dbpack)(const u64 h, ez_pcstr path);
typedef int (*pfn_ez_dbzap)(u64 handle);
typedef int (*pfn_ez_dbrecall)(const u64 h);
typedef int (*pfn_ez_dbcommit)(const u64 h);

/* Group E & F: Utility, Indexing & Vector */
typedef int (*pfn_ez_db_verify_schema)(EZ_WORKAREA* wa, u32 expected_hash);
typedef int (*pfn_ez_db_get_field_names)(const u64 h, ez_pchar out_buf, u32 buf_size, ez_pcstr delim);
typedef const EZ_FIELD_NODE* (*pfn_ez_dbgetfdt)(const u64 h);
typedef const EZ_TAG_INFO* (*pfn_ez_dbget_tags)(const u64 h);
typedef u64 (*pfn_ez_dbget_delete_count)(const u64 h);

typedef int (*pfn__platform_write_raw)(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len);
typedef int (*pfn_ez_db_mount_index)(const u64 h, ez_pcstr edx_path, u32 slot_id);
typedef int (*pfn_ez_db_get_record_vector)(const u64 h, ez_pvoid out_struct_array, u32* p_count, u32 struct_size, ez_bool strip_str, ez_bool include_deleted);

typedef int (*pfn_ez_dbcreate_index)(const u64 h, ez_pcstr tag_name, ez_pcstr fields_str, ez_bool is_unique);
typedef void (*pfn__internal_build_node)(EZ_TAG_INFO* tag, void* p_rec, ez_pchar p_node);

/* Group G: Observer & Maintenance */
typedef void (*EZ_STATE_OBSERVER)(u32 slot, u32 event, u64 offset, u32 len, ez_pcvoid buffer);
typedef void (*pfn_ez_set_state_observer)(EZ_STATE_OBSERVER cb);
typedef void (*pfn_ez_db_debug_dump_workarea)(const u64 h);
typedef int (*pfn_ez_dbpurge_duplicates)(const u64 h, u32 tag_id, u64 keep_row_id);
typedef int (*pfn_ez_dbextract_duplicates)(const u64 h, u32 tag_id);
typedef void (*pfn_ez_db_dump_record)(const u64 h, ez_pcvoid record_payload);

/* Relation Manager (ERL) Subsystem Function Pointers */
typedef int (*pfn_ez_rl_mgr_init)(void);
typedef int (*pfn_ez_rl_mgr_cleanup)(void);
typedef u64 (*pfn_ez_rl_build_view)(const EZ_RL_VIEW_DESC* desc);
typedef int (*pfn_ez_rl_destroy_view)(const u64 h_rel);
typedef u64 (*pfn_ez_rl_register)(void* rel);
typedef void* (*pfn__ez_get_relation_table)(const u64 h_rel);
typedef int (*pfn_ez_rl_get_record_vector)(void* rel, u8* out_buffer, u32 request_count, u32* actual_count);
typedef int (*pfn_ez_rl_save_view_file)(const EZ_RL_VIEW_DESC* desc, const ez_char* erl_path);
typedef u64 (*pfn_ez_rl_load_view_file)(const ez_char* erl_path, const u64* h_ebf_array, u16 ebf_count);


/* --- 2. 宣告全域函式指標變數結構 (Global Function Pointers Bundle) --- */
typedef struct {
    pfn_ez_dbcreate               ez_dbcreate;
    pfn_ez_dbalter                ez_dbalter;
    pfn_ez_db_reconstruct         ez_db_reconstruct;
    pfn_ez_dbuse                  ez_dbuse;
    pfn_ez_dbclose                ez_dbclose;
    pfn_ez_dbclose_all            ez_dbclose_all;
    pfn_ez_db_set_vacumm          ez_db_set_vacumm;
    
    pfn_ez_dbgotop                ez_dbgotop;
    pfn_ez_dbgobottom             ez_dbgobottom;
    pfn_ez_dbskip                 ez_dbskip;
    pfn_ez_db_eof                 ez_db_eof;
    pfn_ez_db_bof                 ez_db_bof;
    pfn_ez_db_found               ez_db_found;
    pfn_ez_db_recno               ez_db_recno;
    pfn_ez_db_lastrec             ez_db_lastrec;
    pfn_ez_dbgoto                 ez_dbgoto;
    pfn_ez_db_recsiz              ez_db_recsiz;
    pfn_get_record_size           get_record_size;
    pfn_get_current_rec           get_current_rec;

    pfn_ez_dbseek_by_tag_array    ez_dbseek_by_tag_array;
    pfn_ez_dbseek_by_tag_id_array ez_dbseek_by_tag_id_array;
    pfn_ez_dblocate               ez_dblocate;
    pfn_ez_dbappend               ez_dbappend;
    pfn_ez_dbrowreplace           ez_dbrowreplace;
    pfn_ez_dbinsert               ez_dbinsert;
    pfn_ez_dbreplace              ez_dbreplace;
    pfn_ez_get_record             ez_get_record;
    pfn_ez_dbdeleted              ez_dbdeleted;
    pfn_ez_dbdelete               ez_dbdelete;
    pfn_ez_dbpack                 ez_dbpack;
    pfn_ez_dbzap                  ez_dbzap;
    pfn_ez_dbrecall               ez_dbrecall;
    pfn_ez_dbcommit               ez_dbcommit;

    pfn_ez_db_verify_schema       ez_db_verify_schema;
    pfn_ez_db_get_field_names     ez_db_get_field_names;
    pfn_ez_dbgetfdt               ez_dbgetfdt;
    pfn_ez_dbget_tags             ez_dbget_tags;
    pfn_ez_dbget_delete_count     ez_dbget_delete_count;
    pfn__platform_write_raw       _platform_write_raw;
    pfn_ez_db_mount_index         ez_db_mount_index;
    pfn_ez_db_get_record_vector   ez_db_get_record_vector;
    pfn_ez_dbcreate_index         ez_dbcreate_index;
    pfn__internal_build_node      _internal_build_node;

    pfn_ez_set_state_observer     ez_set_state_observer;
    pfn_ez_db_debug_dump_workarea ez_db_debug_dump_workarea;
    pfn_ez_dbpurge_duplicates     ez_dbpurge_duplicates;
    pfn_ez_dbextract_duplicates   ez_dbextract_duplicates;
    pfn_ez_db_dump_record         ez_db_dump_record;

    /* Relation Manager (ERL) Subsystem Pointers */
    pfn_ez_rl_mgr_init            ez_rl_mgr_init;
    pfn_ez_rl_mgr_cleanup         ez_rl_mgr_cleanup;
    pfn_ez_rl_build_view          ez_rl_build_view;
    pfn_ez_rl_destroy_view        ez_rl_destroy_view;
    pfn_ez_rl_register            ez_rl_register;
    pfn__ez_get_relation_table    _ez_get_relation_table;
    pfn_ez_rl_get_record_vector   ez_rl_get_record_vector;
    pfn_ez_rl_save_view_file      ez_rl_save_view_file;
    pfn_ez_rl_load_view_file      ez_rl_load_view_file;
} EzEngineAPI;

/* 宣告全域實例供外部呼叫 */
extern EzEngineAPI ez;

#define MAX_WORK_AREAS 16

typedef struct {
    int index;                      // 槽位編號 (1 ~ 16)
    unsigned long long handle;      // 引擎回傳的 DB Handle
    char filename[256];             // EBF 檔案名稱
} WorkAreaSlot;
