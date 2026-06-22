#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <ctype.h>
#include "ez_def.h"   /* Contains physical status codes and EZ_STATUS definitions */

/* --- [1] DLL Export and Cross-Platform Definitions --- */
#ifdef _WIN32
    #ifdef EZ_ENGINE_EXPORTS
        #define EZ_API __declspec(dllexport)
    #else
        #define EZ_API __declspec(dllimport)
    #endif

    /**
     * External WorkArea Access
     * Exposes the global WorkArea array to external modules when not in the core C file.
     */
    #ifndef EZ_ENGINE_CORE_C
        //extern EZ_WORKAREA g_workareas[16];
        extern EZ_WORKAREA *g_workareas;
        //extern u32 g_current_area;
    #endif
#else
    #define EZ_API 
#endif

/**
 * Group A: Initialization, WorkArea, and File Management
 */

EZ_API s32 ez_io_init(s32 forced_mode);

/* --- [3] Core API Collection --- */
EZ_API extern s32 g_io_final_mode;

/**
 * EZ_IO_CHECK_READY
 * Physical defense macro: Blocks any API call if the engine is not healthy.
 */
#define EZ_IO_CHECK_READY() { \
    if (g_io_final_mode < 0) { \
        return (g_io_final_mode == -2) ? EZ_ERR_IO_FATAL : EZ_ERR_IO_INIT; \
    } \
}

/* instant mode to create whole storage */
EZ_API EZ_STATUS ez_createstorage(EZ_FIELD_NODE* map);

/* Unified Creation: Synchronously builds EBF (4K Header) and default EDX (row_id index) */
EZ_API EZ_STATUS ez_dbcreate(ez_pcstr path, EZ_FIELD_NODE* map);

/* Schema Evolution: Alters table structure and migrates data to a new map definition */
EZ_API EZ_STATUS ez_dbalter(u64 h, ez_pcstr path, EZ_FIELD_NODE* new_map, EZ_MIGRATE_REPORT* report);

/* Recovery: Reconstructs database headers and indexes from existing data files */
EZ_API EZ_STATUS ez_db_reconstruct(u64 h, ez_pcstr path, EZ_MIGRATE_REPORT* report);

/* Catch Mechanism: Opens a file and loads FDT into WorkArea for self-describing metadata */
EZ_API u64 ez_dbuse(ez_pcstr path, EZ_MIGRATE_REPORT* report);

/* Cleanup and Context Management */
EZ_API EZ_STATUS ez_dbclose(u64 h);
EZ_API EZ_STATUS ez_dbclose_all(ez_void);
// EZ_API EZ_STATUS ez_dbselect(u64 h);             // deprecated  
EZ_API EZ_STATUS ez_dbsetorder(u64 h, s32 order); // deprecated

/**
 * Group B: Navigation and State (Clipper Semantics)
 */
EZ_API EZ_STATUS ez_dbgotop(u64 h);
EZ_API EZ_STATUS ez_dbgobottom(u64 h);
EZ_API EZ_STATUS ez_dbskip(u64 h, s32 n);
EZ_API ez_bool   ez_db_eof(u64 h);        
EZ_API ez_bool   ez_db_bof(u64 h);
EZ_API ez_bool   ez_db_found(u64 h);      
EZ_API s64       ez_db_recno(u64 h);      
EZ_API s64       ez_db_lastrec(u64 h);    
EZ_API EZ_STATUS ez_dbgoto(u64 h, u64 recno);
EZ_API EZ_STATUS ez_db_recsiz(u64 h);

/**
 * Group C: Data Manipulation (128B Physical Protection & Atomicity)
 */

/* 64-bit Hash Search: Aligns with RowID or Hash Key in hidden headers */
//EZ_API EZ_STATUS ez_dbseek(u64 h, ez_pcstr key);

/** * Robust Seek API: 
 * Supports atomic searches, automatically handles SetOrder and index key building.
 * Corrects WorkArea order state automatically if mismatched.
 */
EZ_API EZ_STATUS ez_dbseek_by_tag(u64 h, ez_pcstr tag_name, ...);
EZ_API EZ_STATUS ez_dbseek_by_tag_id(u64 h, u32 tag_id, ...);

/* Array-based Seek versions specifically for FFI/Flutter integration */
EZ_API EZ_STATUS ez_dbseek_by_tag_array(u64 h, ez_pcstr tag_name, ez_pcvoid* values);
EZ_API EZ_STATUS ez_dbseek_by_tag_id_array(u64 h, u32 tag_id, ez_pcvoid* values);

/* locate field value not applied index */
EZ_API EZ_STATUS ez_dblocate(u64 h, ez_pcstr fieldname, ez_pcvoid target_value, ez_bool partial_match);

/** * Modern Record Handling:
 * Replaces the old Clipper style (Append -> Update) with direct, atomic data insertion.
 */
EZ_API EZ_STATUS ez_dbappend(u64 h, ez_pcvoid data, u32 rec_count, ez_pstr delim);
EZ_API EZ_STATUS ez_dbrowreplace(u64 h, ez_pcvoid data, ez_pcstr delim);
EZ_API EZ_STATUS ez_dbinsert(u64 h, ez_pcvoid data, u32 rec_count, ez_pstr delim);

/* Field-level isolation: Automatically finds offset by field name and updates */
EZ_API EZ_STATUS ez_dbreplace(u64 h, ez_pcstr fieldname, ez_pcvoid val);

/* Low-level Record Access */
EZ_API EZ_STATUS ez_get_record(u64 h, ez_pvoid buffer, u32 buffer_size, ez_bool include_deleted);
EZ_API ez_bool   ez_dbdeleted(u64 h);
EZ_API EZ_STATUS ez_dbdelete(u64 h);
EZ_API EZ_STATUS ez_dbpack(u64 h, ez_pcstr);
EZ_API EZ_STATUS ez_dbcommit(u64 h);           

/**
 * Group D: Batch Data Delivery (dba.c Core)
 */
EZ_API EZ_STATUS ez_dbget_batch_alloc(u64 h, EZ_RESULT_SET* out_set, ez_pcvoid key);
EZ_API ez_void   ez_free_result(EZ_RESULT_SET* set);

/**
 * Group E: Utility and Security Defense
 */
EZ_API f64       ez_core_get_progress(ez_void);
EZ_API EZ_STATUS ez_db_verify_schema(EZ_WORKAREA* wa, u32 expected_hash);

/**
 * Group F: Cross-Platform I/O and Tools
 */

/* Platform Unity: Safe block-based reading */
EZ_API EZ_STATUS _platform_read_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buffer, u32 len);

/* Hash Utilities and FDT Mapping */
EZ_API u64 ez_util_compute_hash(EZ_WORKAREA* wa, ez_pcvoid data, u32 len);
EZ_API ez_void ez_util_pad_blank(u8* str, u32 len);
EZ_API EZ_STATUS ez_util_file_replace(ez_pcstr path, ez_pcstr tmp_path);

/* Low-level Raw Write Access */
EZ_API EZ_STATUS _platform_write_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buf, u32 len);

/* Indexing and Vectorized Access */
EZ_API EZ_STATUS ez_db_mount_index(u64 h, ez_pcstr edx_path, u32 slot_id);
EZ_API EZ_STATUS ez_db_get_record_vector(u64 h, ez_pvoid out_struct_array, u32* p_count, u32 struct_size, ez_bool strip_str);

/* Security Handshake (Metadata validation) */
EZ_API EZ_STATUS ez_handshake_verify(ez_pcstr data_file);
EZ_API EZ_STATUS ez_handshake_generate(ez_pcstr data_file);

/* Index Management */
EZ_API EZ_STATUS ez_dbcreate_index(u64 h, ez_pcstr tag_name, ez_pcstr fields_str);
EZ_API void _internal_build_node(EZ_TAG_INFO* tag, EZ_RECORD* p_rec, ez_pchar p_node);

/**
 * Group G: Event Observation and State Monitoring
 * Designed for real-time monitoring of I/O events in high-concurrency environments.
 */

typedef enum {
    EZ_EV_READ_COMPLETE  = 1,
    EZ_EV_WRITE_COMPLETE = 2
} EZ_EVENT_TYPE;

/** * Observer Callback Signature
 * @param slot: 0-15 (WorkArea ID)
 * @param event: Type of I/O event
 * @param offset: Absolute physical address of the operation
 * @param len: Absolute physical length of the operation
 * @param buffer: Ensure that the callback cannot modify the buffer at the language level.
 */ 
typedef void (*EZ_STATE_OBSERVER)(u32 slot, u32 event, u64 offset, u32 len, ez_pcvoid buffer);
//typedef void (*EZ_STATE_OBSERVER)(u32 idx_work_area, u32 event, u32 _slotidx);

/* Attach the global state observer */
EZ_API void ez_set_state_observer(EZ_STATE_OBSERVER cb);
EZ_API void ez_db_debug_dump_workarea(u64 h);

EZ_API EZ_STATUS ez_dbpurge_duplicates(u64 h, u32 tag_id, u64 keep_row_id);
EZ_API EZ_STATUS ez_dbextract_duplicates(u64 h, u32 tag_id);
EZ_API void ez_db_dump_record(u64 h, ez_pcvoid record_payload);
