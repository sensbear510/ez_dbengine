#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ez_def.h"
#include "ez_engine_loader.h"

// Referencing symbols and dispatch functions from dbu_shell.c
extern void parse_and_dispatch(char* line);
extern int load_ez_engine_symbols(const char* lib_path);
extern LibHandle g_engine_lib;
extern int get_workarea_handle_by_name(const char* filename);

// Define a structure that aligns with dbu_shell.c
typedef struct {
    int index;
    unsigned long long handle;
    char filename[256];
    u32 active_tag_id;
    char active_tag_name[64];
} ShellWorkArea;

extern ShellWorkArea g_work_areas[];

void run_test_step(const char* test_desc, const char* cmd_line) {
    printf("\n=======================================================\n");
    printf(" [TEST AGENT] -> %s\n", test_desc);
    printf(" Command Line : %s\n", cmd_line);
    printf("=======================================================\n");
    
    char buffer[1024];
    strncpy(buffer, cmd_line, sizeof(buffer) - 1);
    buffer[sizeof(buffer) - 1] = '\0';

    parse_and_dispatch(buffer);
}

/**
 * test_and_dump_erl_relation
 * Tests building an ERL Relation View, verifies LEFT & INNER join semantics,
 * and validates .ERL persistence (save/load).
 */
void test_and_dump_erl_relation(void) {
    printf("\n=======================================================\n");
    printf(" [ERL AGENT EXEC] Phase: Build Relation View & Dump Data\n");
    printf("=======================================================\n");

    if (!ez.ez_rl_build_view || !ez.ez_rl_get_record_vector) {
        printf("  [Error] ERL Subsystem function pointers not loaded!\n");
        return;
    }

    if (ez.ez_rl_mgr_init) {
        ez.ez_rl_mgr_init();
    }

    int slot_master = get_workarea_handle_by_name("master.ebf");
    int slot_child  = get_workarea_handle_by_name("child.ebf");

    if (slot_master == -1 || slot_child == -1) {
        printf("  [Error] Failed to resolve DB slots for master.ebf or child.ebf\n");
        return;
    }

    u64 h_master = g_work_areas[slot_master].handle;
    u64 h_child  = g_work_areas[slot_child].handle;

    if (h_master == 0 || h_child == 0) {
        printf("  [Error] Failed to resolve DB handles (Master: 0x%llX, Child: 0x%llX)\n",
               (unsigned long long)h_master, (unsigned long long)h_child);
        return;
    }

    u64 ebfs[] = { h_master, h_child };

    EZ_RL_NODE_DESC nodes[4];
    memset(nodes, 0, sizeof(nodes));

    nodes[0].ebf_index = 0;
    strncpy((char*)nodes[0].field_name, "dept_id", 51);
    strncpy((char*)nodes[0].alias_name, "dept_id", 51);

    nodes[1].ebf_index = 0;
    strncpy((char*)nodes[1].field_name, "dept_name", 51);
    strncpy((char*)nodes[1].alias_name, "dept_name", 51);

    nodes[2].ebf_index = 1;
    strncpy((char*)nodes[2].field_name, "emp_id", 51);
    strncpy((char*)nodes[2].alias_name, "emp_id", 51);

    nodes[3].ebf_index = 1;
    strncpy((char*)nodes[3].field_name, "emp_name", 51);
    strncpy((char*)nodes[3].alias_name, "emp_name", 51);

    EZ_RL_LINK_DESC links[1];
    memset(&links[0], 0, sizeof(EZ_RL_LINK_DESC));
    links[0].parent_ebf_index     = 0;
    links[0].child_ebf_index      = 1;
    links[0].fk_field_count       = 1;
    links[0].parent_fk_offsets[0] = 0;
    links[0].parent_fk_lens[0]    = 4;
    strncpy((char*)links[0].child_tag_name, "idx_dept", sizeof(links[0].child_tag_name) - 1);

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

    /* TEST 1: LEFT JOIN Verification */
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

    /* TEST 2: INNER JOIN Verification */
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

    /* TEST 3: ERL File Save & Load Persistence */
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

/**
 * test_blob_and_quant_subsystem
 * Validates 4-bit vector quantization round-trip, 64KB inline BLOB fields,
 * and sidecar .zbf BLOB storage/retrieval via CLI and direct C ABI.
 */
void test_blob_and_quant_subsystem(void) {
    printf("\n=======================================================\n");
    printf(" [BLOB & QUANT AGENT EXEC] Phase: 64KB Inline, ZBF Sidecar & 4-Bit Quant\n");
    printf("=======================================================\n");

    /* 1. CLI Quantization Round-Trip Test */
    run_test_step("B-1. Verify 4-bit quantization via CLI (TESTQUANT 256)", "TESTQUANT 256");

    /* 2. 64KB Inline BLOB Table Creation & Read/Write */
    run_test_step("B-2. Create table with 64KB inline BLOB field",
                  "CREATE TABLE blob_inline.ebf (id N(4), payload B(65536))");
    run_test_step("B-3. Open blob_inline.ebf", "USE blob_inline.ebf");
    run_test_step("B-4. Show FDT schema for inline BLOB", "SHOW SCHEMA");

    int slot_inline = get_workarea_handle_by_name("blob_inline.ebf");
    if (slot_inline != -1 && g_work_areas[slot_inline].handle != 0) {
        u64 h_inline = g_work_areas[slot_inline].handle;

        /* Build 64KB payload string (65536 'A' bytes) */
        const u32 inline_sz = 65536;
        char* big_csv = (char*)malloc(inline_sz + 32);
        if (big_csv) {
            strcpy(big_csv, "1001,");
            memset(big_csv + 5, 'A', inline_sz);
            big_csv[5 + inline_sz] = '\0';

            int st_app = ez.ez_db_append(h_inline, big_csv, 1, (ez_pstr)",");
            ez.ez_db_commit(h_inline);
            printf("  [Inline 64KB Append] Status: %d\n", st_app);
            free(big_csv);
        }

        run_test_step("B-5. Move to first inline BLOB record", "TOP");
        run_test_step("B-6. Inspect 64KB inline BLOB via GETBLOB", "GETBLOB payload 0");
    }

    /* 3. Sidecar .zbf BLOB Table Creation, Quantized Vector Write & Retrieval */
    run_test_step("B-7. Create table with Sidecar .zbf BLOB field",
                  "CREATE TABLE blob_sidecar.ebf (id N(4), vec_zbf B(24) ZBF)");
    run_test_step("B-8. Open blob_sidecar.ebf", "USE blob_sidecar.ebf");
    run_test_step("B-9. Show FDT schema for Sidecar ZBF BLOB", "SHOW SCHEMA");

    int slot_zbf = get_workarea_handle_by_name("blob_sidecar.ebf");
    if (slot_zbf != -1 && g_work_areas[slot_zbf].handle != 0) {
        u64 h_zbf = g_work_areas[slot_zbf].handle;

        /* Append base row and populate sidecar ZBF payload via REPLACE */
        run_test_step("B-10. Append base record to blob_sidecar.ebf", "APPEND \"2001,\"");
        run_test_step("B-11. Move to row 1", "TOP");

        const char* zbf_sample = "ZBF_SIDECAR_PAYLOAD_STREAM_0123456789ABCDEF";
        int st_rep = ez.ez_db_replace(h_zbf, 1, "vec_zbf", zbf_sample);
        ez.ez_db_commit(h_zbf);
        printf("  [Sidecar ZBF Replace] Status: %d\n", st_rep);

        run_test_step("B-12. Retrieve Sidecar ZBF BLOB via GETBLOB", "GETBLOB vec_zbf 0");
    }
}

/**
 * test_schema_evolution_and_reorg
 * Validates dual-path schema evolution (Fast Path on empty table vs. Reorg Path
 * on populated table), snapshot backup generation, CSV exception routing,
 * UNIQUE blank-key filtering, and EDX index rebuild via EZ-Shell commands.
 */
void test_schema_evolution_and_reorg(void) {
    printf("\n=======================================================\n");
    printf(" [ALTER & REORG AGENT EXEC] Phase: Schema Evolution & CSV Reorg\n");
    printf("=======================================================\n");

    /* Clean up leftover test files from previous test runs */
    remove("alter_demo.ebf");
    remove("alter_demo_idx_code.edx");

    /* 1. Create empty table & unique index, then test Fast Path (total_recs == 0) */
    run_test_step("A-1. Create table alter_demo.ebf for schema evolution test",
                  "CREATE TABLE alter_demo.ebf (code C(6), amount N(10,2), legacy_note C(16))");
    run_test_step("A-2. Open alter_demo.ebf", "USE alter_demo.ebf");
    run_test_step("A-3. Create UNIQUE index idx_code on code",
                  "CREATE INDEX idx_code ON alter_demo (code) UNIQUE");

    /* Fast Path: Table has 0 records -> atomic header FDT update only (add dept C(8)) */
    run_test_step("A-4. Fast Path ALTER on empty table (add column dept C(8))",
                  "ALTER TABLE alter_demo.ebf (code C(6), amount N(10,2), legacy_note C(16), dept C(8))");
    run_test_step("A-5. Verify updated schema on empty table (SHOW SCHEMA)", "SHOW SCHEMA");

    /* 2. Populate test records covering compatible, dropped-field data, and blank unique key */
    /* Row 1: Compatible record (legacy_note is empty -> should survive reorg) */
    run_test_step("A-6. Append compatible record C001 (empty legacy_note)",
                  "APPEND \"C001,1200.50,,SALES\"");
    /* Row 2: Dropped field has non-empty value -> must export to _reorg_<datetime>.csv */
    run_test_step("A-7. Append record C002 with non-empty legacy_note (triggers CSV export)",
                  "APPEND \"C002,3400.00,OLD_MEMO_DATA,ENG\"");
    /* Row 3: Blank UNIQUE key -> must be rejected from .ebf and exported to CSV */
    run_test_step("A-8. Append record with blank code key (triggers UNIQUE blank-key CSV export)",
                  "APPEND \",999.00,,HR\"");
    /* Row 4: Compatible record for widened key & index rebuild verification */
    run_test_step("A-9. Append compatible record C004",
                  "APPEND \"C004,5800.75,,OPS\"");
    run_test_step("A-10. Commit initial 4 records to disk", "COMMIT");
    run_test_step("A-11. Verify record count is 4 before Reorg (TOTAL)", "TOTAL");

    /* 3. Reorg Path: Widen code C(6)->C(12), drop legacy_note, add status C(4), with BACKUP */
    run_test_step("A-12. Reorg Path ALTER with snapshot BACKUP (widen code, drop legacy_note, add status)",
                  "ALTER TABLE alter_demo.ebf (code C(12), amount N(10,2), dept C(8), status C(4)) BACKUP");

    /* 4. Verify post-reorg schema, retained record count (2 rows), and rebuilt EDX index */
    run_test_step("A-13. Verify post-reorg schema layout (SHOW SCHEMA)", "SHOW SCHEMA");
    run_test_step("A-14. Verify retained active record count is 2 (TOTAL)", "TOTAL");
    run_test_step("A-15. Verify rebuilt index metadata (SHOW TAGS)", "SHOW TAGS");
    run_test_step("A-16. Seek C004 via rebuilt index idx_code", "SEEK idx_code C004");
    run_test_step("A-17. Verify FOUND flag after reorg index seek", "FOUND");
    run_test_step("A-18. Inspect retained record C004 (SHOW RECORD)", "SHOW RECORD");

    run_test_step("A-19. Close alter_demo.ebf", "CLOSE alter_demo.ebf");
}

int main(void) {
    printf("\n  +---------------------------------------------------+\n");
    printf("  | EZ-Shell Comprehensive CLI Command Test Agent     |\n");
    printf("  +---------------------------------------------------+\n\n");

    #ifdef _WIN32
        const char* lib_name = "ez_dbengine.dll";
    #elif __APPLE__
        const char* lib_name = "libez_dbengine.dylib";
    #else
        const char* lib_name = "./libez_dbengine.so";
    #endif

    printf("Loading engine library [%s] for Test Agent...\n", lib_name);
    if (load_ez_engine_symbols(lib_name) != 0) {
        printf("FATAL: Failed to load dynamic library '%s'. Please check file path.\n", lib_name);
        return 1;
    }

    /* ================================================================= */
    /* PHASE 1: Data Table Creation and Structural Operations Testing    */
    /* ================================================================= */
    run_test_step("1-1. Create the master table", "CREATE TABLE master.ebf (dept_id C(4), dept_name C(20))");
    run_test_step("1-2. Create a child table", "CREATE TABLE child.ebf (emp_id C(4), dept_id C(4), emp_name C(15))");
    run_test_step("1-3. Create an independent test table", "CREATE TABLE staff.ebf (id N(4), name C(20), salary N(8,2))");

    /* ===================================================================================== */
    /* PHASE 2: Testing of Database Opening (USE / OPEN) and Workspace Switching (SELECT)    */
    /* ===================================================================================== */
    run_test_step("2-1. Open the master table", "USE master.ebf");
    run_test_step("2-2. Open the Child table", "USE child.ebf");
    run_test_step("2-3. Open staff.ebf using the OPEN command alias.", "OPEN staff.ebf");
    run_test_step("2-4. Review all currently open WorkAreas", "SHOW DB");
    run_test_step("2-5. Switch back to the staff database", "SELECT staff.ebf");
    run_test_step("2-6. Review the column structure (FDT) of the `staff` table", "SHOW SCHEMA");

    /* ===================================================================================== */
    /* PHASE 3: Data Writing (APPEND / ROWREPLACE) and Reading/Inspection (SHOW) Tests       */
    /* ===================================================================================== */
    run_test_step("3-1. Add the first employee entry (APPEND)", "APPEND \"1001,Alice,55000.00\"");
    run_test_step("3-2. Add a second employee entry (APPEND)", "APPEND \"1002,Bob,62000.00\"");
    run_test_step("3-3. Add a third employee entry (APPEND)", "APPEND \"1003,Charlie,71000.00\"");
    run_test_step("3-4. Add 4th employee (APPEND)", "APPEND \"1004,David,48000.00\"");
    run_test_step("3-5. Commit writes to disk (COMMIT)", "COMMIT");
    run_test_step("3-6. Total Number of records (TOTAL/LASTREC)", "TOTAL");
    run_test_step("3-7. Display the data for the record where the cursor is currently positioned.", "SHOW RECORD");

    /* ===================================================================================== */
    /* PHASE 4: Cursor Navigation Test (TOP, BOTTOM, SKIP, GOTO, RECNO, BOF, EOF)            */
    /* ===================================================================================== */
    run_test_step("4-1. Move to the first entry (TOP)", "TOP");
    run_test_step("4-2. Check current record id (RECNO)", "RECNO");
    run_test_step("4-3. Check the BOF flag", "BOF");
    run_test_step("4-4. Move down 2 strokes (SKIP 2)", "SKIP 2");
    run_test_step("4-5. Check current record id (RECNO)", "RECNO");
    run_test_step("4-6. Move to the last record (BOTTOM)", "BOTTOM");
    run_test_step("4-7. Check current record id (RECNO)", "RECNO");
    run_test_step("4-8. Attempt to trigger EOF at the final downward stroke (SKIP 1)", "SKIP 1");
    run_test_step("4-9. Check the EOF flag", "EOF");
    run_test_step("4-10. Jump directly to the 2nd entry (GOTO 2)", "GOTO 2");
    run_test_step("4-11. Showing item 2", "SHOW RECORD");

    /* ============================================================================================== */
    /* PHASE 5: Testing Single-Column Modification (REPLACE) and Full-Row Replacement (ROWREPLACE)    */
    /* ============================================================================================== */
    run_test_step("5-1. Modify field salary (REPLACE)", "REPLACE salary 65000.00");
    run_test_step("5-2. Review the modified record", "SHOW RECORD");
    run_test_step("5-3. Row replacement (ROWREPLACE)", "ROWREPLACE \"1002,Robert,66000.00\"");
    run_test_step("5-4. Review records for the entire row following replacement", "SHOW RECORD");

    /* ============================================================================================== */
    /* PHASE 6: Soft Delete (DELETE), Recall (RECALL), and Pack (PACK) Testing                        */
    /* ============================================================================================== */
    run_test_step("6-0. Check current record id (RECNO)", "RECNO");
    run_test_step("6-0a. Check the EOF flag", "EOF");
    run_test_step("6-0b. Check the BOF flag", "BOF");
    run_test_step("6-1. Delete current record (DELETE)", "DELETE");
    run_test_step("6-2. Restore currently deleted records (RECALL)", "RECALL");
    run_test_step("6-3. Delete the current record again (DELETE)", "DELETE");
    run_test_step("6-4. Number of entities removed/deleted (PACK)", "PACK");
    run_test_step("6-5. Check the total number of records after packing (TOTAL)", "TOTAL");

    /* ============================================================================================== */
    /* PHASE 7: Indexing and Multi-Track ORDER (ID / Name / Natural) Testing                          */
    /* ============================================================================================== */
    run_test_step("7-1. Create an ascending index on the 'name' field.", "CREATE INDEX idx_name ON staff (name)");
    run_test_step("7-2. Examine all EDX indexes for the data table (SHOW TAGS)", "SHOW TAGS");
    run_test_step("7-2a. Examine table indexes and Expression (SHOW INDEX)", "SHOW INDEX");
    run_test_step("7-2b. Test standalone shortcut commands (INDEX)", "INDEX");
    run_test_step("7-3. Check current order status", "ORDER");
    run_test_step("7-4. Switch to index 1 via Slot ID (ORDER 1)", "ORDER 1");
    run_test_step("7-5. Move index position to the first record (TOP)", "TOP");
    run_test_step("7-6. Display the first record under the current index (should be sorted alphabetically)", "SHOW RECORD");
    run_test_step("7-7. Switch back to entity order (ORDER 0)", "ORDER 0");
    run_test_step("7-8. Move entity sequence to the first entry (TOP)", "TOP");
    run_test_step("7-9. Display the first record in the entity sequence", "SHOW RECORD");
    run_test_step("7-10. Switch index via Tag Name (ORDER idx_name)", "ORDER idx_name");
    run_test_step("7-11. Verify the state after switching the Tag Name", "ORDER");
    /* --- Added: GETINDEXKEY verification test --- */
    run_test_step("7-12. Testing GETINDEXKEY (parsing the current Active Tag: idx_name)）", "GETINDEXKEY");
    run_test_step("7-13. Testing GETINDEXKEY via Slot ID lookup (GETINDEXKEY 1)", "GETINDEXKEY 1");
    run_test_step("7-14. Testing GETINDEXKEY: Querying via Tag Name (GETINDEXKEY idx_name)", "GETINDEXKEY idx_name");
    run_test_step("7-15. GETINDEXKEY dual-parameter validation test passed (GETINDEXKEY 1 idx_name)", "GETINDEXKEY 1 idx_name");
    run_test_step("7-16. Testing the error-prevention mechanism for conflicting dual parameters in GETINDEXKEY (GETINDEXKEY 2 idx_name)", "GETINDEXKEY 2 idx_name");
    run_test_step("7-17. Testing GETINDEXKEY with a non-existent slot(GETINDEXKEY 5)", "GETINDEXKEY 5");

    /* ============================================================================================== */
    /* PHASE 8: Positioning Query Test (LOCATE and SEEK)                                              */
    /* ============================================================================================== */
    run_test_step("8-1. Use SEEK for quick queries Bob (Robert)", "SEEK idx_name Robert");
    run_test_step("8-2. Check the FOUND flag", "FOUND");
    run_test_step("8-3. Display the record found after a SEEK operation", "SHOW RECORD");
    run_test_step("8-4. Switch back to natural order (ORDER 0)", "ORDER 0");
    run_test_step("8-5. Move to the first record LOCATE", "TOP");
    run_test_step("8-6. Perform a sequential search using LOCATE name=Alice", "LOCATE name Alice");
    run_test_step("8-7. Check whether LOCATE results in a hit (FOUND)", "FOUND");
    run_test_step("8-8. Display records found by LOCATE", "SHOW RECORD");

    /* ============================================================================================== */
    /* PHASE 9: Clear the `staff` table (CLOSE / ZAP)                                                 */
    /* ============================================================================================== */
    run_test_step("9-1. Delete all data from the 'staff' table. (ZAP)", "ZAP");
    run_test_step("9-2. Number of records after ZAP check (TOTAL)", "TOTAL");
    run_test_step("9-3. Close the staff table (CLOSE)", "CLOSE staff.ebf");

    /* ============================================================================================== */
    /* PHASE 10: Complete Test Procedure for Existing Master-Child Associated Views (ERL)             */
    /* ============================================================================================== */
    run_test_step("10-1. Create a `dept_id` index for `Child`", "SELECT child.ebf");
    run_test_step("10-2. Create an index for the Child relation", "CREATE INDEX idx_dept ON child (dept_id)");

    run_test_step("10-3. Switch back to Master and write the department data", "SELECT master.ebf");
    run_test_step("10-4. Write to Department A", "APPEND \"D01,研發部\"");
    run_test_step("10-5. Write to Department B", "APPEND \"D02,業務部\"");
    run_test_step("10-6. Write unmatched department C (check JOIN)", "APPEND \"D03,財務部\"");

    run_test_step("10-7. Switch to Child and write employee data", "SELECT child.ebf");
    run_test_step("10-8. Add employee 1 (belonging to D01)", "APPEND \"E001,D01,張三\"");
    run_test_step("10-9. Add employee 2 (belonging to D01)", "APPEND \"E002,D01,李四\"");
    run_test_step("10-10. Add employee 3 (belonging to D02)", "APPEND \"E003,D02,王五\"");

    run_test_step("10-11. Switch back to the Master branch to prepare for correlation-based localization.", "SELECT master.ebf");
    run_test_step("10-12. Build the Master index", "CREATE INDEX idx_did ON master (dept_id) UNIQUE");
    run_test_step("10-13. Search for the D01 department of Master", "SEEK idx_did D01");
    run_test_step("10-14. Confirm that the Master has been successfully located. (RECNO)", "RECNO");

    // Actual execution of ERL View creation and verification
    test_and_dump_erl_relation();

    // Execution of 64KB Inline BLOB, Sidecar ZBF, and Quantization tests
    test_blob_and_quant_subsystem();
    
    // Execution of Dual-Path Schema Evolution (ALTER TABLE) & CSV Reorg tests
    test_schema_evolution_and_reorg();
    
    /* ============================================================================================== */
    /* PHASE 11: System Cleanup and Safe Exit                                                         */
    /* ============================================================================================== */
    run_test_step("11-1. Close all remaining databases", "CLOSE");
    run_test_step("11-2. Exit Test Agent (EXIT)", "EXIT");

    return 0;
}