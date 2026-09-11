/* =================================================================================
 * 📁 FILE: ez_dbengine.hpp
 * ---------------------------------------------------------------------------------
 * Idiomatic C++17/C++20 RAII Wrapper for ez_dbengine & ez_relation_mgr
 * =================================================================================
 */

#pragma once

#include <string>
#include <vector>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <cstdint>

// 引用 C 語言核心引擎與關聯管理器標頭檔
extern "C" {
    #include "ez_def.h"
    #include "ez_engine.h"
    #include "ez_relation_mgr.h"
}

namespace ez {

/* =================================================================================
 * 1. EzDatabase: 單一 EBF 資料表 RAII 物件化封裝
 * =================================================================================
 */
class EzDatabase {
private:
    u64 m_handle{0};
    std::string m_filePath;

public:
    // --- Constructors & Destructor (RAII) ---
    EzDatabase() noexcept = default;
    explicit EzDatabase(const std::string& path);
    ~EzDatabase();

    // Prevent Copying (Exclusive Ownership)
    EzDatabase(const EzDatabase&) = delete;
    EzDatabase& operator=(const EzDatabase&) = delete;

    // Support Move Semantics
    EzDatabase(EzDatabase&& other) noexcept;
    EzDatabase& operator=(EzDatabase&& other) noexcept;

    // --- Static Factory Methods ---
    static bool create_table(const std::string& path, const std::vector<EZ_FIELD_NODE>& fields);
    static EzDatabase open_table(const std::string& path);
    static bool close_all() noexcept;

    // --- State & Handles ---
    bool open(const std::string& path);
    void close() noexcept;
    bool is_open() const noexcept { return m_handle != 0; }
    u64 get_handle() const noexcept { return m_handle; }
    const std::string& get_file_path() const noexcept { return m_filePath; }

    // --- Navigation & Position Controls (支援雙標識符，預設走 Natural Order) ---
    bool go_top(uint32_t tag_id = 0, const std::string& tag_name = "");
    bool go_bottom(uint32_t tag_id = 0, const std::string& tag_name = "");
    bool skip(int32_t step = 1, uint32_t tag_id = 0, const std::string& tag_name = "");
    bool go_to(uint64_t recno, uint32_t tag_id = 0, const std::string& tag_name = "");
    
    bool is_eof(uint32_t tag_id = 0, const std::string& tag_name = "") const;
    bool is_bof(uint32_t tag_id = 0, const std::string& tag_name = "") const;
    bool is_found(uint32_t tag_id = 0, const std::string& tag_name = "") const;

    uint64_t get_recno(uint32_t tag_id = 0, const std::string& tag_name = "") const;
    uint64_t get_lastrec(uint32_t tag_id = 0, const std::string& tag_name = "") const;
    uint64_t get_record_count() const;
    uint32_t get_record_size() const;

    // --- Data Manipulation (CRUD) ---
    bool append_record(const void* data_payload, uint32_t rec_count = 1, char* delim = nullptr);
    bool replace_row(uint64_t row_id, const void* data_payload, const char* delim = nullptr);
    bool replace_field(uint64_t row_id, const std::string& field_name, const void* value_ptr);
    bool get_record(void* out_buffer, uint32_t buffer_size, bool include_deleted = false, uint32_t tag_id = 0, const std::string& tag_name = "");

    bool delete_record(uint64_t row_id = 0);
    bool recall_record(uint64_t row_id = 0);
    bool is_deleted(uint64_t row_id = 0) const;

    bool commit();
    bool pack(const std::string& temp_path = "");
    bool zap();

    // --- Indexing & Querying ---
    bool seek_by_tag(const std::string& tag_name, const std::string& key_value);
    bool seek_by_tag_array(const std::string& tag_name, const void** values);
    bool locate(const std::string& field_name, const void* target_value, bool partial_match = false);
    bool create_index(const std::string& tag_name, const std::string& fields_expr, bool is_unique = false);
    bool mount_index(const std::string& edx_path, uint32_t slot_id);

    // --- Metadata & Schema Inspection ---
    std::vector<EZ_FIELD_NODE> get_fdt() const;
    std::vector<EZ_TAG_INFO> get_tags() const;
    uint64_t get_delete_count() const;
};


/* =================================================================================
 * 2. EzRelationManager & EzRelationView: 多表關聯 (Relation View) RAII 封裝
 * =================================================================================
 */

class EzRelationManager {
public:
    static bool init() { return ez_rl_mgr_init() == EZ_SUCCESS; }
    static bool cleanup() { return ez_rl_mgr_cleanup() == EZ_SUCCESS; }
};

class EzRelationView {
private:
    u64 m_hRel{0};
    std::string m_relationName;

public:
    EzRelationView() noexcept = default;
    explicit EzRelationView(u64 hRel, std::string name = "") noexcept 
        : m_hRel(hRel), m_relationName(std::move(name)) {}
    
    ~EzRelationView() {
        destroy();
    }

    EzRelationView(const EzRelationView&) = delete;
    EzRelationView& operator=(const EzRelationView&) = delete;

    EzRelationView(EzRelationView&& other) noexcept
        : m_hRel(other.m_hRel), m_relationName(std::move(other.m_relationName)) {
        other.m_hRel = 0;
    }

    EzRelationView& operator=(EzRelationView&& other) noexcept {
        if (this != &other) {
            destroy();
            m_hRel = other.m_hRel;
            m_relationName = std::move(other.m_relationName);
            other.m_hRel = 0;
        }
        return *this;
    }

    bool is_valid() const noexcept { return m_hRel != 0; }
    u64 get_handle() const noexcept { return m_hRel; }
    const std::string& get_name() const noexcept { return m_relationName; }

    void destroy() noexcept {
        if (m_hRel != 0) {
            ez_rl_destroy_view(m_hRel);
            m_hRel = 0;
            m_relationName.clear();
        }
    }

    static EzRelationView build_view(const EZ_RL_VIEW_DESC& desc) {
        u64 hRel = ez_rl_build_view(&desc);
        return EzRelationView(hRel, desc.relation_name ? desc.relation_name : "");
    }

    static EzRelationView load_erl_file(const std::string& erl_path, const std::vector<u64>& ebf_handles) {
        if (ebf_handles.empty()) return EzRelationView();
        u64 hRel = ez_rl_load_view_file(erl_path.c_str(), ebf_handles.data(), static_cast<u16>(ebf_handles.size()));
        return EzRelationView(hRel, erl_path);
    }

    static bool save_erl_file(const EZ_RL_VIEW_DESC& desc, const std::string& erl_path) {
        return ez_rl_save_view_file(&desc, erl_path.c_str()) == EZ_SUCCESS;
    }

    bool get_record_vector(uint8_t* out_buffer, uint32_t request_count, uint32_t* actual_count) {
        if (m_hRel == 0 || !out_buffer) return false;
        
        EZ_RELATION_TABLE* pRel = static_cast<EZ_RELATION_TABLE*>(_ez_get_relation_table(m_hRel));
        if (!pRel) return false;

        return ez_rl_get_record_vector(pRel, out_buffer, request_count, actual_count) == EZ_SUCCESS;
    }
};

} // namespace ez