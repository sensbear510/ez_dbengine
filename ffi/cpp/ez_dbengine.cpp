/* =================================================================================
 * 📁 FILE: ez_dbengine.cpp
 * ---------------------------------------------------------------------------------
 * Implementation of EzDatabase & EzRelationView C++ Classes
 * =================================================================================
 */

#include "ez_dbengine.hpp"
#include <cstring>

namespace ez {

// =================================================================================
// EzDatabase 實作段落
// =================================================================================

EzDatabase::EzDatabase(const std::string& path) {
    if (!open(path)) {
        throw std::runtime_error("EzDatabase Exception: Failed to open dataset => " + path);
    }
}

EzDatabase::~EzDatabase() {
    close();
}

EzDatabase::EzDatabase(EzDatabase&& other) noexcept
    : m_handle(other.m_handle), m_filePath(std::move(other.m_filePath)) {
    other.m_handle = 0;
}

EzDatabase& EzDatabase::operator=(EzDatabase&& other) noexcept {
    if (this != &other) {
        close();
        m_handle = other.m_handle;
        m_filePath = std::move(other.m_filePath);
        other.m_handle = 0;
    }
    return *this;
}

bool EzDatabase::create_table(const std::string& path, const std::vector<EZ_FIELD_NODE>& fields) {
    if (fields.empty()) return false;
    EZ_STATUS status = ez_dbcreate(path.c_str(), fields.data());
    return status == EZ_SUCCESS;
}

EzDatabase EzDatabase::open_table(const std::string& path) {
    return EzDatabase(path);
}

bool EzDatabase::close_all() noexcept {
    return ez_dbclose_all() == EZ_SUCCESS;
}

bool EzDatabase::open(const std::string& path) {
    close();
    EZ_MIGRATE_REPORT report{};
    m_handle = ez_dbuse(path.c_str(), &report);
    if (m_handle != 0) {
        m_filePath = path;
        return true;
    }
    return false;
}

void EzDatabase::close() noexcept {
    if (m_handle != 0) {
        ez_dbclose(m_handle);
        m_handle = 0;
        m_filePath.clear();
    }
}

bool EzDatabase::go_top() {
    return m_handle != 0 && ez_dbgotop(m_handle) == EZ_SUCCESS;
}

bool EzDatabase::go_bottom() {
    return m_handle != 0 && ez_dbgobottom(m_handle) == EZ_SUCCESS;
}

bool EzDatabase::skip(int32_t step) {
    return m_handle != 0 && ez_dbskip(m_handle, step) == EZ_SUCCESS;
}

bool EzDatabase::go_to(uint64_t recno) {
    return m_handle != 0 && ez_dbgoto(m_handle, recno) == EZ_SUCCESS;
}

bool EzDatabase::is_eof() const {
    return m_handle == 0 || ez_db_eof(m_handle);
}

bool EzDatabase::is_bof() const {
    return m_handle == 0 || ez_db_bof(m_handle);
}

bool EzDatabase::is_found() const {
    return m_handle != 0 && ez_db_found(m_handle);
}

uint64_t EzDatabase::get_recno() const {
    return m_handle != 0 ? static_cast<uint64_t>(ez_db_recno(m_handle)) : 0;
}

uint64_t EzDatabase::get_lastrec() const {
    return m_handle != 0 ? static_cast<uint64_t>(ez_db_lastrec(m_handle)) : 0;
}

uint64_t EzDatabase::get_record_count() const {
    return m_handle != 0 ? ::get_record_count(m_handle) : 0;
}

uint32_t EzDatabase::get_record_size() const {
    return m_handle != 0 ? ::get_record_size(m_handle) : 0;
}

bool EzDatabase::append_record(const void* data_payload, uint32_t rec_count, char* delim) {
    if (m_handle == 0 || !data_payload) return false;
    return ez_dbappend(m_handle, data_payload, rec_count, reinterpret_cast<ez_pstr>(delim)) == EZ_SUCCESS;
}

bool EzDatabase::replace_row(const void* data_payload, const char* delim) {
    if (m_handle == 0 || !data_payload) return false;
    return ez_dbrowreplace(m_handle, data_payload, delim) == EZ_SUCCESS;
}

bool EzDatabase::replace_field(const std::string& field_name, const void* value_ptr) {
    if (m_handle == 0 || field_name.empty()) return false;
    return ez_dbreplace(m_handle, field_name.c_str(), value_ptr) == EZ_SUCCESS;
}

bool EzDatabase::get_record(void* out_buffer, uint32_t buffer_size, bool include_deleted) {
    if (m_handle == 0 || !out_buffer) return false;
    return ez_get_record(m_handle, out_buffer, buffer_size, include_deleted) == EZ_SUCCESS;
}

bool EzDatabase::delete_record() {
    return m_handle != 0 && ez_dbdelete(m_handle) == EZ_SUCCESS;
}

bool EzDatabase::recall_record() {
    return m_handle != 0 && ez_dbrecall(m_handle) == EZ_SUCCESS;
}

bool EzDatabase::is_deleted() const {
    return m_handle != 0 && ez_dbdeleted(m_handle);
}

bool EzDatabase::commit() {
    return m_handle != 0 && ez_dbcommit(m_handle) == EZ_SUCCESS;
}

bool EzDatabase::pack(const std::string& temp_path) {
    if (m_handle == 0) return false;
    return ez_dbpack(m_handle, temp_path.empty() ? nullptr : temp_path.c_str()) == EZ_SUCCESS;
}

bool EzDatabase::zap() {
    return m_handle != 0 && ez_dbzap(m_handle) == EZ_SUCCESS;
}

bool EzDatabase::seek_by_tag(const std::string& tag_name, const std::string& key_value) {
    if (m_handle == 0 || tag_name.empty()) return false;
    return ez_dbseek_by_tag(m_handle, tag_name.c_str(), key_value.c_str()) == EZ_SUCCESS;
}

bool EzDatabase::seek_by_tag_array(const std::string& tag_name, const void** values) {
    if (m_handle == 0 || tag_name.empty() || !values) return false;
    return ez_dbseek_by_tag_array(m_handle, tag_name.c_str(), values) == EZ_SUCCESS;
}

bool EzDatabase::locate(const std::string& field_name, const void* target_value, bool partial_match) {
    if (m_handle == 0 || field_name.empty()) return false;
    return ez_dblocate(m_handle, field_name.c_str(), target_value, partial_match) == EZ_SUCCESS;
}

bool EzDatabase::create_index(const std::string& tag_name, const std::string& fields_expr, bool is_unique) {
    if (m_handle == 0) return false;
    return ez_dbcreate_index(m_handle, tag_name.c_str(), fields_expr.c_str(), is_unique) == EZ_SUCCESS;
}

bool EzDatabase::mount_index(const std::string& edx_path, uint32_t slot_id) {
    if (m_handle == 0) return false;
    return ez_db_mount_index(m_handle, edx_path.c_str(), slot_id) == EZ_SUCCESS;
}

std::vector<EZ_FIELD_NODE> EzDatabase::get_fdt() const {
    std::vector<EZ_FIELD_NODE> lstFields;
    if (m_handle == 0) return lstFields;

    const EZ_FIELD_NODE* pFdt = ez_dbgetfdt(m_handle);
    if (!pFdt) return lstFields;

    for (size_t i = 0; i < EZ_MAX_FDT_NODES; ++i) {
        if (pFdt[i].name[0] == '\0') break;
        lstFields.push_back(pFdt[i]);
    }
    return lstFields;
}

std::vector<EZ_TAG_INFO> EzDatabase::get_tags() const {
    std::vector<EZ_TAG_INFO> lstTags;
    if (m_handle == 0) return lstTags;

    const EZ_TAG_INFO* pTags = ez_dbget_tags(m_handle);
    if (!pTags) return lstTags;

    for (size_t i = 0; i < EZ_MAX_TAGS; ++i) {
        if (pTags[i].tag_name[0] == '\0') break;
        lstTags.push_back(pTags[i]);
    }
    return lstTags;
}

uint64_t EzDatabase::get_delete_count() const {
    return m_handle != 0 ? ez_dbget_delete_count(m_handle) : 0;
}

} // namespace ez