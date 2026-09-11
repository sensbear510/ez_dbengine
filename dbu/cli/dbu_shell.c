#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "ez_engine_loader.h"

// --- ANSI 色彩定義 ---
#define ANSI_RESET        "\033[0m"
#define ANSI_BOLD         "\033[1m"
#define ANSI_REVERSE      "\033[7m"

#define ANSI_FG_GREEN     "\033[32m"
#define ANSI_FG_CYAN      "\033[36m"
#define ANSI_FG_RED       "\033[31m"
#define ANSI_FG_WHITE     "\033[37m"

#define ANSI_BG_RED       "\033[41m"

// 開啟 Windows 終端機 VT100/ANSI 模式
static void enable_ansi_support(void) {
#ifdef _WIN32
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD dwMode = 0;
    if (GetConsoleMode(hOut, &dwMode)) {
        SetConsoleMode(hOut, dwMode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
#endif
}

// 輔助函式：計算字串在 Terminal 上的「視覺顯示寬度」（ASCII 算 1，繁體中文/UTF-8 算 2）
static int get_display_width(const char *str) {
    int width = 0;
    while (*str) {
        unsigned char c = (unsigned char)*str;
        if (c < 0x80) {
            width += 1;
            str += 1;
        } else if ((c & 0xE0) == 0xC0) {
            width += 1;
            str += 2;
        } else if ((c & 0xF0) == 0xE0) {
            width += 2;
            str += 3;
        } else if ((c & 0xF8) == 0xF0) {
            width += 2;
            str += 4;
        } else {
            str++;
        }
    }
    return width;
}

// 定義全域的 ez 引擎 API 實例
EzEngineAPI ez;

// 全域引擎控制代碼與狀態
LibHandle g_engine_lib = NULL;


static WorkAreaSlot g_work_areas[MAX_WORK_AREAS];
static int g_current_slot = -1;     // 目前選中的槽位索引 (-1 代表無)

// --- 2. 統一載入所有函式指標的函式 ---
void load_ez_engine_symbols(LibHandle lib) {
    if (!lib) return;

    ez.ez_db_create              = (pfn_ez_db_create)GET_FUNC(lib, "ez_db_create");
    ez.ez_db_alter               = (pfn_ez_db_alter)GET_FUNC(lib, "ez_db_alter");
    ez.ez_db_reconstruct         = (pfn_ez_db_reconstruct)GET_FUNC(lib, "ez_db_reconstruct");
    ez.ez_db_use                 = (pfn_ez_db_use)GET_FUNC(lib, "ez_db_use");
    ez.ez_db_open                = (pfn_ez_db_open)GET_FUNC(lib, "ez_db_open");
    ez.ez_db_close               = (pfn_ez_db_close)GET_FUNC(lib, "ez_db_close");
    ez.ez_db_close_all           = (pfn_ez_db_close_all)GET_FUNC(lib, "ez_db_close_all");
    ez.ez_db_set_vacuum          = (pfn_ez_db_set_vacuum)GET_FUNC(lib, "ez_db_set_vacuum");
    ez.ez_db_get_name_from_path  = (pfn_ez_db_get_name_from_path)GET_FUNC(lib, "ez_db_get_name_from_path");

    ez.ez_db_gotop               = (pfn_ez_db_gotop)GET_FUNC(lib, "ez_db_gotop");
    ez.ez_db_gobottom            = (pfn_ez_db_gobottom)GET_FUNC(lib, "ez_db_gobottom");
    ez.ez_db_skip                = (pfn_ez_db_skip)GET_FUNC(lib, "ez_db_skip");
    ez.ez_db_is_eof              = (pfn_ez_db_is_eof)GET_FUNC(lib, "ez_db_is_eof");
    ez.ez_db_is_bof              = (pfn_ez_db_is_bof)GET_FUNC(lib, "ez_db_is_bof");
    ez.ez_db_is_found            = (pfn_ez_db_is_found)GET_FUNC(lib, "ez_db_is_found");
    ez.ez_db_recno               = (pfn_ez_db_recno)GET_FUNC(lib, "ez_db_recno");
    ez.ez_db_lastrec             = (pfn_ez_db_lastrec)GET_FUNC(lib, "ez_db_lastrec");
    ez.ez_db_goto                = (pfn_ez_db_goto)GET_FUNC(lib, "ez_db_goto");
    ez.ez_db_recsize             = (pfn_ez_db_recsize)GET_FUNC(lib, "ez_db_recsize");
    ez.ez_db_record_count        = (pfn_ez_db_record_count)GET_FUNC(lib, "ez_db_record_count");

    ez.ez_db_seek_by_tag         = (pfn_ez_db_seek_by_tag)GET_FUNC(lib, "ez_db_seek_by_tag");
    ez.ez_db_seek_by_tag_id      = (pfn_ez_db_seek_by_tag_id)GET_FUNC(lib, "ez_db_seek_by_tag_id");
    ez.ez_db_seek_by_tag_array   = (pfn_ez_db_seek_by_tag_array)GET_FUNC(lib, "ez_db_seek_by_tag_array");
    ez.ez_db_seek_by_tag_id_array = (pfn_ez_db_seek_by_tag_id_array)GET_FUNC(lib, "ez_db_seek_by_tag_id_array");
    ez.ez_db_locate              = (pfn_ez_db_locate)GET_FUNC(lib, "ez_db_locate");
    ez.ez_db_append              = (pfn_ez_db_append)GET_FUNC(lib, "ez_db_append");
    ez.ez_db_row_replace         = (pfn_ez_db_row_replace)GET_FUNC(lib, "ez_db_row_replace");
    ez.ez_db_insert              = (pfn_ez_db_insert)GET_FUNC(lib, "ez_db_insert");
    ez.ez_db_replace             = (pfn_ez_db_replace)GET_FUNC(lib, "ez_db_replace");
    ez.ez_db_get_record          = (pfn_ez_db_get_record)GET_FUNC(lib, "ez_db_get_record");
    ez.ez_db_is_deleted          = (pfn_ez_db_is_deleted)GET_FUNC(lib, "ez_db_is_deleted");
    ez.ez_db_delete              = (pfn_ez_db_delete)GET_FUNC(lib, "ez_db_delete");
    ez.ez_db_pack                = (pfn_ez_db_pack)GET_FUNC(lib, "ez_db_pack");
    ez.ez_db_zap                 = (pfn_ez_db_zap)GET_FUNC(lib, "ez_db_zap");
    ez.ez_db_recall              = (pfn_ez_db_recall)GET_FUNC(lib, "ez_db_recall");
    ez.ez_db_commit              = (pfn_ez_db_commit)GET_FUNC(lib, "ez_db_commit");
    ez.ez_db_get_blob_data       = (pfn_ez_db_get_blob_data)GET_FUNC(lib, "ez_db_get_blob_data");

    ez.ez_db_get_field_names     = (pfn_ez_db_get_field_names)GET_FUNC(lib, "ez_db_get_field_names");
    ez.ez_db_get_fdt             = (pfn_ez_db_get_fdt)GET_FUNC(lib, "ez_db_get_fdt");
    ez.ez_db_get_tags            = (pfn_ez_db_get_tags)GET_FUNC(lib, "ez_db_get_tags");
    ez.ez_db_get_delete_count    = (pfn_ez_db_get_delete_count)GET_FUNC(lib, "ez_db_get_delete_count");
    ez._platform_write_raw       = (pfn__platform_write_raw)GET_FUNC(lib, "_platform_write_raw");
    ez.ez_db_mount_index         = (pfn_ez_db_mount_index)GET_FUNC(lib, "ez_db_mount_index");
    ez.ez_db_get_record_vector   = (pfn_ez_db_get_record_vector)GET_FUNC(lib, "ez_db_get_record_vector");
    ez.ez_db_create_index        = (pfn_ez_db_create_index)GET_FUNC(lib, "ez_db_create_index");
    ez._internal_build_node      = (pfn__internal_build_node)GET_FUNC(lib, "_internal_build_node");

    ez.ez_set_state_observer     = (pfn_ez_set_state_observer)GET_FUNC(lib, "ez_set_state_observer");
    ez.ez_db_dump_workarea       = (pfn_ez_db_dump_workarea)GET_FUNC(lib, "ez_db_dump_workarea");
    ez.ez_db_purge_duplicates    = (pfn_ez_db_purge_duplicates)GET_FUNC(lib, "ez_db_purge_duplicates");
    ez.ez_db_extract_duplicates  = (pfn_ez_db_extract_duplicates)GET_FUNC(lib, "ez_db_extract_duplicates");
    ez.ez_db_dump_record         = (pfn_ez_db_dump_record)GET_FUNC(lib, "ez_db_dump_record");

    // ERL Relation View 相關 API 繫結
    ez.ez_rl_mgr_init            = (pfn_ez_rl_mgr_init)GET_FUNC(lib, "ez_rl_mgr_init");
    ez.ez_rl_mgr_cleanup         = (pfn_ez_rl_mgr_cleanup)GET_FUNC(lib, "ez_rl_mgr_cleanup");
    ez.ez_rl_build_view          = (pfn_ez_rl_build_view)GET_FUNC(lib, "ez_rl_build_view");
    ez.ez_rl_destroy_view        = (pfn_ez_rl_destroy_view)GET_FUNC(lib, "ez_rl_destroy_view");
    ez.ez_rl_register            = (pfn_ez_rl_register)GET_FUNC(lib, "ez_rl_register");
    ez._ez_get_relation_table    = (pfn__ez_get_relation_table)GET_FUNC(lib, "_ez_get_relation_table");
    ez.ez_rl_get_record_vector   = (pfn_ez_rl_get_record_vector)GET_FUNC(lib, "ez_rl_get_record_vector");
    ez.ez_rl_save_view_file      = (pfn_ez_rl_save_view_file)GET_FUNC(lib, "ez_rl_save_view_file");
    ez.ez_rl_load_view_file      = (pfn_ez_rl_load_view_file)GET_FUNC(lib, "ez_rl_load_view_file");
}

// --- 3. 命令處理函式指標型態與對應表 ---
typedef int (*CmdHandler)(int argc, char* argv[]);

typedef struct {
    const char* cmd_name;
    CmdHandler handler;
    const char* help_msg;
} CommandEntry;

extern CommandEntry g_cmd_table[];

// --- 4. 各個指令的實際處理邏輯 ---

int cmd_use(int argc, char* argv[]) {
    if (argc < 2) {
        printf("\n  [Error] Missing argument.\n");
        printf("    -> Usage: USE <filename.ebf>\n\n");
        return -1;
    }

    if (!ez.ez_db_open && !ez.ez_db_use) {
        printf("\n  [Error] Engine API 'ez_db_open/ez_db_use' not loaded.\n\n");
        return -1;
    }

    for (int i = 0; i < MAX_WORK_AREAS; i++) {
        if (g_work_areas[i].handle != 0 && _stricmp(g_work_areas[i].filename, argv[1]) == 0) {
            g_current_slot = i;
            printf("\n  [Notice] Database '%s' is already open.\n", argv[1]);
            printf("    -> Switched to existing Id [%d]\n\n", g_work_areas[i].index);
            return 0;
        }
    }

    int target_slot = -1;
    for (int i = 0; i < MAX_WORK_AREAS; i++) {
        if (g_work_areas[i].handle == 0) {
            target_slot = i;
            break;
        }
    }

    if (target_slot == -1) {
        printf("\n  [Error] Maximum active databases reached (%d limit).\n\n", MAX_WORK_AREAS);
        return -1;
    }

    unsigned long long h = ez.ez_db_open ? ez.ez_db_open(argv[1], NULL) : ez.ez_db_use(argv[1], NULL);
    if (h != 0) {
        g_work_areas[target_slot].index = target_slot + 1;
        g_work_areas[target_slot].handle = h;
        strncpy(g_work_areas[target_slot].filename, argv[1], sizeof(g_work_areas[target_slot].filename) - 1);
        g_current_slot = target_slot;

        printf("\n  [Success] Database opened successfully.\n");
        printf("  +------------------------------------------+\n");
        printf("  | Id       : [%-2d]                          |\n", g_work_areas[target_slot].index);
        printf("  | Filename : %-29s |\n", g_work_areas[target_slot].filename);
        printf("  | Handle   : 0x%016llX            |\n", (unsigned long long)h);
        printf("  +------------------------------------------+\n\n");

    } else {
        printf("\n  [Error] Failed to open database '%s'\n\n", argv[1]);
    }
    return 0;
}

int cmd_select(int argc, char* argv[]) {
    if (argc < 2) {
        printf("\n  [Error] Missing argument.\n");
        printf("    -> Usage: SELECT <id | filename.ebf>\n\n");
        return -1;
    }

    int found_slot = -1;

    if (isdigit((unsigned char)argv[1][0])) {
        int target_idx = atoi(argv[1]);
        for (int i = 0; i < MAX_WORK_AREAS; i++) {
            if (g_work_areas[i].handle != 0 && g_work_areas[i].index == target_idx) {
                found_slot = i;
                break;
            }
        }
    } else {
        for (int i = 0; i < MAX_WORK_AREAS; i++) {
            if (g_work_areas[i].handle != 0 && _stricmp(g_work_areas[i].filename, argv[1]) == 0) {
                found_slot = i;
                break;
            }
        }
    }

    if (found_slot != -1) {
        g_current_slot = found_slot;
        printf("\n  [Success] Switched active work area:\n");
        printf("    +------------------------------------------+\n");
        printf("    | Id       : [%-2d]                          |\n", g_work_areas[found_slot].index);
        printf("    | Filename : %-29s |\n", g_work_areas[found_slot].filename);
        printf("    +------------------------------------------+\n\n");
    } else {
        printf("\n  [Error] Database '%s' not found in active work areas. Use 'USE' first.\n\n", argv[1]);
    }
    return 0;
}

int cmd_close(int argc, char* argv[]) {
    int target_slot = -1;
    if (argc < 2) {
        if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
            printf("\n  [Error] Missing argument or no active database selected.\n");
            printf("    -> Usage: CLOSE <id | filename.ebf> or simply CLOSE\n\n");
            return -1;
        }
        target_slot = g_current_slot;
    } else {
        if (isdigit((unsigned char)argv[1][0])) {
            int target_idx = atoi(argv[1]);
            for (int i = 0; i < MAX_WORK_AREAS; i++) {
                if (g_work_areas[i].handle != 0 && g_work_areas[i].index == target_idx) {
                    target_slot = i;
                    break;
                }
            }
        } else {
            for (int i = 0; i < MAX_WORK_AREAS; i++) {
                if (g_work_areas[i].handle != 0 && _stricmp(g_work_areas[i].filename, argv[1]) == 0) {
                    target_slot = i;
                    break;
                }
            }
        }
    }

    if (target_slot == -1 || g_work_areas[target_slot].handle == 0) {
        printf("\n  [Error] Specified database not found in active work areas.\n\n");
        return -1;
    }

    if (ez.ez_db_close) {
        ez.ez_db_close(g_work_areas[target_slot].handle);
    }

    printf("\n  [Success] Closed database:\n");
    printf("    | Id       : [%-2d]\n", g_work_areas[target_slot].index);
    printf("    | Filename : %s\n\n", g_work_areas[target_slot].filename);

    g_work_areas[target_slot].handle = 0;
    g_work_areas[target_slot].index = 0;
    g_work_areas[target_slot].filename[0] = '\0';

    if (g_current_slot == target_slot) {
        g_current_slot = -1;
        for (int i = 0; i < MAX_WORK_AREAS; i++) {
            if (g_work_areas[i].handle != 0) {
                g_current_slot = i;
                break;
            }
        }
    }
    return 0;
}

int cmd_replace(int argc, char* argv[]) {
    if (argc < 3) {
        printf("\n  [Error] Missing arguments.\n");
        printf("    -> Usage: REPLACE <field_name> <value> [row_id]\n");
        printf("    -> Example: REPLACE name \"NewName\"\n\n");
        return -1;
    }
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    if (!ez.ez_db_replace) {
        printf("\n  [Error] Engine API 'ez_db_replace' not loaded.\n\n");
        return -1;
    }

    const char* field_name = argv[1];
    const char* val = argv[2];

    unsigned long long h = g_work_areas[g_current_slot].handle;
    u64 target_row = (argc >= 4) ? (u64)strtoull(argv[3], NULL, 10) : (u64)ez.ez_db_recno(h, 0, NULL);
    
    if (target_row == 0) {
        printf("\n  [Error] Invalid record pointer for REPLACE.\n\n");
        return -1;
    }

    EZ_STATUS st = ez.ez_db_replace(h, target_row, field_name, val);

    if (st == EZ_SUCCESS) {
        printf("\n  [Success] Field '%s' replaced successfully at RowID %llu.\n\n", field_name, (unsigned long long)target_row);
    } else {
        printf("\n  [Error] Failed to replace field. Error code: %d\n\n", (int)st);
    }
    return 0;
}

int cmd_rowreplace(int argc, char* argv[]) {
    if (argc < 2) {
        printf("\n  [Error] Missing argument.\n");
        printf("    -> Usage: ROWREPLACE <comma_separated_values> [row_id]\n");
        printf("    -> Example: ROWREPLACE \"0051,元大中型100,59722\"\n\n");
        return -1;
    }
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    if (!ez.ez_db_row_replace) {
        printf("\n  [Error] Engine API 'ez_db_row_replace' not loaded.\n\n");
        return -1;
    }

    unsigned long long h = g_work_areas[g_current_slot].handle;
    u64 target_row = (argc >= 3) ? (u64)strtoull(argv[2], NULL, 10) : (u64)ez.ez_db_recno(h, 0, NULL);
    
    if (target_row == 0) {
        printf("\n  [Error] Invalid record pointer for ROWREPLACE.\n\n");
        return -1;
    }

    u32 rec_size = ez.ez_db_recsize ? ez.ez_db_recsize(h) : 1024;
    u8* row_buf = (u8*)calloc(1, rec_size);
    if (!row_buf) {
        printf("\n  [Error] Memory allocation failed.\n\n");
        return -1;
    }

    strncpy((char*)row_buf, argv[1], rec_size - 1);

    EZ_STATUS st = ez.ez_db_row_replace(h, target_row, row_buf, ",");
    free(row_buf);

    if (st == EZ_SUCCESS) {
        printf("\n  [Success] Row replaced successfully at RowID %llu.\n\n", (unsigned long long)target_row);
    } else {
        printf("\n  [Error] Failed to replace row. Error code: %d\n\n", (int)st);
    }
    return 0;
}

int cmd_create_table(int argc, char* argv[]) {
    if (argc < 3) {
        printf("\n  [Error] Missing arguments.\n");
        printf("    -> Usage: CREATE TABLE <filename.ebf> (<col_name type(len), ...>)\n");
        printf("    -> Example: CREATE TABLE test.ebf (id N(8), name C(20))\n\n");
        return -1;
    }

    if (!ez.ez_db_create) {
        printf("\n  [Error] Engine API 'ez_db_create' not loaded.\n\n");
        return -1;
    }

    const char* filename = argv[1];

    char full_args[1024] = {0};
    for (int i = 2; i < argc; i++) {
        strcat(full_args, argv[i]);
        if (i < argc - 1) strcat(full_args, " ");
    }

    char* start = strchr(full_args, '(');
    char* end = strrchr(full_args, ')');
    if (start && end && end > start) {
        *end = '\0';
        start++;
    } else {
        start = full_args;
    }

    EZ_FIELD_NODE map[EZ_MAX_FDT_NODES];
    memset(map, 0, sizeof(EZ_FIELD_NODE) * EZ_MAX_FDT_NODES);

    char* context = NULL;
    char* token = strtok_s(start, ",", &context);
    int f_idx = 0;

    while (token && f_idx < EZ_MAX_FDT_NODES - 1) {
        while (*token == ' ' || *token == '\t') token++;

        char col_name[64] = {0};
        char type_char = 'C';
        int length = 10;
        int decimals = 0;

        // 支援 "dept_id C(4)" 或 "amount N(12,2)" 或 "dept_id:C:4"
        if (sscanf(token, "%s %c(%d,%d)", col_name, &type_char, &length, &decimals) == 4) {
            // 匹配到帶小數點的 N(12,2)
        } else if (sscanf(token, "%s %c(%d)", col_name, &type_char, &length) >= 3) {
            decimals = 0;
        } else {
            char* sub_ctx = NULL;
            char* n = strtok_s(token, ":", &sub_ctx);
            char* t = strtok_s(NULL, ":", &sub_ctx);
            char* l = strtok_s(NULL, ":", &sub_ctx);
            if (n && t && l) {
                strncpy(col_name, n, sizeof(col_name) - 1);
                type_char = t[0];
                length = atoi(l);
            }
        }

        if (col_name[0] != '\0') {
            strncpy((char*)map[f_idx].name, col_name, sizeof(map[f_idx].name) - 1);
            map[f_idx].name[sizeof(map[f_idx].name) - 1] = '\0';
            map[f_idx].type = (u8)toupper((unsigned char)type_char);
            map[f_idx].len = (u32)length;
            map[f_idx].dec = (u8)decimals;
            // 💡 遵循前面的討論：storage 與 offset 由引擎 verify_fdt() 自動審查與推算！
            map[f_idx].storage = 0;
            map[f_idx].offset = 0;
            f_idx++;
        }

        token = strtok_s(NULL, ",", &context);
    }

    // 呼叫引擎建立資料庫檔案
    EZ_STATUS st = ez.ez_db_create(filename, map);
    if (st == EZ_SUCCESS) {
        printf("\n  [Success] Table '%s' created successfully.\n\n", filename);
    } else {
        printf("\n  [Error] Failed to create table. Error code: %d\n\n", (int)st);
    }
    return 0;
}

int cmd_alter_table(int argc, char* argv[]) {
    if (argc < 3) {
        printf("\n  [Error] Missing arguments.\n");
        printf("    -> Usage: ALTER TABLE <filename.ebf> (<new_columns...>)\n\n");
        return -1;
    }
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected. Use 'USE' or 'SELECT' first.\n\n");
        return -1;
    }
    if (!ez.ez_db_alter) {
        printf("\n  [Error] Engine API 'ez_db_alter' not loaded.\n\n");
        return -1;
    }

    const char* filename = argv[1];

    char full_args[1024] = {0};
    for (int i = 2; i < argc; i++) {
        strcat(full_args, argv[i]);
        if (i < argc - 1) strcat(full_args, " ");
    }

    char* start = strchr(full_args, '(');
    char* end = strrchr(full_args, ')');
    if (start && end && end > start) {
        *end = '\0';
        start++;
    } else {
        start = full_args;
    }

    EZ_FIELD_NODE map[EZ_MAX_FDT_NODES];
    memset(map, 0, sizeof(EZ_FIELD_NODE) * EZ_MAX_FDT_NODES);

    char* context = NULL;
    char* token = strtok_s(start, ",", &context);
    int f_idx = 0;

    while (token && f_idx < EZ_MAX_FDT_NODES - 1) {
        while (*token == ' ') token++;

        char col_name[64] = {0};
        char type_char = 'C';
        int length = 10;
        int decimals = 0;

        if (sscanf(token, "%s %c(%d)", col_name, &type_char, &length) >= 2 ||
            sscanf(token, "%s %c(%d,%d)", col_name, &type_char, &length, &decimals) >= 3) {
        } else {
            char* sub_ctx = NULL;
            char* n = strtok_s(token, ":", &sub_ctx);
            char* t = strtok_s(NULL, ":", &sub_ctx);
            char* l = strtok_s(NULL, ":", &sub_ctx);
            if (n && t && l) {
                strcpy(col_name, n);
                type_char = t[0];
                length = atoi(l);
            }
        }

        if (col_name[0] != '\0') {
            strncpy((char*)map[f_idx].name, col_name, sizeof(map[f_idx].name) - 1);
            map[f_idx].name[sizeof(map[f_idx].name) - 1] = '\0';
            map[f_idx].type = (u8)toupper((unsigned char)type_char);
            map[f_idx].len = (u32)length;
            map[f_idx].dec = (u8)decimals;
            f_idx++;
        }

        token = strtok_s(NULL, ",", &context);
    }

    unsigned long long h = g_work_areas[g_current_slot].handle;
    EZ_MIGRATE_REPORT report;
    memset(&report, 0, sizeof(EZ_MIGRATE_REPORT));
    EZ_STATUS st = ez.ez_db_alter(h, filename, map, &report);

    if (st == EZ_SUCCESS) {
        printf("\n  [Success] Table schema altered successfully.\n\n");
    } else {
        printf("\n  [Error] Failed to alter table. Error code: %d\n\n", (int)st);
    }
    return 0;
}

int cmd_create_index_sql(int argc, char* argv[]) {
    if (argc < 4) {
        printf("\n  [Error] Missing arguments.\n");
        printf("    -> Usage: CREATE INDEX <tag_name> ON <table_or_col> (<fields>) [UNIQUE]\n");
        printf("    -> Example: CREATE INDEX idx_code ON test (code) UNIQUE\n\n");
        return -1;
    }
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    if (!ez.ez_db_create_index) {
        printf("\n  [Error] Engine API 'ez_db_create_index' not loaded.\n\n");
        return -1;
    }

    const char* tag_name = argv[1];
    char fields_str[256] = {0};
    ez_bool is_unique = ez_false;

    for (int i = 2; i < argc; i++) {
        if (_stricmp(argv[i], "UNIQUE") == 0) {
            is_unique = ez_true;
        } else {
            char* start = strchr(argv[i], '(');
            char* end = strrchr(argv[i], ')');
            if (start && end && end > start) {
                *end = '\0';
                start++;
                strcpy(fields_str, start);
            } else if (!strchr(argv[i], '(') && !strchr(argv[i], ')') && _stricmp(argv[i], "ON") != 0) {
                if (fields_str[0] == '\0') strcpy(fields_str, argv[i]);
            }
        }
    }

    if (fields_str[0] == '\0') {
        strcpy(fields_str, argv[2]);
    }

    unsigned long long h = g_work_areas[g_current_slot].handle;
    EZ_STATUS st = ez.ez_db_create_index(h, tag_name, fields_str, is_unique);

    if (st == EZ_SUCCESS) {
        printf("\n  [Success] Index '%s' created successfully.\n\n", tag_name);
    } else {
        printf("\n  [Error] Failed to create index. Error code: %d\n\n", (int)st);
    }
    return 0;
}

// --- 導航與狀態查詢指令 ---

int cmd_top(int argc, char* argv[]) {
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    const char* tag_name = (argc >= 2) ? argv[1] : NULL;
    if (ez.ez_db_gotop(g_work_areas[g_current_slot].handle, 0, tag_name) == 0) {
        printf("\n  [Success] Moved to TOP (RecNo: %lld)\n\n", (long long)ez.ez_db_recno(g_work_areas[g_current_slot].handle, 0, tag_name));
    } else {
        printf("\n  [Error] Failed to move top or table is empty.\n\n");
    }
    return 0;
}

int cmd_bottom(int argc, char* argv[]) {
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    const char* tag_name = (argc >= 2) ? argv[1] : NULL;
    if (ez.ez_db_gobottom(g_work_areas[g_current_slot].handle, 0, tag_name) == 0) {
        printf("\n  [Success] Moved to BOTTOM (RecNo: %lld)\n\n", (long long)ez.ez_db_recno(g_work_areas[g_current_slot].handle, 0, tag_name));
    } else {
        printf("\n  [Error] Failed to move bottom or table is empty.\n\n");
    }
    return 0;
}

int cmd_skip(int argc, char* argv[]) {
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    int n = 1;
    const char* tag_name = NULL;

    if (argc >= 2) {
        n = atoi(argv[1]);
    }
    if (argc >= 3) {
        tag_name = argv[2];
    }

    ez.ez_db_skip(g_work_areas[g_current_slot].handle, 0, tag_name, n);
    printf("\n  [Success] Skipped %d record(s). Current RecNo: %lld (EOF: %s)\n\n", 
           n, 
           (long long)ez.ez_db_recno(g_work_areas[g_current_slot].handle, 0, tag_name),
           ez.ez_db_is_eof(g_work_areas[g_current_slot].handle, 0, tag_name) ? "true" : "false");
    return 0;
}

int cmd_goto(int argc, char* argv[]) {
    if (argc < 2) {
        printf("\n  [Error] Missing argument. Usage: GOTO <recno> [tag_name]\n\n");
        return -1;
    }
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    unsigned long long recno = (unsigned long long)strtoull(argv[1], NULL, 10);
    const char* tag_name = (argc >= 3) ? argv[2] : NULL;

    if (ez.ez_db_goto(g_work_areas[g_current_slot].handle, 0, tag_name, recno) == 0) {
        printf("\n  [Success] Jumped to record number %llu\n\n", recno);
    } else {
        printf("\n  [Error] Failed to jump to record %llu\n\n", recno);
    }
    return 0;
}

int cmd_locate(int argc, char* argv[]) {
    if (argc < 3) {
        printf("\n  [Error] Missing arguments. Usage: LOCATE <field> <value>\n\n");
        return -1;
    }
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }

    unsigned long long h = g_work_areas[g_current_slot].handle;
    const char* field_name = argv[1];
    const char* val = argv[2];

    int ret = ez.ez_db_locate(h, field_name, val, ez_false);
    if (ret == 0 && ez.ez_db_is_found && ez.ez_db_is_found(h, 0, NULL)) {
        printf("\n  [Success] Record located! Current RecNo: %lld\n\n", (long long)ez.ez_db_recno(h, 0, NULL));
    } else {
        printf("\n  [Result] Record not found for field '%s' with value '%s'.\n\n", field_name, val);
    }
    return 0;
}

int cmd_recno(int argc, char* argv[]) {
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    const char* tag_name = (argc >= 2) ? argv[1] : NULL;
    s64 recno = ez.ez_db_recno(g_work_areas[g_current_slot].handle, 0, tag_name);
    printf("\n  [Status] Current Record Number (RECNO): %lld\n\n", (long long)recno);
    return 0;
}

int cmd_total(int argc, char* argv[]) {
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    const char* tag_name = (argc >= 2) ? argv[1] : NULL;
    s64 lastrec = ez.ez_db_lastrec(g_work_areas[g_current_slot].handle, 0, tag_name);
    printf("\n  [Status] Total Records (LASTREC): %lld\n\n", (long long)lastrec);
    return 0;
}

int cmd_bof(int argc, char* argv[]) {
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    const char* tag_name = (argc >= 2) ? argv[1] : NULL;
    ez_bool b = ez.ez_db_is_bof(g_work_areas[g_current_slot].handle, 0, tag_name);
    printf("\n  [Status] Beginning of File (BOF): %s\n\n", b ? "TRUE" : "FALSE");
    return 0;
}

int cmd_eof(int argc, char* argv[]) {
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    const char* tag_name = (argc >= 2) ? argv[1] : NULL;
    ez_bool e = ez.ez_db_is_eof(g_work_areas[g_current_slot].handle, 0, tag_name);
    printf("\n  [Status] End of File (EOF): %s\n\n", e ? "TRUE" : "FALSE");
    return 0;
}

int cmd_found(int argc, char* argv[]) {
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    const char* tag_name = (argc >= 2) ? argv[1] : NULL;
    ez_bool f = ez.ez_db_is_found(g_work_areas[g_current_slot].handle, 0, tag_name);
    printf("\n  [Status] Search Found Flag (FOUND): %s\n\n", f ? "TRUE" : "FALSE");
    return 0;
}

int cmd_append(int argc, char* argv[]) {
    if (argc < 2) {
        printf("\n  [Error] Missing argument. Usage: APPEND <comma_separated_values>\n\n");
        return -1;
    }
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    int ret = ez.ez_db_append(g_work_areas[g_current_slot].handle, argv[1], 1, ",");
    if (ret == 0 || ret > 0) {
        printf("\n  [Success] Record appended successfully.\n\n");
    } else {
        printf("\n  [Error] Failed to append record. Code: %d\n\n", ret);
    }
    return 0;
}

int cmd_seek(int argc, char* argv[]) {
    if (argc < 3) {
        printf("\n  [Error] Missing arguments. Usage: SEEK <tag_name> <value>\n\n");
        return -1;
    }
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    const char* tag_name = argv[1];
    const void* values[1];
    values[0] = (const void*)argv[2];

    int ret = ez.ez_db_seek_by_tag_array(g_work_areas[g_current_slot].handle, tag_name, (ez_pcvoid*)values);
    if (ret == 0) {
        printf("\n  [Success] Record found and positioned via tag '%s'. RecNo: %lld\n\n", 
               tag_name, (long long)ez.ez_db_recno(g_work_areas[g_current_slot].handle, 0, tag_name));
    } else {
        printf("\n  [Result] Record not found for tag '%s' with value '%s'.\n\n", tag_name, argv[2]);
    }
    return 0;
}

int cmd_delete_rec(int argc, char* argv[]) {
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    unsigned long long h = g_work_areas[g_current_slot].handle;
    u64 target_row = (argc >= 2) ? (u64)strtoull(argv[1], NULL, 10) : (u64)ez.ez_db_recno(h, 0, NULL);
    
    ez.ez_db_delete(h, target_row);
    printf("\n  [Success] Record (RowID %llu) marked as deleted.\n\n", (unsigned long long)target_row);
    return 0;
}

int cmd_recall(int argc, char* argv[]) {
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    unsigned long long h = g_work_areas[g_current_slot].handle;
    u64 target_row = (argc >= 2) ? (u64)strtoull(argv[1], NULL, 10) : (u64)ez.ez_db_recno(h, 0, NULL);

    ez.ez_db_recall(h, target_row);
    printf("\n  [Success] Record (RowID %llu) deletion mark recalled.\n\n", (unsigned long long)target_row);
    return 0;
}

int cmd_pack(int argc, char* argv[]) {
    (void)argc; (void)argv;
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    ez.ez_db_pack(g_work_areas[g_current_slot].handle, g_work_areas[g_current_slot].filename);
    printf("\n  [Success] Database packed (deleted records removed physically).\n\n");
    return 0;
}

int cmd_zap(int argc, char* argv[]) {
    (void)argc; (void)argv;
    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No active database selected.\n\n");
        return -1;
    }
    ez.ez_db_zap(g_work_areas[g_current_slot].handle);
    printf("\n  [Success] Database ZAPPED (all records wiped out).\n\n");
    return 0;
}

int cmd_show(int argc, char* argv[]) {
    if (argc < 2) {
        printf("\n  [Error] Missing argument.\n");
        printf("    -> Usage: SHOW <schema | record | db>\n\n");
        return -1;
    }

    char target[64];
    strncpy(target, argv[1], sizeof(target) - 1);
    for (int i = 0; target[i]; i++) target[i] = (char)toupper((unsigned char)target[i]);

    if (strcmp(target, "DATABASES") == 0 || strcmp(target, "DB") == 0) {
        printf("\n  =======================================================\n");
        printf("                   Active Work Areas                     \n");
        printf("  =======================================================\n");
        printf("   Sts | Id    | Filename                | Handle        \n");
        printf("  -----+-------+-------------------------+---------------\n");
        int count = 0;
        for (int i = 0; i < MAX_WORK_AREAS; i++) {
            if (g_work_areas[i].handle != 0) {
                printf("   %s   |  [%-2d] | %-23s | 0x%08llX  \n", 
                       (i == g_current_slot) ? " > " : "   ",
                       g_work_areas[i].index, 
                       g_work_areas[i].filename, 
                       (unsigned long long)g_work_areas[i].handle);
                count++;
            }
        }
        if (count == 0) {
            printf("   (No database currently opened)\n");
        }
        printf("  =======================================================\n\n");
        return 0;
    }

    if (g_current_slot == -1 || g_work_areas[g_current_slot].handle == 0) {
        printf("\n  [Error] No database selected. Use 'USE <file>' or 'SELECT <id>' first.\n\n");
        return -1;
    }

    if (strcmp(target, "SCHEMA") == 0 || strcmp(target, "FIELDS") == 0) {
        printf("\n  [Schema] FDT Information for [%s] (Id: %d):\n\n", 
               g_work_areas[g_current_slot].filename, g_work_areas[g_current_slot].index);
        unsigned long long h = g_work_areas[g_current_slot].handle;
        const EZ_FIELD_NODE* fdt = ez.ez_db_get_fdt(h);

        if (!fdt) {
            printf("\n  [Error] Failed to fetch FDT schema or empty table definition.\n\n");
            return -1;
        }

        printf("\n  [Table Schema: %s]\n", g_work_areas[g_current_slot].filename);
        printf("  +-----+-------------------------+------+--------+----------+---------+--------+\n");
        printf("  | #   | Field Name              | Type | Length | Decimals | Storage | Offset |\n");
        printf("  +-----+-------------------------+------+--------+----------+---------+--------+\n");

        u32 count = 0;
        for (u32 i = 0; i < EZ_MAX_FDT_NODES; i++) {
            // 當欄位名稱為空且長度為 0 時代表欄位定義結束
            if (fdt[i].name[0] == '\0' && fdt[i].len == 0) {
                break;
            }

            printf("  | %-3u | %-23s |  %c   | %-6u | %-8u | %-7s | %-6u |\n",
                i + 1,
                fdt[i].name,
                (char)fdt[i].type,
                fdt[i].len,
                fdt[i].dec,
                (fdt[i].storage == 1) ? "Remote" : "Inline",
                fdt[i].offset);
            count++;
        }

        printf("  +-----+-------------------------+------+--------+----------+---------+--------+\n");
        printf("  Total Schema Fields: %u\n\n", count);

        return 0;           

    } else if (strcmp(target, "RECORD") == 0) {
        unsigned long long h = g_work_areas[g_current_slot].handle;
        u64 current_row = (u64)ez.ez_db_recno(h, 0, NULL);
        printf("\n  [Record] Current Record View (RecNo: %lld):\n", (long long)current_row);
        unsigned char record_buf[1024];
        memset(record_buf, 0, sizeof(record_buf));
        if (ez.ez_db_get_record(h, 0, NULL, record_buf, sizeof(record_buf), ez_true) == 0) {
            printf("    -> Payload/Data: %s\n", record_buf);
            printf("    -> Deleted Flag: %s\n\n", ez.ez_db_is_deleted(h, current_row) ? "YES" : "NO");
        } else {
            printf("    -> (Failed to fetch current record data)\n\n");
        }
    } else {
        printf("\n  [Error] Unknown show target '%s'\n\n", argv[1]);
    }
    return 0;
}

int cmd_list(int argc, char* argv[]) {
    if (argc < 2) {
        printf("\n  [Error] Missing argument.\n");
        printf("    -> Usage: LIST <EBF | EDX | ERL>\n\n");
        return -1;
    }

    char target[64];
    strncpy(target, argv[1], sizeof(target) - 1);
    for (int i = 0; target[i]; i++) target[i] = (char)toupper((unsigned char)target[i]);

    const char* ext = "";
    if (strcmp(target, "EBF") == 0) ext = ".ebf";
    else if (strcmp(target, "EDX") == 0) ext = ".edx";
    else if (strcmp(target, "ERL") == 0) ext = ".erl";
    else {
        printf("\n  [Error] Unknown list target '%s'. Use EBF, EDX, or ERL.\n\n", argv[1]);
        return -1;
    }

    int box_inner_width = 45;

    printf("\n  +");
    for (int i = 0; i < box_inner_width + 2; i++) printf("-");
    printf("+\n");

    char title_buf[128];
    snprintf(title_buf, sizeof(title_buf), "Directory File Listing (*%s)", ext + 1);
    int title_disp_len = get_display_width(title_buf);
    int title_pad = box_inner_width - title_disp_len;
    if (title_pad < 0) title_pad = 0;
    printf("  | %s%*s |\n", title_buf, title_pad, "");

    printf("  +");
    for (int i = 0; i < box_inner_width + 2; i++) printf("-");
    printf("+\n");

    int count = 0;

#ifdef _WIN32
    WIN32_FIND_DATAA findData;
    HANDLE hFind = FindFirstFileA("*.*", &findData);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (!(findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                size_t len = strlen(findData.cFileName);
                if (len > 4 && _stricmp(findData.cFileName + len - 4, ext) == 0) {
                    char line_buf[256];
                    snprintf(line_buf, sizeof(line_buf), "- %s", findData.cFileName);
                    
                    int disp_len = get_display_width(line_buf);
                    int pad = box_inner_width - disp_len;
                    if (pad < 0) pad = 0;

                    printf("  | %s%*s |\n", line_buf, pad, "");
                    count++;
                }
            }
        } while (FindNextFileA(hFind, &findData));
        FindClose(hFind);
    }
#else
    DIR* dir = opendir(".");
    if (dir) {
        struct dirent* entry;
        while ((entry = readdir(dir)) != NULL) {
            size_t len = strlen(entry->d_name);
            if (len > 4) {
                char file_ext[5];
                for (int i = 0; i < 4; i++) {
                    file_ext[i] = (char)tolower((unsigned char)entry->d_name[len - 4 + i]);
                }
                file_ext[4] = '\0';
                if (strcmp(file_ext, ext) == 0) {
                    char line_buf[256];
                    snprintf(line_buf, sizeof(line_buf), "- %s", entry->d_name);

                    int disp_len = get_display_width(line_buf);
                    int pad = box_inner_width - disp_len;
                    if (pad < 0) pad = 0;

                    printf("  | %s%*s |\n", line_buf, pad, "");
                    count++;
                }
            }
        }
        closedir(dir);
    }
#endif

    if (count == 0) {
        char empty_buf[128];
        snprintf(empty_buf, sizeof(empty_buf), "(No *%s files found)", ext);
        int empty_disp_len = get_display_width(empty_buf);
        int empty_pad = box_inner_width - empty_disp_len;
        if (empty_pad < 0) empty_pad = 0;
        printf("  | %s%*s |\n", empty_buf, empty_pad, "");
    }

    printf("  +");
    for (int i = 0; i < box_inner_width + 2; i++) printf("-");
    printf("+\n\n");

    return 0;
}

int cmd_help(int argc, char* argv[]) {
    (void)argc; (void)argv;
    printf("\n  ===================================================================\n");
    printf("                     EZ-Shell Available Commands                     \n");
    printf("  ===================================================================\n");
    printf("   Command      | Description                                        \n");
    printf("  --------------+----------------------------------------------------\n");
    for (int i = 0; g_cmd_table[i].cmd_name != NULL; i++) {
        printf("   %-13s| %-53s\n", g_cmd_table[i].cmd_name, g_cmd_table[i].help_msg);
    }
    printf("  ===================================================================\n\n");
    return 0;
}

int cmd_exit(int argc, char* argv[]) {
    (void)argc; (void)argv;

    int unclosed_count = 0;
    for (int i = 0; i < MAX_WORK_AREAS; i++) {
        if (g_work_areas[i].handle != 0) {
            unclosed_count++;
        }
    }

    if (unclosed_count > 0) {
        printf("\n  [Notice] Found %d unclosed database(s). Executing auto cleanup...\n", unclosed_count);
        if (ez.ez_db_close_all) {
            ez.ez_db_close_all();
        } else {
            for (int i = 0; i < MAX_WORK_AREAS; i++) {
                if (g_work_areas[i].handle != 0 && ez.ez_db_close) {
                    ez.ez_db_close(g_work_areas[i].handle);
                }
            }
        }
        memset(g_work_areas, 0, sizeof(g_work_areas));
        g_current_slot = -1;
    }

    if (g_engine_lib) {
        CLOSE_LIB(g_engine_lib);
    }
    printf("\n  [Exit] Exiting EZ-Shell. Goodbye!\n\n");
    exit(0);
}

int cmd_cls(int argc, char* argv[]) {
    (void)argc; (void)argv;
    #ifdef _WIN32
        system("cls");
    #else
        (void)!system("clear");
    #endif
    return 0;
}

int cmd_cd(int argc, char* argv[]) {
    if (argc < 2) {
        printf("\n  [Error] Missing argument. Usage: CD <directory_path>\n\n");
        return -1;
    }

    if (CHDIR(argv[1]) != 0) {
        perror("\n  [Error] Failed to change directory");
        printf("\n");
        return -1;
    }

    char cwd[1024];
    if (GETCWD(cwd, sizeof(cwd)) != NULL) {
        printf("\n  [Directory] Current path: %s\n\n", cwd);
    }
    return 0;
}

int cmd_pwd(int argc, char* argv[]) {
    (void)argc; (void)argv;
    char cwd[1024];
    if (GETCWD(cwd, sizeof(cwd)) != NULL) {
        printf("\n  [Directory] %s\n\n", cwd);
    } else {
        perror("\n  [Error] Failed to get current working directory");
        printf("\n");
        return -1;
    }
    return 0;
}

// --- 5. 註冊指令對應表與詳細說明 (HELP 專區) ---
CommandEntry g_cmd_table[] = {
    { "USE",          cmd_use,              "Open and select an EBF database (USE test.ebf)" },
    { "OPEN",         cmd_use,              "Open and select an EBF database (USE test.ebf)" },
    { "SELECT",       cmd_select,           "Switch active database by slot Id or Filename" },
    { "CLOSE",        cmd_close,            "Close database by slot Id or Filename (or current)" },
    { "CREATE",       cmd_create_table,     "MySQL Style: CREATE TABLE file.ebf (col type(len), ...)" },
    { "ALTER",        cmd_alter_table,      "MySQL Style: ALTER TABLE file.ebf (col type(len), ...)" },
    { "CREATE_INDEX", cmd_create_index_sql, "MySQL Style: CREATE INDEX tag ON table (col) [UNIQUE]" },
    { "REPLACE",      cmd_replace,          "Replace record field value (REPLACE col val [row_id])" },
    { "ROWREPLACE",   cmd_rowreplace,       "Replace entire record (ROWREPLACE \"val1,val2\" [row_id])" },
    { "SHOW",         cmd_show,             "Display schema, record, or active DBs (SHOW DB)" },
    { "LIST",         cmd_list,             "List local engine files (LIST EBF/EDX/ERL)" },
    { "TOP",          cmd_top,              "Move database pointer to the first record (TOP [tag])" },
    { "BOTTOM",       cmd_bottom,           "Move database pointer to the last record (BOTTOM [tag])" },
    { "SKIP",         cmd_skip,             "Skip records forward/backward (SKIP 1 [tag])" },
    { "GOTO",         cmd_goto,             "Jump to specific record number (GOTO 10 [tag])" },
    { "LOCATE",       cmd_locate,           "Locate record by field and value (LOCATE code 0051)" },
    { "RECNO",        cmd_recno,            "Show current record number (RECNO [tag])" },
    { "TOTAL",        cmd_total,            "Show total record count (TOTAL [tag])" },
    { "BOF",          cmd_bof,              "Check if pointer is at Beginning of File (BOF [tag])" },
    { "EOF",          cmd_eof,              "Check if pointer is at End of File (EOF [tag])" },
    { "FOUND",        cmd_found,            "Check last search/locate result flag (FOUND [tag])" },
    { "APPEND",       cmd_append,           "Append new record (APPEND \"val1,val2\")" },
    { "SEEK",         cmd_seek,             "Seek record by tag name and value (SEEK tag val)" },
    { "DELETE",       cmd_delete_rec,       "Mark record as deleted (DELETE [row_id])" },
    { "RECALL",       cmd_recall,           "Undelete record (RECALL [row_id])" },
    { "PACK",         cmd_pack,             "Physically remove deleted records" },
    { "ZAP",          cmd_zap,              "Wipe out all records from the table" },
    { "CD",           cmd_cd,               "Change current working directory" },
    { "PWD",          cmd_pwd,              "Show current working directory" },
    { "CLS",          cmd_cls,              "Clear the console screen" },
    { "HELP",         cmd_help,             "Display available commands and usage" },
    { "?",            cmd_help,             "Display available commands and usage" },
    { "EXIT",         cmd_exit,             "Exit the shell client and auto close all DBs" },
    { "QUIT",         cmd_exit,             "Exit the shell client and auto close all DBs" },
    { NULL,           NULL,                 NULL }
};

// --- 6. 命令解析與分派器 ---
void parse_and_dispatch(char* line) {
    char* argv[32];
    int argc = 0;

    char* token = strtok(line, " \t\r\n");
    while (token != NULL && argc < 32) {
        if (token[0] == '"') {
            char* start = token + 1;
            size_t len = strlen(start);
            if (len > 0 && start[len - 1] == '"') {
                start[len - 1] = '\0';
                argv[argc++] = start;
            } else {
                char* rest = strtok(NULL, "\"");
                (void)rest;
                argv[argc++] = start;
            }
        } else {
            argv[argc++] = token;
        }
        token = strtok(NULL, " \t\r\n");
    }

    if (argc == 0) return;

    for (int i = 0; argv[0][i]; i++) {
        argv[0][i] = (char)toupper((unsigned char)argv[0][i]);
    }

    // 處理 CREATE TABLE 與 CREATE INDEX
    if (strcmp(argv[0], "CREATE") == 0 && argc >= 2) {
        char next_word[32];
        strncpy(next_word, argv[1], sizeof(next_word) - 1);
        for(int k=0; next_word[k]; k++) next_word[k] = (char)toupper((unsigned char)next_word[k]);

        if (strcmp(next_word, "TABLE") == 0) {
            // 🎯 正確平移：將 argv[2] 及之後的所有參數整體往前搬移 1 格
            for (int i = 1; i < argc - 1; i++) {
                argv[i] = argv[i + 1];
            }
            argc--;
        } else if (strcmp(next_word, "INDEX") == 0) {
            for (int i = 0; g_cmd_table[i].cmd_name != NULL; i++) {
                if (strcmp(g_cmd_table[i].cmd_name, "CREATE_INDEX") == 0) {
                    g_cmd_table[i].handler(argc - 1, &argv[1]);
                    return;
                }
            }
        }
    } else if (strcmp(argv[0], "ALTER") == 0 && argc >= 2) {
        char next_word[32];
        strncpy(next_word, argv[1], sizeof(next_word) - 1);
        for(int k=0; next_word[k]; k++) next_word[k] = (char)toupper((unsigned char)next_word[k]);

        if (strcmp(next_word, "TABLE") == 0) {
            // 🎯 正確平移：將 argv[2] 及之後的所有參數整體往前搬移 1 格
            for (int i = 1; i < argc - 1; i++) {
                argv[i] = argv[i + 1];
            }
            argc--;
        }
    }
    
    int found = 0;
    for (int i = 0; g_cmd_table[i].cmd_name != NULL; i++) {
        if (strcmp(argv[0], g_cmd_table[i].cmd_name) == 0) {
            g_cmd_table[i].handler(argc, argv);
            found = 1;
            break;
        }
    }

    if (!found) {
        printf("\n  [Error] Unknown command '%s'. Type 'HELP' or '?' for instructions.\n\n", argv[0]);
    }
}

// --- 7. 主程式與動態載入初始化 ---
#ifndef TEST_AGENT
int main(void) {
    #ifdef _WIN32
        const char* lib_name = "ez_dbengine.dll";
    #elif __APPLE__
        const char* lib_name = "libez_dbengine.dylib";
    #else
        const char* lib_name = "./libez_dbengine.so";
    #endif

    memset(g_work_areas, 0, sizeof(g_work_areas));

    enable_ansi_support();

    printf("Loading engine library [%s]...\n", lib_name);
    g_engine_lib = LOAD_LIB(lib_name);
    if (!g_engine_lib) {
        printf("FATAL: Failed to load dynamic library '%s'. Please check file path.\n", lib_name);
        return 1;
    }

    load_ez_engine_symbols(g_engine_lib);

    if (!ez.ez_db_open && !ez.ez_db_use) {
        printf("WARNING: Core open functions could not be resolved from the library.\n");
    }

    printf("\n");
    printf("  =====================================================\n");
    printf("               Welcome to EZ-Shell                     \n");
    printf("         Type 'HELP' or '?' for available commands   \n");
    printf("  =====================================================\n\n");

    char input_buffer[1024];
    while (1) {
        // 1. 印出標準狀態外框
        if (g_current_slot != -1 && g_work_areas[g_current_slot].handle != 0) {
            unsigned long long h = g_work_areas[g_current_slot].handle;
            s64 cur_rec = ez.ez_db_recno ? ez.ez_db_recno(h, 0, NULL) : 0;
            s64 tot_rec = ez.ez_db_lastrec ? ez.ez_db_lastrec(h, 0, NULL) : 0;
            int is_bof = ez.ez_db_is_bof ? ez.ez_db_is_bof(h, 0, NULL) : 0;
            int is_eof = ez.ez_db_is_eof ? ez.ez_db_is_eof(h, 0, NULL) : 0;
            unsigned long long del_cnt = ez.ez_db_get_delete_count ? ez.ez_db_get_delete_count(h) : 0;

            // 印出帶顏色的 BOF / EOF
            char bof_tag[32] = "   ";
            char eof_tag[32] = "   ";
            if (is_bof) snprintf(bof_tag, sizeof(bof_tag), "%s%sBOF%s", ANSI_BG_RED, ANSI_FG_WHITE, ANSI_RESET);
            if (is_eof) snprintf(eof_tag, sizeof(eof_tag), "%s%sEOF%s", ANSI_BG_RED, ANSI_FG_WHITE, ANSI_RESET);

            printf("  +---------------------------------------------------+\n");
            printf("  | REC: %-8lld / %-8lld | %-3s | %-3s | DEL: %-5llu |\n",
                   (long long)cur_rec, (long long)tot_rec,
                   bof_tag, eof_tag, (unsigned long long)del_cnt);
            printf("  +---------------------------------------------------+\n");

            printf("\033[36mezdb [%s]>>\033[0m ", g_work_areas[g_current_slot].filename);
        } else {
            printf("ezdb [none]>> ");
        }

        if (!fgets(input_buffer, sizeof(input_buffer), stdin)) {
            break;
        }

        parse_and_dispatch(input_buffer);
    }

    if (g_engine_lib) {
        CLOSE_LIB(g_engine_lib);
    }

    return 0;
}
#endif

// 透過檔案名稱查詢已開啟工作區的 DB Handle
u64 get_workarea_handle_by_name(const char* filename) {
    if (!filename) return 0;
    for (int i = 0; i < MAX_WORK_AREAS; i++) {
        if (g_work_areas[i].handle != 0 && _stricmp(g_work_areas[i].filename, filename) == 0) {
            return g_work_areas[i].handle;
        }
    }
    return 0;
}