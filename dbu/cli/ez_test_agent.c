#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ez_def.h"
#include "ez_engine_loader.h"

// 引用 ez_shell.c 裡的符號與分派函式
extern void parse_and_dispatch(char* line);
extern void load_ez_engine_symbols(LibHandle lib);
extern LibHandle g_engine_lib;
// 宣告引用 dbu_shell.c 的查詢函式
extern u64 get_workarea_handle_by_name(const char* filename);

/**
 * test_and_dump_erl_relation
 * Tests building an ERL Relation View, verifies LEFT & INNER join semantics,
 * and validates .ERL persistence (save/load).
 */
void test_and_dump_erl_relation(void) {
    printf("\n=======================================================\n");
    printf(" [ERL AGENT EXEC] Phase 5: Build Relation View & Dump Data\n");
    printf("=======================================================\n");

    if (!ez.ez_rl_build_view || !ez.ez_rl_get_record_vector) {
        printf("  [Error] ERL Subsystem function pointers not loaded!\n");
        return;
    }

    if (ez.ez_rl_mgr_init) {
        ez.ez_rl_mgr_init();
    }

    u64 h_master = get_workarea_handle_by_name("master.ebf");
    u64 h_child  = get_workarea_handle_by_name("child.ebf");

    if (h_master == 0 || h_child == 0) {
        printf("  [Error] Failed to resolve DB handles (Master: 0x%llX, Child: 0x%llX)\n",
               (unsigned long long)h_master, (unsigned long long)h_child);
        return;
    }

    u64 ebfs[] = { h_master, h_child };

    EZ_RL_NODE_DESC nodes[] = {
        { 0, "dept_id",   "dept_id"   },
        { 0, "dept_name", "dept_name" },
        { 1, "emp_id",    "emp_id"    },
        { 1, "emp_name",  "emp_name"  }
    };

    EZ_RL_LINK_DESC links[1];
    memset(&links[0], 0, sizeof(EZ_RL_LINK_DESC));
    links[0].parent_ebf_index     = 0;
    links[0].child_ebf_index      = 1;
    links[0].fk_field_count       = 1;
    links[0].parent_fk_offsets[0] = 0;
    links[0].parent_fk_lens[0]    = 4;
    strncpy(links[0].child_tag_name, "idx_dept", sizeof(links[0].child_tag_name) - 1);

    EZ_RL_VIEW_DESC desc;
    memset(&desc, 0, sizeof(EZ_RL_VIEW_DESC));
    desc.relation_name = "v_dept_emp";
    desc.join_mode     = EZ_RL_JOIN_LEFT;
    desc.h_ebf_array   = ebfs;
    desc.ebf_count     = 2;
    desc.nodes         = nodes;
    desc.node_count    = sizeof(nodes) / sizeof(nodes[0]);
    desc.links         = links;
    desc.link_count    = sizeof(links) / sizeof(links[0]);

    /* ================================================================= */
    /* TEST 1: LEFT JOIN Verification                                    */
    /* ================================================================= */
    printf("\n  >>> [1/3] Testing LEFT JOIN (Preserve Unmatched Master) <<<\n");
    u64 h_left_view = ez.ez_rl_build_view(&desc);
    if (h_left_view != 0) {
        u8 buffer[4096] = {0};
        u32 actual_count = 0;
        void* p_rel = ez._ez_get_relation_table ? ez._ez_get_relation_table(h_left_view) : (void*)h_left_view;
        
        ez.ez_rl_get_record_vector(p_rel, buffer, 10, &actual_count);
        printf("  [LEFT JOIN] Extracted Records: %u\n", actual_count);

        u32 stride = 4 + 20 + 4 + 15;
        for (u32 i = 0; i < actual_count; i++) {
            u8* p = buffer + (i * stride);
            char d_id[5] = {0}, d_name[21] = {0}, e_id[5] = {0}, e_name[16] = {0};
            memcpy(d_id, p, 4); memcpy(d_name, p + 4, 20); memcpy(e_id, p + 24, 4); memcpy(e_name, p + 28, 15);
            printf("    | #%-2u | %-4s | %-12s | %-4s | %-10s |\n", i + 1, d_id, d_name, e_id, e_name);
        }
        ez.ez_rl_destroy_view(h_left_view);
    }

    /* ================================================================= */
    /* TEST 2: INNER JOIN Verification                                   */
    /* ================================================================= */
    printf("\n  >>> [2/3] Testing INNER JOIN (Filter Out Unmatched Records) <<<\n");
    desc.join_mode = EZ_RL_JOIN_INNER;
    u64 h_inner_view = ez.ez_rl_build_view(&desc);
    if (h_inner_view != 0) {
        u8 buffer[4096] = {0};
        u32 actual_count = 0;
        void* p_rel = ez._ez_get_relation_table ? ez._ez_get_relation_table(h_inner_view) : (void*)h_inner_view;
        
        ez.ez_rl_get_record_vector(p_rel, buffer, 10, &actual_count);
        printf("  [INNER JOIN] Extracted Records: %u\n", actual_count);

        u32 stride = 4 + 20 + 4 + 15;
        for (u32 i = 0; i < actual_count; i++) {
            u8* p = buffer + (i * stride);
            char d_id[5] = {0}, d_name[21] = {0}, e_id[5] = {0}, e_name[16] = {0};
            memcpy(d_id, p, 4); memcpy(d_name, p + 4, 20); memcpy(e_id, p + 24, 4); memcpy(e_name, p + 28, 15);
            printf("    | #%-2u | %-4s | %-12s | %-4s | %-10s |\n", i + 1, d_id, d_name, e_id, e_name);
        }
        ez.ez_rl_destroy_view(h_inner_view);
    }

    /* ================================================================= */
    /* TEST 3: ERL File Save & Load Persistence                          */
    /* ================================================================= */
    printf("\n  >>> [3/3] Testing ERL File Persistence (Save & Load) <<<\n");
    desc.join_mode = EZ_RL_JOIN_LEFT;
    const char* erl_file = "v_dept_emp.erl";

    if (ez.ez_rl_save_view_file) {
        EZ_STATUS st_save = ez.ez_rl_save_view_file(&desc, erl_file);
        printf("  [Save ERL] ez_rl_save_view_file -> Status: %s\n", 
               (st_save == EZ_SUCCESS) ? "SUCCESS" : "FAILED");
    }

    if (ez.ez_rl_load_view_file) {
        u64 h_loaded = ez.ez_rl_load_view_file(erl_file, ebfs, 2);
        if (h_loaded != 0) {
            printf("  [Load ERL] ez_rl_load_view_file -> Handle: 0x%016llX\n", (unsigned long long)h_loaded);
            
            u8 buffer[4096] = {0};
            u32 actual_count = 0;
            void* p_rel = ez._ez_get_relation_table ? ez._ez_get_relation_table(h_loaded) : (void*)h_loaded;
            
            ez.ez_rl_get_record_vector(p_rel, buffer, 10, &actual_count);
            printf("  [Loaded View] Fetched %u records from restored ERL view.\n", actual_count);
            ez.ez_rl_destroy_view(h_loaded);
        } else {
            printf("  [Load ERL] Failed to load .erl view file!\n");
        }
    }
}

void run_test_step(const char* test_desc, const char* cmd_line) {
    printf("\n=======================================================\n");
    printf(" [ERL AGENT RUNNING] -> %s\n", test_desc);
    printf(" Command Line        : %s\n", cmd_line);
    printf("=======================================================\n");
    
    char buffer[1024];
    strncpy(buffer, cmd_line, sizeof(buffer) - 1);
    buffer[sizeof(buffer) - 1] = '\0';

    parse_and_dispatch(buffer);
}

int main(void) {
    printf("\n  +---------------------------------------------------+\n");
    printf("  | EZ-Shell Master-Child ERL Relation Test Agent     |\n");
    printf("  +---------------------------------------------------+\n\n");

    // 🎯 關鍵修復 1：必須先動態載入 ez_dbengine 模組！
    #ifdef _WIN32
        const char* lib_name = "ez_dbengine.dll";
    #elif __APPLE__
        const char* lib_name = "libez_dbengine.dylib";
    #else
        const char* lib_name = "./libez_dbengine.so";
    #endif

    printf("Loading engine library [%s] for Test Agent...\n", lib_name);
    g_engine_lib = LOAD_LIB(lib_name);
    if (!g_engine_lib) {
        printf("FATAL: Failed to load dynamic library '%s'. Please check file path.\n", lib_name);
        return 1;
    }
    load_ez_engine_symbols(g_engine_lib);

    if (!ez.ez_db_create || (!ez.ez_db_open && !ez.ez_db_use)) {
        printf("FATAL: Core API symbols (ez_db_create/ez_db_open/ez_db_use) could not be resolved!\n");
        return 1;
    }

    // --- Phase 1: 建立 Master 主表與 Child 子表 ---
    run_test_step("1. 建立 Master 主表", "CREATE TABLE master.ebf (dept_id C(4), dept_name C(20))");
    run_test_step("2. 建立 Child 子表", "CREATE TABLE child.ebf (emp_id C(4), dept_id C(4), emp_name C(15))");

    // --- Phase 2: 開啟雙表並建立 Child 索引 ---
    run_test_step("3. 開啟 Master 表", "USE master.ebf");
    run_test_step("4. 開啟 Child 表", "USE child.ebf");

    // 替 Child 表建立關聯用的索引
    run_test_step("5. 替 Child 建立 dept_id 索引", "CREATE INDEX idx_dept ON child (dept_id)");    

    // --- Phase 3: 寫入測試關聯資料 ---
    run_test_step("6. 切回 Master 並寫入部門資料", "SELECT master.ebf");
    run_test_step("7. 寫入部門 A", "APPEND \"D01,研發部\"");
    run_test_step("8. 寫入部門 B", "APPEND \"D02,業務部\"");
    run_test_step("8-1. 寫入未匹配部門 C", "APPEND \"D03,財務部\""); // 👈 用於檢驗 LEFT vs INNER JOIN

    run_test_step("9. 切換至 Child 並寫入員工資料", "SELECT child.ebf");
    run_test_step("10. 寫入員工 1 (屬於 D01)", "APPEND \"E001,D01,張三\"");
    run_test_step("11. 寫入員工 2 (屬於 D01)", "APPEND \"E002,D01,李四\"");
    run_test_step("12. 寫入員工 3 (屬於 D02)", "APPEND \"E003,D02,王五\"");

    // --- Phase 4: 測試關聯檢視 (ERL) 的建立與 SEEK 聯動 ---
    run_test_step("13. 切回 Master 準備進行關聯定位", "SELECT master.ebf");
    run_test_step("14. 建立 Master 索引", "CREATE INDEX idx_did ON master (dept_id) UNIQUE");
    run_test_step("15. 搜尋 Master 的 D01 部門", "SEEK idx_did D01");
    run_test_step("16. 確認 Master 定位成功 (RECNO)", "RECNO");

    // --- Phase 5: 真正執行 ERL View 建立與資料 Dump ---
    test_and_dump_erl_relation(); // 👈 換成實體 API 呼叫與表格 Dump

    // --- Phase 6: 清理環境 ---
    run_test_step("17. 關閉所有資料庫", "CLOSE");
    run_test_step("18. 結束測試代理", "EXIT");

    return 0;
}