/* =================================================================================
 * 📁 FILE: ez_relation_mgr.c
 * ---------------------------------------------------------------------------------
 * EZ_RELATION SUBSYSTEM & HANDLE MANAGER (ALL-IN-ONE MODULE)
 * ---------------------------------------------------------------------------------
 * ARCHITECTURE OVERVIEW:
 *  This single module contains the complete Relation View subsystem, unifying:
 *   1. Internal Pipeline Logic: Table instantiation, JOIN mode setup, EBF binding,
 *      field projection nodes, and link setup (Supports Single & Composite Keys).
 *   2. Strict 1:1 Key Geometry Audit: Universal verification enforcing exact physical
 *      equivalence between Parent FK fields and Child EDX Tag fields. Supports both
 *      Single Keys (N=1) and Composite Keys (1 <= N <= 8).
 *   3. Cascade Seek Engine: Executes 1:1 pointer-array EDX seeks and payload stitching.
 *   4. Global Handle Manager: Thread-safe handle mapping (g_relation_map) and lookup.
 *
 * ---------------------------------------------------------------------------------
 * JOIN MODE DIFFERENCES (join_mode):
 * ---------------------------------------------------------------------------------
 *  - EZ_RL_JOIN_LEFT (Left Outer Join / Default):
 *    Preserves every record from the driving Master EBF table. If a Child EDX seek
 *    fails (Key not found), child projected fields are automatically filled with
 *    blank padding spaces (0x20), and the master record is still outputted into
 *    the result vector.
 *
 *  - EZ_RL_JOIN_INNER (Inner Join / Strict Equivalence):
 *    Strictly matches Master and Child records. During retrieval, if seek fails on
 *    ANY child table, the current master record is immediately skipped and omitted
 *    from the result vector, ensuring 100% record existence across all linked tables.
 *
 * ---------------------------------------------------------------------------------
 * ONE-SHOT API ENCAPSULATION & SYMMETRY:
 * ---------------------------------------------------------------------------------
 *  Creation and destruction follow strict high-level API symmetry:
 *   - Creation:    u64 hRel = ez_rl_build_view(&desc);
 *   - Destruction: ez_rl_destroy_view(hRel);
 *
 * RESOURCE OWNERSHIP & TEARDOWN BOUNDARIES (Who Opens, Who Frees):
 *  - EBF File Handles (h_ebf_array): Owned entirely by the Caller (via ez_dbuse).
 *    This module NEVER calls ez_dbclose() on external handles, even if view creation
 *    fails during ez_rl_build_view().
 *  - Relation Table Context (rel): Owned by the Relation Subsystem.
 *    If ez_rl_build_view() fails at any stage (e.g., key geometry mismatch), it
 *    automatically frees internal relation memory (ez_rl_free) and returns 0,
 *    leaving external EBF handles completely untouched and safe.
 *
 * ---------------------------------------------------------------------------------
 * USAGE EXAMPLE (Symmetrical High-Level API Pair):
 * ---------------------------------------------------------------------------------
 *  // 1. Caller opens physical tables (Caller maintains ownership)
 *  u64 hMaster = ez_dbuse("customer.ebf", NULL);
 *  u64 hChild  = ez_dbuse("orders.ebf", NULL);
 *  u64 ebfs[]  = { hMaster, hChild };
 *
 *  // 2. Declarative descriptors setup
 *  EZ_RL_NODE_DESC nodes[] = {
 *      { 0, "CUST_ID",   "CUSTOMER_ID"   },
 *      { 1, "ORDER_NO",  "ORDER_NUMBER"  }
 *  };
 *
 *  EZ_RL_LINK_DESC links[] = {
 *      {
 *          .parent_ebf_index  = 0,
 *          .child_ebf_index   = 1,
 *          .fk_field_count    = 2,            // 1 for Single Key, >1 for Composite Key 
 *          .parent_fk_offsets = { 0, 10 },
 *          .parent_fk_lens    = { 10, 6 },
 *          .child_tag_name    = "TAG_CUST_DEPT"
 *      }
 *  };
 *
 *  EZ_RL_VIEW_DESC view_desc = {
 *      .relation_name = "CustomerOrdersView",
 *      .join_mode     = EZ_RL_JOIN_LEFT,     // Choose EZ_RL_JOIN_LEFT or EZ_RL_JOIN_INNER 
 *      .h_ebf_array   = ebfs,
 *      .ebf_count     = 2,
 *      .nodes         = nodes,
 *      .node_count    = 2,
 *      .links         = links,
 *      .link_count    = 1
 *  };
 *
 *  // 3. One-shot symmetrical build API
 *  u64 hRel = ez_rl_build_view(&view_desc);
 *  if (hRel == 0) {
 *      // Build failed (e.g. key geometry mismatch). Internal relation memory was
 *      // automatically cleaned up. External hMaster & hChild remain untouched.
 *      ez_dbclose(hMaster);
 *      ez_dbclose(hChild);
 *      return;
 *  }
 *
 *  // ... Query records via hRel ...
 *
 *  // 4. Symmetrical Teardo
 *  ez_rl_destroy_view(hRel); // Symmetrical API pairing for ez_rl_build_view 
 *  ez_dbclose(hMaster);      // Caller closes physical table 1 
 *  ez_dbclose(hChild);       // Caller closes physical table 2 
 * =================================================================================
 */

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#ifndef EZ_ENGINE_EXPORTS
#define EZ_ENGINE_EXPORTS
#endif

#include <stdlib.h>
#include <string.h>

#include "ez_relation_mgr.h"

#if defined(_WIN32)
    #include <windows.h>
    typedef CRITICAL_SECTION ez_mutex_t;
    #define _ez_mutex_init(m)   InitializeCriticalSection(m)
    #define _ez_mutex_lock(m)   EnterCriticalSection(m)
    #define _ez_mutex_unlock(m) LeaveCriticalSection(m)
    #define _ez_mutex_free(m)   DeleteCriticalSection(m)
#else
    #include <pthread.h>
    typedef pthread_mutex_t ez_mutex_t;
    #define _ez_mutex_init(m)   pthread_mutex_init(m, NULL)
    #define _ez_mutex_lock(m)   pthread_mutex_lock(m)
    #define _ez_mutex_unlock(m) pthread_mutex_unlock(m)
    #define _ez_mutex_free(m)   pthread_mutex_destroy(m)
#endif

/* External Engine Core Helper Prototypes */
extern EZ_WORKAREA* _ez_get_workarea(u64 h_ebf);
extern EZ_STATUS    ez_get_record(u64 h_ebf, void* buffer, u32 buf_size, ez_bool is_raw);
extern EZ_STATUS    ez_dbseek_by_tag_array(u64 h_ebf, const ez_char* tag_name, ez_pcvoid key_values[]);
extern EZ_API s32 _platform_open(EZ_WORKAREA* wa, ez_pcstr path, ez_bool mount_schema);
extern EZ_API ez_void _platform_close(EZ_WORKAREA* wa);
extern EZ_API ez_pvoid _platform_open_raw(ez_pcstr path);
extern EZ_API ez_void _platform_close_raw(ez_pvoid hFile);
extern EZ_API EZ_STATUS _platform_read_raw(ez_pvoid hFile, u64 offset, ez_pcvoid buffer, u32 len);
extern EZ_API EZ_STATUS ez_dbgotop(const u64 h);

/* ===================================================================== */
/* GLOBAL SUBSYSTEM STATE & LOCKS                                       */
/* ===================================================================== */

static EZ_RELATION_ENTRY g_relation_map[MAX_RELATION_VIEWS];
static ez_mutex_t        g_rel_mgr_lock;
static ez_bool           g_mgr_initialized = ez_false;

static void _ez_rl_mgr_lock(void)   { _ez_mutex_lock(&g_rel_mgr_lock); }
static void _ez_rl_mgr_unlock(void) { _ez_mutex_unlock(&g_rel_mgr_lock); }

static void _ez_rl_lock(EZ_RELATION_TABLE* rel) {
    if (rel && rel->lock) _ez_mutex_lock((ez_mutex_t*)rel->lock);
}
static void _ez_rl_unlock(EZ_RELATION_TABLE* rel) {
    if (rel && rel->lock) _ez_mutex_unlock((ez_mutex_t*)rel->lock);
}

/* Internal Private 64-bit FNV-1a Hash (Self-contained, resolves LNK2019) */
static u64 _ez_rl_fnv1a_64(const void* data, size_t len) {
    const u8* bytes = (const u8*)data;
    u64 hash = 0xcbf29ce484222325ULL;
    for (size_t i = 0; i < len; i++) {
        hash ^= bytes[i];
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

/* ===================================================================== */
/* SUBSYSTEM LIFECYCLE INITIALIZATION                                    */
/* ===================================================================== */

EZ_API EZ_STATUS ez_rl_mgr_init(void) {
    if (g_mgr_initialized) return EZ_SUCCESS;

    _ez_mutex_init(&g_rel_mgr_lock);
    memset(g_relation_map, 0, sizeof(g_relation_map));
    g_mgr_initialized = ez_true;

    return EZ_SUCCESS;
}

EZ_API EZ_STATUS ez_rl_mgr_cleanup(void) {
    if (!g_mgr_initialized) return EZ_SUCCESS;

    _ez_rl_mgr_lock();
    for (u32 i = 0; i < MAX_RELATION_VIEWS; i++) {
        if (g_relation_map[i].p_rel) {
            EZ_RELATION_TABLE* rel = (EZ_RELATION_TABLE*)g_relation_map[i].p_rel;
            if (rel->lock) {
                _ez_mutex_free((ez_mutex_t*)rel->lock);
                free(rel->lock);
            }
            free(rel);
        }
    }
    memset(g_relation_map, 0, sizeof(g_relation_map));
    _ez_rl_mgr_unlock();

    _ez_mutex_free(&g_rel_mgr_lock);
    g_mgr_initialized = ez_false;

    return EZ_SUCCESS;
}

/* ===================================================================== */
/* INTERNAL CONTEXT CREATION & CONFIGURATION PIPELINE                    */
/* ===================================================================== */

static EZ_RELATION_TABLE* ez_rl_create(const ez_char* relation_name) {
    if (!relation_name || strlen(relation_name) == 0) return EZ_NULL;

    EZ_RELATION_TABLE* rel = (EZ_RELATION_TABLE*)calloc(1, sizeof(EZ_RELATION_TABLE));
    if (!rel) return EZ_NULL;

    rel->lock = malloc(sizeof(ez_mutex_t));
    if (!rel->lock) {
        free(rel);
        return EZ_NULL;
    }
    _ez_mutex_init((ez_mutex_t*)rel->lock);

    rel->header.magic = 0x004C4552; /* 'REL\0' */
    strncpy(rel->header.name, relation_name, 63);
    rel->header.join_mode = EZ_RL_JOIN_LEFT;

    return rel;
}

static void ez_rl_free(EZ_RELATION_TABLE* rel) {
    if (!rel) return;
    if (rel->lock) {
        _ez_mutex_free((ez_mutex_t*)rel->lock);
        free(rel->lock);
    }
    free(rel);
}

static EZ_STATUS ez_rl_set_join_mode(EZ_RELATION_TABLE* rel, EZ_RL_JOIN_MODE mode) {
    if (!rel) return EZ_ERR_PARAM;
    rel->header.join_mode = mode;
    return EZ_SUCCESS;
}

static EZ_STATUS ez_rl_bind_ebf(EZ_RELATION_TABLE* rel, u64 h_ebf, u16* assigned_index) {
    if (!rel || h_ebf == 0 || h_ebf == EZ_INVALID_HASH) return EZ_ERR_PARAM;

    _ez_rl_lock(rel);
    if (rel->header.ebf_count >= EZ_MAX_REL_EBF) {
        _ez_rl_unlock(rel);
        return EZ_ERR_OUT_OF_RANGE;
    }

    u16 idx = rel->header.ebf_count;
    rel->ebf_handles[idx] = h_ebf;
    rel->header.ebf_count++;

    if (assigned_index) *assigned_index = idx;

    _ez_rl_unlock(rel);
    return EZ_SUCCESS;
}

static EZ_STATUS ez_rl_add_node_explicit(EZ_RELATION_TABLE* rel, u16 ebf_index, const ez_char* field_name, const ez_char* alias_name) {
    if (!rel || !field_name || ebf_index >= rel->header.ebf_count) return EZ_ERR_PARAM;

    _ez_rl_lock(rel);
    if (rel->header.node_count >= EZ_MAX_REL_NODES) {
        _ez_rl_unlock(rel);
        return EZ_ERR_OUT_OF_RANGE;
    }

    EZ_WORKAREA* wa = _ez_get_workarea(rel->ebf_handles[ebf_index]);
    if (!wa) {
        _ez_rl_unlock(rel);
        return EZ_ERR_INVALID_WA;
    }

    const EZ_FIELD_NODE* target_fdt = EZ_NULL;
    for (u32 f = 0; f < wa->header.field_count; f++) {
        const EZ_FIELD_NODE* fdt = &wa->header.fdt_pool[f];
        if (strncmp(field_name, fdt->name, EZ_FILED_NAME_SIZE) == 0) {
            target_fdt = fdt;
            break;
        }
    }

    if (!target_fdt) {
        _ez_rl_unlock(rel);
        return EZ_ERR_INVALID_FIELD;
    }

    EZ_REL_FIELD_NODE* node = &rel->node_list[rel->header.node_count];
    node->ebf_index  = ebf_index;
    strncpy(node->name, field_name, EZ_FILED_NAME_SIZE - 1);    
    strncpy(node->alias, (alias_name && strlen(alias_name) > 0) ? alias_name : field_name, EZ_FILED_NAME_SIZE - 1);    
    node->src_offset = (u16)target_fdt->offset;
    node->len        = (u16)target_fdt->len;
    node->type       = (u16)target_fdt->type;

    rel->header.total_view_record_len += (u16)target_fdt->len;
    rel->header.node_count++;

    _ez_rl_unlock(rel);
    return EZ_SUCCESS;
}

static EZ_STATUS ez_rl_add_link_composite(EZ_RELATION_TABLE* rel, u16 parent_idx, u16 child_idx,
                                          const u16 parent_fk_offsets[], const u16 parent_fk_lens[],
                                          u8 fk_field_count, const ez_char* child_tag_name) {
    if (!rel || !child_tag_name || fk_field_count == 0 || fk_field_count > 8) return EZ_ERR_PARAM;
    if (parent_idx >= rel->header.ebf_count || child_idx >= rel->header.ebf_count) return EZ_ERR_PARAM;

    _ez_rl_lock(rel);
    if (rel->header.link_count >= EZ_MAX_REL_LINKS) {
        _ez_rl_unlock(rel);
        return EZ_ERR_OUT_OF_RANGE;
    }

    EZ_RELATION_LINK* link = &rel->links[rel->header.link_count];
    link->parent_ebf_index = parent_idx;
    link->child_ebf_index  = child_idx;
    link->fk_field_count   = fk_field_count;
    strncpy(link->child_tag_name, child_tag_name, 47);    

    for (u8 f = 0; f < fk_field_count; f++) {
        link->parent_fk_offsets[f] = (u16)parent_fk_offsets[f];
        link->parent_fk_lens[f]    = (u16)parent_fk_lens[f];
    }

    rel->header.link_count++;
    _ez_rl_unlock(rel);
    return EZ_SUCCESS;
}

/* ===================================================================== */
/* STRICT 1:1 GEOMETRY AUDITOR VERIFICATION                              */
/* ===================================================================== */

static EZ_STATUS ez_rl_verify(EZ_RELATION_TABLE* rel) {
    if (!rel) return EZ_ERR_PARAM;

    _ez_rl_lock(rel);

    const u16 ebf_count  = rel->header.ebf_count;
    const u16 node_count = rel->header.node_count;
    const u16 link_count = rel->header.link_count;

    EZ_WORKAREA* ebf_was[EZ_MAX_REL_EBF] = { EZ_NULL };

    /* 1. Verify EBF WorkAreas */
    for (u16 i = 0; i < ebf_count; i++) {
        const u64 h_ebf = rel->ebf_handles[i];
        if (h_ebf == EZ_INVALID_HASH || h_ebf == 0) {
            _ez_rl_unlock(rel);
            return EZ_ERR_INVALID_HANDLE;
        }

        EZ_WORKAREA* wa = _ez_get_workarea(h_ebf);
        if (!wa || wa->header.magic != 0x00464245) {
            _ez_rl_unlock(rel);
            return EZ_ERR_INVALID_WA;
        }
        ebf_was[i] = wa;
    }

    /* 2. Verify Field Projection Nodes */
    for (u16 n = 0; n < node_count; n++) {
        const EZ_REL_FIELD_NODE* node = &rel->node_list[n];
        if (node->ebf_index >= ebf_count) {
            _ez_rl_unlock(rel);
            return EZ_ERR_PARAM;
        }

        EZ_WORKAREA* wa = ebf_was[node->ebf_index];
        ez_bool field_found = ez_false;

        for (u32 f = 0; f < wa->header.field_count; f++) {
            const EZ_FIELD_NODE* fdt = &wa->header.fdt_pool[f];
            if (strncmp(node->name, fdt->name, EZ_FILED_NAME_SIZE) == 0) {
                field_found = ez_true;
                if (node->src_offset != fdt->offset || node->len != fdt->len || node->type != fdt->type) {
                    _ez_rl_unlock(rel);
                    return EZ_ERR_SCHEMA;
                }
                break;
            }
        }

        if (!field_found) {
            _ez_rl_unlock(rel);
            return EZ_ERR_INVALID_FIELD;
        }
    }

    /* 3. Strict 1:1 Key Geometry Auditor (Single or Composite Keys) */
    for (u16 l = 0; l < link_count; l++) {
        const EZ_RELATION_LINK* link = &rel->links[l];
        if (link->parent_ebf_index >= ebf_count || link->child_ebf_index >= ebf_count) {
            _ez_rl_unlock(rel);
            return EZ_ERR_PARAM;
        }

        EZ_WORKAREA* parent_wa = ebf_was[link->parent_ebf_index];
        EZ_WORKAREA* child_wa  = ebf_was[link->child_ebf_index];

        u32 total_parent_fk_len = 0;
        for (u8 f = 0; f < link->fk_field_count; f++) {
            if ((u32)link->parent_fk_offsets[f] + link->parent_fk_lens[f] > EZ_DATA_SIZE_BY(parent_wa)) {
                _ez_rl_unlock(rel);
                return EZ_ERR_SCHEMA;
            }
            total_parent_fk_len += link->parent_fk_lens[f];
        }

        const EZ_TAG_INFO* child_tag = EZ_NULL;
        for (u32 t = 0; t < EZ_MAX_TAGS; t++) {
            const EZ_TAG_INFO* tag = &child_wa->header.inline_tags[t];
            if (tag->tag_name[0] != '\0' && strncmp(link->child_tag_name, tag->tag_name, 64) == 0) {
                child_tag = tag;
                break;
            }
        }

        if (!child_tag) {
            _ez_rl_unlock(rel);
            return EZ_ERR_NOT_FOUND;
        }

        /* Rule 1: Field count 1:1 match */
        if (link->fk_field_count != child_tag->field_count) {
            _ez_rl_unlock(rel);
            return EZ_ERR_KEY_MISMATCH;
        }

        /* Rule 2: Total key byte length 1:1 match */
        if (total_parent_fk_len != child_tag->key_len) {
            _ez_rl_unlock(rel);
            return EZ_ERR_KEY_MISMATCH;
        }

        /* Rule 3: Individual field byte lengths 1:1 match in sequence */
        for (u8 f = 0; f < link->fk_field_count; f++) {
            if (link->parent_fk_lens[f] != child_tag->field_lens[f]) {
                _ez_rl_unlock(rel);
                return EZ_ERR_KEY_MISMATCH;
            }
        }
    }

    rel->is_frozen = 1;
    _ez_rl_unlock(rel);
    return EZ_SUCCESS;
}

/* ===================================================================== */
/* HANDLE REGISTRATION AND LOOKUP                                       */
/* ===================================================================== */

EZ_API u64 ez_rl_register(void* rel_ptr) {
    if (!rel_ptr) return 0;
    EZ_RELATION_TABLE* rel = (EZ_RELATION_TABLE*)rel_ptr;

    if (!g_mgr_initialized) ez_rl_mgr_init();

    _ez_rl_mgr_lock();

    /* Use internal helper function */
    u64 h_rel = _ez_rl_fnv1a_64(rel->header.name, strlen(rel->header.name));    
    if (h_rel == 0 || h_rel == EZ_INVALID_HASH) h_rel = 0x8888888899999999ULL;

    for (u32 i = 0; i < MAX_RELATION_VIEWS; i++) {
        if (g_relation_map[i].h_relation == h_rel) {
            _ez_rl_mgr_unlock();
            return h_rel;
        }
    }

    for (u32 i = 0; i < MAX_RELATION_VIEWS; i++) {
        if (g_relation_map[i].h_relation == 0) {
            g_relation_map[i].h_relation = h_rel;
            g_relation_map[i].p_rel      = rel;
            g_relation_map[i].ref_count  = 1;

            _ez_rl_mgr_unlock();
            return h_rel;
        }
    }

    _ez_rl_mgr_unlock();
    return 0;
}

EZ_API void* _ez_get_relation_table(const u64 h_rel) {
    if (h_rel == 0 || !g_mgr_initialized) return EZ_NULL;

    _ez_rl_mgr_lock();
    for (u32 i = 0; i < MAX_RELATION_VIEWS; i++) {
        if (g_relation_map[i].h_relation == h_rel) {
            void* p = g_relation_map[i].p_rel;
            _ez_rl_mgr_unlock();
            return p;
        }
    }

    _ez_rl_mgr_unlock();
    return EZ_NULL;
}

/* ===================================================================== */
/* ONE-SHOT SYMMETRICAL APIS                                            */
/* ===================================================================== */

EZ_API u64 ez_rl_build_view(const EZ_RL_VIEW_DESC* desc) {
    if (!desc || !desc->relation_name || !desc->h_ebf_array || desc->ebf_count == 0) {
        return 0;
    }

    /* 1. Instantiate relation context */
    EZ_RELATION_TABLE* rel = ez_rl_create(desc->relation_name);
    if (!rel) return 0;

    /* 2. Configure JOIN mode */
    ez_rl_set_join_mode(rel, desc->join_mode);

    /* 3. Bind EBF handles */
    for (u16 i = 0; i < desc->ebf_count; i++) {
        u16 assigned_idx = 0;
        if (ez_rl_bind_ebf(rel, desc->h_ebf_array[i], &assigned_idx) != EZ_SUCCESS) {
            ez_rl_free(rel); /* Safe Teardown: Cleans relation memory ONLY */
            return 0;
        }
    }

    /* 4. Add projection nodes */
    for (u16 n = 0; n < desc->node_count; n++) {
        const EZ_RL_NODE_DESC* nd = &desc->nodes[n];
        if (ez_rl_add_node_explicit(rel, nd->ebf_index, nd->field_name, nd->alias_name) != EZ_SUCCESS) {
            ez_rl_free(rel);
            return 0;
        }
    }

    /* 5. Add composite relation links */
    for (u16 l = 0; l < desc->link_count; l++) {
        const EZ_RL_LINK_DESC* ld = &desc->links[l];
        if (ez_rl_add_link_composite(rel, ld->parent_ebf_index, ld->child_ebf_index,
                                    ld->parent_fk_offsets, ld->parent_fk_lens,
                                    ld->fk_field_count, ld->child_tag_name) != EZ_SUCCESS) {
            ez_rl_free(rel);
            return 0;
        }
    }

    /* 6. Strict 1:1 geometry audit (Fails if FK != Tag) */
    if (ez_rl_verify(rel) != EZ_SUCCESS) {
        ez_rl_free(rel);
        return 0;
    }

    /* 7. Register to global handle map */
    u64 h_rel = ez_rl_register(rel);
    if (h_rel == 0) {
        ez_rl_free(rel);
        return 0;
    }

    return h_rel;
}

EZ_API EZ_STATUS ez_rl_destroy_view(const u64 h_rel) {
    if (h_rel == 0 || !g_mgr_initialized) return EZ_ERR_PARAM;

    _ez_rl_mgr_lock();
    for (u32 i = 0; i < MAX_RELATION_VIEWS; i++) {
        if (g_relation_map[i].h_relation == h_rel && g_relation_map[i].p_rel != EZ_NULL) {
            EZ_RELATION_TABLE* rel = (EZ_RELATION_TABLE*)g_relation_map[i].p_rel;
            
            ez_rl_free(rel);

            g_relation_map[i].h_relation = 0;
            g_relation_map[i].p_rel      = EZ_NULL;
            g_relation_map[i].ref_count  = 0;

            _ez_rl_mgr_unlock();
            return EZ_SUCCESS;
        }
    }

    _ez_rl_mgr_unlock();
    return EZ_ERR_NOT_FOUND;
}

/* ===================================================================== */
/* CASCADE SEEK & RECORD VECTOR RETRIEVAL                                */
/* ===================================================================== */

static void _ez_rl_blank_payload(EZ_WORKAREA* wa, u8* payload_buf) {
    if (!wa || !payload_buf) return;
    u32 data_size = EZ_DATA_SIZE_BY(wa);
    memset(payload_buf, 0x20, data_size);
}

EZ_API EZ_STATUS ez_rl_get_record_vector(EZ_RELATION_TABLE* rel, u8* out_buffer, u32 request_count, u32* actual_count) {
    if (!rel || !out_buffer || request_count == 0) return EZ_ERR_PARAM;

    _ez_rl_lock(rel);
    if (!rel->is_frozen) {
        _ez_rl_unlock(rel);
        return EZ_ERR_SCHEMA;
    }

    ez_dbgotop(rel->ebf_handles[0]);
    u8 temp_payloads[EZ_MAX_REL_EBF][EZ_MAX_RECORD_SIZE];
    ez_bool ebf_fetched[EZ_MAX_REL_EBF] = { ez_false };

    u32 stitched_count = 0;
    u8* cursor         = out_buffer; 
    ez_bool is_inner    = (rel->header.join_mode == EZ_RL_JOIN_INNER);

    for (u32 r = 0; r < request_count; r++) {
        memset(ebf_fetched, 0, sizeof(ebf_fetched));
        ez_bool skip_master = ez_false;

        /* Step 1: Fetch Master record (Index 0) */
        EZ_STATUS st = ez_get_record(rel->ebf_handles[0], temp_payloads[0], EZ_MAX_RECORD_SIZE, ez_false);
        if (st != EZ_SUCCESS) break;
        ebf_fetched[0] = ez_true;

        /* Step 2: Cascade Seek Child Tables via 1:1 Pointer Array Pass */
        for (u16 l = 0; l < rel->header.link_count; l++) {
            const EZ_RELATION_LINK* link = &rel->links[l];
            const u16 parent_idx = link->parent_ebf_index;
            const u16 child_idx  = link->child_ebf_index;

            if (!ebf_fetched[parent_idx]) {
                ez_get_record(rel->ebf_handles[parent_idx], temp_payloads[parent_idx], EZ_MAX_RECORD_SIZE, ez_false);
                ebf_fetched[parent_idx] = ez_true;
            }

            ez_pcvoid key_values[8] = { EZ_NULL };
            for (u8 f = 0; f < link->fk_field_count; f++) {
                key_values[f] = (ez_pcvoid)(temp_payloads[parent_idx] + link->parent_fk_offsets[f]);
            }

            EZ_STATUS seek_st = ez_dbseek_by_tag_array(
                rel->ebf_handles[child_idx],
                link->child_tag_name,
                key_values
            );

            if (seek_st == EZ_SUCCESS) {
                ez_get_record(rel->ebf_handles[child_idx], temp_payloads[child_idx], EZ_MAX_RECORD_SIZE, ez_false);
            } else {
                if (is_inner) {
                    skip_master = ez_true;
                    break;
                } else {
                    EZ_WORKAREA* child_wa = _ez_get_workarea(rel->ebf_handles[child_idx]);
                    _ez_rl_blank_payload(child_wa, temp_payloads[child_idx]);
                }
            }
            ebf_fetched[child_idx] = ez_true;
        }

        if (skip_master) continue;

        /* Step 3: Projection Payload Stitching */
        for (u16 n = 0; n < rel->header.node_count; n++) {
            const EZ_REL_FIELD_NODE* node = &rel->node_list[n];
            memcpy(cursor, temp_payloads[node->ebf_index] + node->src_offset, node->len);
            cursor += node->len;
        }

        stitched_count++;
    }

    if (actual_count) *actual_count = stitched_count;
    _ez_rl_unlock(rel);

    return EZ_SUCCESS;
}

/* ===================================================================== */
/* ERL FILE PERSISTENCE APIS (UNIFIED PLATFORM I/O INTERFACE)           */
/* ===================================================================== */

/**
 * Export view layout definition struct to an .ERL binary file
 * Uses _platform_open with mount_schema = ez_false to create/truncate physical file.
 */
EZ_API EZ_STATUS ez_rl_save_view_file(const EZ_RL_VIEW_DESC* desc, const ez_char* erl_path) {
    if (!desc || !erl_path || !desc->relation_name || strlen(erl_path) == 0) {
        return EZ_ERR_PARAM;
    }

    EZ_WORKAREA wa;
    memset(&wa, 0, sizeof(EZ_WORKAREA));

    /* Open or create new file via _platform_open (mount_schema = ez_false creates/truncates file) */
    if (_platform_open(&wa, erl_path, ez_false) != EZ_SUCCESS) {
        return EZ_ERR_IO_OPEN;
    }

    u64 offset = 0;

    /* 1. Prepare and write ERL file header */
    EZ_ERL_FILE_HEADER hdr;
    memset(&hdr, 0, sizeof(EZ_ERL_FILE_HEADER));
    hdr.magic      = EZ_ERL_MAGIC;
    hdr.version    = 1;
    hdr.join_mode  = (u16)desc->join_mode;
    hdr.node_count = desc->node_count;
    hdr.link_count = desc->link_count;
    strncpy(hdr.relation_name, desc->relation_name, 63);

    if (_platform_write_raw(wa.io.hFile, offset, &hdr, sizeof(EZ_ERL_FILE_HEADER)) != EZ_SUCCESS) {
        _platform_close(&wa);
        return EZ_ERR_IO_WRITE;
    }
    offset += sizeof(EZ_ERL_FILE_HEADER);

    /* 2. Write projection nodes array */
    if (desc->node_count > 0 && desc->nodes) {
        u32 nodes_bytes = sizeof(EZ_RL_NODE_DESC) * desc->node_count;
        if (_platform_write_raw(wa.io.hFile, offset, desc->nodes, nodes_bytes) != EZ_SUCCESS) {
            _platform_close(&wa);
            return EZ_ERR_IO_WRITE;
        }
        offset += nodes_bytes;
    }

    /* 3. Write relation links array */
    if (desc->link_count > 0 && desc->links) {
        u32 links_bytes = sizeof(EZ_RL_LINK_DESC) * desc->link_count;
        if (_platform_write_raw(wa.io.hFile, offset, desc->links, links_bytes) != EZ_SUCCESS) {
            _platform_close(&wa);
            return EZ_ERR_IO_WRITE;
        }
        offset += links_bytes;
    }

    _platform_close(&wa);
    return EZ_SUCCESS;
}

/**
 * Import .ERL file and spawn active relation handle dynamically
 * Uses _platform_open_raw for read-only raw file extraction.
 */
EZ_API u64 ez_rl_load_view_file(const ez_char* erl_path, const u64* h_ebf_array, u16 ebf_count) {
    if (!erl_path || !h_ebf_array || ebf_count == 0) {
        return 0;
    }

    ez_pvoid hFile = _platform_open_raw(erl_path);
    if (hFile == (ez_pvoid)INVALID_HANDLE_VALUE || hFile == NULL) {
        return 0;
    }

    u64 offset = 0;

    /* 1. Read and validate ERL header */
    EZ_ERL_FILE_HEADER hdr;
    if (_platform_read_raw(hFile, offset, &hdr, sizeof(EZ_ERL_FILE_HEADER)) != EZ_SUCCESS || hdr.magic != EZ_ERL_MAGIC) {
        _platform_close_raw(hFile);
        return 0;
    }
    offset += sizeof(EZ_ERL_FILE_HEADER);

    /* 2. Allocate memory and read nodes & links */
    EZ_RL_NODE_DESC* nodes = EZ_NULL;
    EZ_RL_LINK_DESC* links = EZ_NULL;

    if (hdr.node_count > 0) {
        u32 nodes_bytes = sizeof(EZ_RL_NODE_DESC) * hdr.node_count;
        nodes = (EZ_RL_NODE_DESC*)calloc(hdr.node_count, sizeof(EZ_RL_NODE_DESC));
        if (_platform_read_raw(hFile, offset, nodes, nodes_bytes) != EZ_SUCCESS) {
            free(nodes);
            _platform_close_raw(hFile);
            return 0;
        }
        offset += nodes_bytes;
    }

    if (hdr.link_count > 0) {
        u32 links_bytes = sizeof(EZ_RL_LINK_DESC) * hdr.link_count;
        links = (EZ_RL_LINK_DESC*)calloc(hdr.link_count, sizeof(EZ_RL_LINK_DESC));
        if (_platform_read_raw(hFile, offset, links, links_bytes) != EZ_SUCCESS) {
            if (nodes) free(nodes);
            free(links);
            _platform_close_raw(hFile);
            return 0;
        }
        offset += links_bytes;
    }

    _platform_close_raw(hFile);

    /* 3. Reconstruct descriptor and spawn active view handle */
    EZ_RL_VIEW_DESC desc;
    memset(&desc, 0, sizeof(EZ_RL_VIEW_DESC));
    desc.relation_name = hdr.relation_name;
    desc.join_mode     = (EZ_RL_JOIN_MODE)hdr.join_mode;
    desc.h_ebf_array   = h_ebf_array;
    desc.ebf_count     = ebf_count;
    desc.nodes         = nodes;
    desc.node_count    = hdr.node_count;
    desc.links         = links;
    desc.link_count    = hdr.link_count;

    u64 h_rel = ez_rl_build_view(&desc);

    if (nodes) free(nodes);
    if (links) free(links);

    return h_rel;
}