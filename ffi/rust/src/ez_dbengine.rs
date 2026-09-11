//! ez_dbengine.rs - High-Level Safe Rust Binding for EDB 2.0 Engine
//! Encapsulated with Flutter-like OOP design and idiomatic Rust standards.
//! Complete 1:1 C-FFI Mapping aligned with ez_engine.h & ez_relation_mgr.h
//! 
#![allow(dead_code, unused_imports, non_camel_case_types)]

use std::ffi::{c_char, c_int, c_void, CStr, CString};
use std::fmt;
use std::path::Path;

// =============================================================================
// 1. Raw C-FFI Binding Definitions (Hidden Module)
// =============================================================================
pub mod ffi {
    use super::*;

    /// 64-Byte Physical FDT Field Node Struct
    #[repr(C, packed)]
    pub struct RawFieldNode {
        pub name: [u8; 52],      /* 52 Bytes UTF-8 Field Name */
        pub type_: u8,           /* 1 Byte Data Type ('C', 'N', etc.) */
        pub len: u32,            /* 4 Bytes Physical Length */
        pub dec: u8,             /* 1 Byte Decimal Places */
        pub storage: u8,         /* 1 Byte Storage Type (0: Inline) */
        pub offset: u32,         /* 4 Bytes Start Offset */
        pub zbf_sequence: u8,    /* 1 Byte Padding */
    }

    /// 152-Byte Migrate / Recovery Report Structure
    #[repr(C, packed)]
    pub struct RawMigrateReport {
        pub status: u32,
        pub error_code: u32,
        pub total_recs: u64,
        pub recovered_recs: u64,
        pub message: [u8; 128],
    }

    /// Tag Metadata Descriptor
    #[repr(C, packed)]
    pub struct RawTagInfo {
        pub tag_name: [u8; 48],
        pub expression: [u8; 128],
        pub is_unique: u8,
        pub slot_id: u32,
    }

    /// Relation Projection Node Descriptor
    #[repr(C, packed)]
    pub struct RawRlNodeDesc {
        pub ebf_index: u16,
        pub field_name: [u8; 52],
        pub alias_name: [u8; 52],
    }

    /// Relation Foreign Key Link Descriptor
    #[repr(C, packed)]
    pub struct RawRlLinkDesc {
        pub parent_ebf_index: u16,
        pub child_ebf_index: u16,
        pub fk_field_count: u8,
        pub parent_fk_offsets: [u16; 8],
        pub parent_fk_lens: [u16; 8],
        pub child_tag_name: [u8; 48],
    }

    /// Relation View Definition Descriptor
    #[repr(C, packed)]
    pub struct RawRlViewDesc {
        pub relation_name: *const c_char,
        pub join_mode: u32,
        pub h_ebf_array: *const u64,
        pub ebf_count: u16,
        pub nodes: *const RawRlNodeDesc,
        pub node_count: u16,
        pub links: *const RawRlLinkDesc,
        pub link_count: u16,
    }

    /// .ERL View Binary File Header Layout
    #[repr(C, packed)]
    pub struct RawErlFileHeader {
        pub magic: u32,
        pub version: u16,
        pub join_mode: u16,
        pub node_count: u16,
        pub link_count: u16,
        pub relation_name: [u8; 64],
    }

    /// Observer callback signature definition
    pub type ObserverCallback = Option<
        extern "C" fn(slot: u32, event: u32, offset: u64, len: u32, buffer: *const c_void),
    >;

    extern "C" {
        // --- Group A: Database & Lifecycle Management ---
        pub fn ez_db_create(path: *const c_char, map: *const RawFieldNode) -> i32;
        pub fn ez_db_alter(h: u64, path: *const c_char, new_map: *const RawFieldNode, report: *mut RawMigrateReport) -> i32;
        pub fn ez_db_reconstruct(h: u64, path: *const c_char, report: *mut RawMigrateReport) -> i32;
        pub fn ez_db_use(path: *const c_char, report: *mut RawMigrateReport) -> u64;
        pub fn ez_db_open(path: *const c_char, report: *mut RawMigrateReport) -> u64;
        pub fn ez_db_close(h: u64) -> i32;
        pub fn ez_db_close_all() -> i32;
        pub fn ez_db_set_vacuum(h: u64, threshold: f32, min_deleted: u32);

        // --- Group B: Cursor Navigation & Status Metrics ---
        pub fn ez_db_gotop(h: u64, tag_id: u32, tag_name: *const c_char) -> i32;
        pub fn ez_db_gobottom(h: u64, tag_id: u32, tag_name: *const c_char) -> i32;
        pub fn ez_db_skip(h: u64, tag_id: u32, tag_name: *const c_char, n: i32) -> i32;
        pub fn ez_db_is_eof(h: u64, tag_id: u32, tag_name: *const c_char) -> bool;
        pub fn ez_db_is_bof(h: u64, tag_id: u32, tag_name: *const c_char) -> bool;
        pub fn ez_db_is_found(h: u64, tag_id: u32, tag_name: *const c_char) -> bool;
        pub fn ez_db_recno(h: u64, tag_id: u32, tag_name: *const c_char) -> i64;
        pub fn ez_db_lastrec(h: u64, tag_id: u32, tag_name: *const c_char) -> i64;
        pub fn ez_db_goto(h: u64, tag_id: u32, tag_name: *const c_char, recno: u64) -> i32;
        pub fn ez_db_recsize(h: u64) -> u32;
        pub fn ez_db_record_count(h: u64) -> u64;

        // --- Group C: Search & Data Manipulation ---
        pub fn ez_db_seek_by_tag(h: u64, tag_name: *const c_char, ...) -> i32;
        pub fn ez_db_seek_by_tag_id(h: u64, tag_id: u32, ...) -> i32;
        pub fn ez_db_seek_by_tag_array(h: u64, tag_name: *const c_char, values: *const *const c_void) -> i32;
        pub fn ez_db_seek_by_tag_id_array(h: u64, tag_id: u32, values: *const *const c_void) -> i32;
        pub fn ez_db_locate(h: u64, fieldname: *const c_char, target_value: *const c_void, partial_match: bool) -> i32;

        pub fn ez_db_append(h: u64, data: *const c_char, rec_count: u32, delim: *const c_char) -> i32;
        pub fn ez_db_row_replace(h: u64, row_id: u64, data: *const c_char, delim: *const c_char) -> i32;
        pub fn ez_db_insert(h: u64, data: *const c_char, rec_count: u32, delim: *const c_char) -> i32;
        pub fn ez_db_replace(h: u64, row_id: u64, fieldname: *const c_char, val: *const c_void) -> i32;

        pub fn ez_db_get_record(h: u64, tag_id: u32, tag_name: *const c_char, buffer: *mut u8, buffer_size: u32, include_deleted: bool) -> i32;
        pub fn ez_db_is_deleted(h: u64, row_id: u64) -> bool;
        pub fn ez_db_delete(h: u64, row_id: u64) -> i32;
        pub fn ez_db_recall(h: u64, row_id: u64) -> i32;
        pub fn ez_db_pack(h: u64, temp_path: *const c_char) -> i32;
        pub fn ez_db_zap(h: u64) -> i32;
        pub fn ez_db_commit(h: u64) -> i32;

        // --- Group E & F: Schema Reflection & Batch Reading ---
        pub fn ez_db_get_field_names(h: u64, out_buf: *mut c_char, buf_size: u32, delim: *const c_char) -> i32;
        pub fn ez_db_get_fdt(h: u64) -> *const RawFieldNode;
        pub fn ez_db_get_tags(h: u64) -> *const RawTagInfo;
        pub fn ez_db_get_delete_count(h: u64) -> u64;

        pub fn _platform_write_raw(hFile: *mut c_void, offset: u64, buf: *const c_void, len: u32) -> i32;
        pub fn ez_db_mount_index(h: u64, edx_path: *const c_char, slot_id: u32) -> i32;
        pub fn ez_db_get_record_vector(h: u64, tag_id: u32, tag_name: *const c_char, out_struct_array: *mut c_void, p_count: *mut u32, struct_size: u32, strip_str: bool, include_deleted: bool) -> i32;

        pub fn ez_db_create_index(h: u64, tag_name: *const c_char, fields_str: *const c_char, is_unique: bool) -> i32;
        pub fn ez_db_purge_duplicates(h: u64, tag_id: u32, keep_row_id: u64) -> i32;
        pub fn ez_db_extract_duplicates(h: u64, tag_id: u32) -> i32;

        // --- Group G: Observation & Debugging ---
        pub fn ez_set_state_observer(cb: ObserverCallback);
        pub fn ez_db_dump_workarea(h: u64);
        pub fn ez_db_dump_record(h: u64, record_payload: *const c_void);

        // --- Relation Studio Subsystem APIs (ez_relation_mgr.h) ---
        pub fn ez_rl_mgr_init() -> i32;
        pub fn ez_rl_mgr_cleanup() -> i32;
        pub fn ez_rl_build_view(desc: *const RawRlViewDesc) -> u64;
        pub fn ez_rl_destroy_view(h_rel: u64) -> i32;
        pub fn ez_rl_register(rel: *mut c_void) -> u64;
        pub fn _ez_get_relation_table(h_rel: u64) -> *mut c_void;
        pub fn ez_rl_get_record_vector(rel: *mut c_void, out_buffer: *mut u8, request_count: u32, actual_count: *mut u32) -> i32;
        pub fn ez_rl_save_view_file(desc: *const RawRlViewDesc, erl_path: *const c_char) -> i32;
        pub fn ez_rl_load_view_file(erl_path: *const c_char, h_ebf_array: *const u64, ebf_count: u16) -> u64;
    }
}

// =============================================================================
// 2. Strongly-Typed Enums & Safe Data Structures
// =============================================================================

/// Error types returned by EDB 2.0 Engine operations.
#[derive(Debug, PartialEq, Eq)]
pub enum EzDbError {
    DatabaseCreateFailed(i32),
    DatabaseOpenFailed,
    OperationFailed(i32),
    StringConversionError,
    InvalidHandle,
}

impl fmt::Display for EzDbError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            EzDbError::DatabaseCreateFailed(code) => write!(f, "Failed to create database. Code: {}", code),
            EzDbError::DatabaseOpenFailed => write!(f, "Failed to open database handle."),
            EzDbError::OperationFailed(code) => write!(f, "Engine operation failed with status code: {}", code),
            EzDbError::StringConversionError => write!(f, "Failed to convert string into C-compatible format."),
            EzDbError::InvalidHandle => write!(f, "Database handle is invalid or closed."),
        }
    }
}

impl std::error::Error for EzDbError {}

/// Data types supported by the EDB schema fields.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FieldType {
    Character,
    Numeric,
    Date,
    Logical,
    Integer,
    Memo,
    Binary,
}

impl FieldType {
    pub fn to_code(self) -> u8 {
        match self {
            FieldType::Character => b'C',
            FieldType::Numeric => b'N',
            FieldType::Date => b'D',
            FieldType::Logical => b'L',
            FieldType::Integer => b'I',
            FieldType::Memo => b'M',
            FieldType::Binary => b'B',
        }
    }

    pub fn from_code(code: u8) -> Self {
        match code {
            b'N' => FieldType::Numeric,
            b'D' => FieldType::Date,
            b'L' => FieldType::Logical,
            b'I' => FieldType::Integer,
            b'M' => FieldType::Memo,
            b'B' => FieldType::Binary,
            _ => FieldType::Character,
        }
    }
}

/// High-level representation of a schema field definition.
#[derive(Debug, Clone)]
pub struct FieldDefinition {
    pub name: String,
    pub field_type: FieldType,
    pub length: u32,
    pub decimals: u8,
}

impl FieldDefinition {
    pub fn new(name: impl Into<String>, field_type: FieldType, length: u32, decimals: u8) -> Self {
        Self {
            name: name.into(),
            field_type,
            length,
            decimals,
        }
    }

    fn to_raw(&self) -> ffi::RawFieldNode {
        let mut name_buf = [0u8; 52];
        let bytes = self.name.as_bytes();
        let copy_len = bytes.len().min(51);
        name_buf[..copy_len].copy_from_slice(&bytes[..copy_len]);

        ffi::RawFieldNode {
            name: name_buf,
            type_: self.field_type.to_code(),
            len: self.length,
            dec: self.decimals,
            storage: 0,
            offset: 0,
            zbf_sequence: 0,
        }
    }
}

/// High-level report generated after mounting/opening a database.
#[derive(Debug, Clone)]
pub struct MigrateReport {
    pub status: u32,
    pub error_code: u32,
    pub total_records: u64,
    pub recovered_records: u64,
    pub message: String,
}

impl MigrateReport {
    fn from_raw(raw: &ffi::RawMigrateReport) -> Self {
        let msg_bytes = raw.message.split(|&b| b == 0).next().unwrap_or(&[]);
        Self {
            status: raw.status,
            error_code: raw.error_code,
            total_records: raw.total_recs,
            recovered_records: raw.recovered_recs,
            message: String::from_utf8_lossy(msg_bytes).into_owned(),
        }
    }
}

/// High-level Relation Field Node Projection.
#[derive(Debug, Clone)]
pub struct RlNode {
    pub ebf_index: u16,
    pub field_name: String,
    pub alias_name: String,
}

impl RlNode {
    pub fn new(ebf_index: u16, field_name: impl Into<String>, alias_name: Option<String>) -> Self {
        let name_str = field_name.into();
        let alias_str = alias_name.unwrap_or_else(|| name_str.clone());
        Self {
            ebf_index,
            field_name: name_str,
            alias_name: alias_str,
        }
    }

    fn to_raw(&self) -> ffi::RawRlNodeDesc {
        let mut f_buf = [0u8; 52];
        let f_bytes = self.field_name.as_bytes();
        f_buf[..f_bytes.len().min(51)].copy_from_slice(&f_bytes[..f_bytes.len().min(51)]);

        let mut a_buf = [0u8; 52];
        let a_bytes = self.alias_name.as_bytes();
        a_buf[..a_bytes.len().min(51)].copy_from_slice(&a_bytes[..a_bytes.len().min(51)]);

        ffi::RawRlNodeDesc {
            ebf_index: self.ebf_index,
            field_name: f_buf,
            alias_name: a_buf,
        }
    }
}

/// High-level Relation Link Descriptor (Key Geometry).
#[derive(Debug, Clone)]
pub struct RlLink {
    pub parent_ebf_index: u16,
    pub child_ebf_index: u16,
    pub parent_fk_offsets: Vec<u16>,
    pub parent_fk_lens: Vec<u16>,
    pub child_tag_name: String,
}

impl RlLink {
    pub fn new(
        parent_ebf_index: u16,
        child_ebf_index: u16,
        parent_fk_offsets: Vec<u16>,
        parent_fk_lens: Vec<u16>,
        child_tag_name: impl Into<String>,
    ) -> Self {
        Self {
            parent_ebf_index,
            child_ebf_index,
            parent_fk_offsets,
            parent_fk_lens,
            child_tag_name: child_tag_name.into(),
        }
    }

    fn to_raw(&self) -> ffi::RawRlLinkDesc {
        let mut offsets = [0u16; 8];
        let mut lens = [0u16; 8];
        let count = self.parent_fk_offsets.len().min(8);

        for i in 0..count {
            offsets[i] = self.parent_fk_offsets[i];
            lens[i] = self.parent_fk_lens[i];
        }

        let mut tag_buf = [0u8; 48];
        let tag_bytes = self.child_tag_name.as_bytes();
        tag_buf[..tag_bytes.len().min(47)].copy_from_slice(&tag_bytes[..tag_bytes.len().min(47)]);

        ffi::RawRlLinkDesc {
            parent_ebf_index: self.parent_ebf_index,
            child_ebf_index: self.child_ebf_index,
            fk_field_count: count as u8,
            parent_fk_offsets: offsets,
            parent_fk_lens: lens,
            child_tag_name: tag_buf,
        }
    }
}

/// High-level Relation View Descriptor.
#[derive(Debug, Clone)]
pub struct RlViewDesc {
    pub relation_name: String,
    pub join_mode: u32, // 0: EZ_RL_JOIN_LEFT, 1: EZ_RL_JOIN_INNER
    pub ebf_handles: Vec<u64>,
    pub nodes: Vec<RlNode>,
    pub links: Vec<RlLink>,
}

// =============================================================================
// 3. High-Level Safe Wrapper: EzDbEngine (Flutter-Style RAII Architecture)
// =============================================================================

/// Safe, idiomatic Rust wrapper for managing an EDB 2.0 Database instance.
pub struct EzDbEngine {
    handle: u64,
    auto_close: bool,
}

impl EzDbEngine {
    // --- Group A: Creation & Static Subsystem Methods ---

    /// Creates a new EDB database file with the specified schema definition.
    pub fn create(file_path: impl AsRef<Path>, schema: &[FieldDefinition]) -> Result<(), EzDbError> {
        let path_str = file_path.as_ref().to_str().ok_or(EzDbError::StringConversionError)?;
        let c_filename = CString::new(path_str).map_err(|_| EzDbError::StringConversionError)?;

        let mut raw_fdt: Vec<ffi::RawFieldNode> = schema.iter().map(|f| f.to_raw()).collect();
        // 🎯 補上全 0 Terminal Node 哨兵，告知 C 引擎 Schema 在此結束
        raw_fdt.push(unsafe { std::mem::zeroed() });

        let status = unsafe { ffi::ez_db_create(c_filename.as_ptr(), raw_fdt.as_ptr()) };
        if status == 0 {
            Ok(())
        } else {
            Err(EzDbError::DatabaseCreateFailed(status))
        }
    }

    /// Mounts/Opens an existing EDB database file and returns a safe EzDbEngine handle.
    pub fn open(file_path: impl AsRef<Path>) -> Result<(Self, MigrateReport), EzDbError> {
        let path_str = file_path.as_ref().to_str().ok_or(EzDbError::StringConversionError)?;
        let c_filename = CString::new(path_str).map_err(|_| EzDbError::StringConversionError)?;

        let mut raw_report = unsafe { std::mem::zeroed::<ffi::RawMigrateReport>() };
        let handle = unsafe { ffi::ez_db_open(c_filename.as_ptr(), &mut raw_report) };

        if handle == 0 {
            return Err(EzDbError::DatabaseOpenFailed);
        }

        let engine = EzDbEngine {
            handle,
            auto_close: true,
        };

        Ok((engine, MigrateReport::from_raw(&raw_report)))
    }

    /// Closes all active database handles managed by the C engine across the process.
    pub fn close_all() {
        unsafe { ffi::ez_db_close_all() };
    }

    /// Attach global I/O state observer callback.
    pub fn set_state_observer(cb: ffi::ObserverCallback) {
        unsafe { ffi::ez_set_state_observer(cb) };
    }

    // --- Relation Manager Subsystem Static APIs ---

    pub fn rl_mgr_init() -> Result<(), EzDbError> {
        let status = unsafe { ffi::ez_rl_mgr_init() };
        if status == 0 { Ok(()) } else { Err(EzDbError::OperationFailed(status)) }
    }

    pub fn rl_mgr_cleanup() -> Result<(), EzDbError> {
        let status = unsafe { ffi::ez_rl_mgr_cleanup() };
        if status == 0 { Ok(()) } else { Err(EzDbError::OperationFailed(status)) }
    }

    pub fn build_view(desc: &RlViewDesc) -> Result<u64, EzDbError> {
        let c_rel_name = CString::new(desc.relation_name.as_str()).map_err(|_| EzDbError::StringConversionError)?;
        let raw_nodes: Vec<ffi::RawRlNodeDesc> = desc.nodes.iter().map(|n| n.to_raw()).collect();
        let raw_links: Vec<ffi::RawRlLinkDesc> = desc.links.iter().map(|l| l.to_raw()).collect();

        let raw_desc = ffi::RawRlViewDesc {
            relation_name: c_rel_name.as_ptr(),
            join_mode: desc.join_mode,
            h_ebf_array: desc.ebf_handles.as_ptr(),
            ebf_count: desc.ebf_handles.len() as u16,
            nodes: raw_nodes.as_ptr(),
            node_count: raw_nodes.len() as u16,
            links: raw_links.as_ptr(),
            link_count: raw_links.len() as u16,
        };

        let h_rel = unsafe { ffi::ez_rl_build_view(&raw_desc) };
        if h_rel != 0 {
            Ok(h_rel)
        } else {
            Err(EzDbError::OperationFailed(-1))
        }
    }

    pub fn destroy_view(h_rel: u64) -> Result<(), EzDbError> {
        let status = unsafe { ffi::ez_rl_destroy_view(h_rel) };
        if status == 0 { Ok(()) } else { Err(EzDbError::OperationFailed(status)) }
    }

    pub fn save_view_file(desc: &RlViewDesc, erl_path: impl AsRef<Path>) -> Result<(), EzDbError> {
        let path_str = erl_path.as_ref().to_str().ok_or(EzDbError::StringConversionError)?;
        let c_erl_path = CString::new(path_str).map_err(|_| EzDbError::StringConversionError)?;
        let c_rel_name = CString::new(desc.relation_name.as_str()).map_err(|_| EzDbError::StringConversionError)?;

        let raw_nodes: Vec<ffi::RawRlNodeDesc> = desc.nodes.iter().map(|n| n.to_raw()).collect();
        let raw_links: Vec<ffi::RawRlLinkDesc> = desc.links.iter().map(|l| l.to_raw()).collect();

        let raw_desc = ffi::RawRlViewDesc {
            relation_name: c_rel_name.as_ptr(),
            join_mode: desc.join_mode,
            h_ebf_array: desc.ebf_handles.as_ptr(),
            ebf_count: desc.ebf_handles.len() as u16,
            nodes: raw_nodes.as_ptr(),
            node_count: raw_nodes.len() as u16,
            links: raw_links.as_ptr(),
            link_count: raw_links.len() as u16,
        };

        let status = unsafe { ffi::ez_rl_save_view_file(&raw_desc, c_erl_path.as_ptr()) };
        if status == 0 { Ok(()) } else { Err(EzDbError::OperationFailed(status)) }
    }

    pub fn load_view_file(erl_path: impl AsRef<Path>, ebf_handles: &[u64]) -> Result<u64, EzDbError> {
        let path_str = erl_path.as_ref().to_str().ok_or(EzDbError::StringConversionError)?;
        let c_erl_path = CString::new(path_str).map_err(|_| EzDbError::StringConversionError)?;

        let h_rel = unsafe {
            ffi::ez_rl_load_view_file(c_erl_path.as_ptr(), ebf_handles.as_ptr(), ebf_handles.len() as u16)
        };

        if h_rel != 0 { Ok(h_rel) } else { Err(EzDbError::OperationFailed(-1)) }
    }

    // --- Constructor & General Properties ---

    pub fn handle(&self) -> u64 {
        self.handle
    }

    pub fn close(&mut self) -> Result<(), EzDbError> {
        if self.handle != 0 {
            let status = unsafe { ffi::ez_db_close(self.handle) };
            self.handle = 0;
            if status != 0 {
                return Err(EzDbError::OperationFailed(status));
            }
        }
        Ok(())
    }

    // --- Group A-2: Management & Schema Evolution ---

    pub fn alter_schema(&self, new_path: impl AsRef<Path>, new_fields: &[FieldDefinition]) -> Result<MigrateReport, EzDbError> {
        let path_str = new_path.as_ref().to_str().ok_or(EzDbError::StringConversionError)?;
        let c_path = CString::new(path_str).map_err(|_| EzDbError::StringConversionError)?;
        let mut raw_fdt: Vec<ffi::RawFieldNode> = new_fields.iter().map(|f| f.to_raw()).collect();
        raw_fdt.push(unsafe { std::mem::zeroed() }); // 補上 Terminal Node

        let mut raw_report = unsafe { std::mem::zeroed::<ffi::RawMigrateReport>() };
        let status = unsafe { ffi::ez_db_alter(self.handle, c_path.as_ptr(), raw_fdt.as_ptr(), &mut raw_report) };

        if status == 0 {
            Ok(MigrateReport::from_raw(&raw_report))
        } else {
            Err(EzDbError::OperationFailed(status))
        }
    }

    pub fn reconstruct(&self, edx_path: impl AsRef<Path>) -> Result<MigrateReport, EzDbError> {
        let path_str = edx_path.as_ref().to_str().ok_or(EzDbError::StringConversionError)?;
        let c_path = CString::new(path_str).map_err(|_| EzDbError::StringConversionError)?;

        let mut raw_report = unsafe { std::mem::zeroed::<ffi::RawMigrateReport>() };
        let status = unsafe { ffi::ez_db_reconstruct(self.handle, c_path.as_ptr(), &mut raw_report) };

        if status == 0 {
            Ok(MigrateReport::from_raw(&raw_report))
        } else {
            Err(EzDbError::OperationFailed(status))
        }
    }

    pub fn set_vacuum(&self, threshold: f32, min_deleted: u32) {
        unsafe { ffi::ez_db_set_vacuum(self.handle, threshold, min_deleted) };
    }

    // --- Group B: Cursor Navigation & Status Metrics ---

    pub fn go_top(&self, tag_id: u32, tag_name: Option<&str>) -> Result<(), EzDbError> {
        let c_tag = tag_name.map(CString::new).transpose().map_err(|_| EzDbError::StringConversionError)?;
        let p_tag = c_tag.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        self.check_status(unsafe { ffi::ez_db_gotop(self.handle, tag_id, p_tag) })
    }

    pub fn go_bottom(&self, tag_id: u32, tag_name: Option<&str>) -> Result<(), EzDbError> {
        let c_tag = tag_name.map(CString::new).transpose().map_err(|_| EzDbError::StringConversionError)?;
        let p_tag = c_tag.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        self.check_status(unsafe { ffi::ez_db_gobottom(self.handle, tag_id, p_tag) })
    }

    pub fn skip(&self, step: i32, tag_id: u32, tag_name: Option<&str>) -> Result<(), EzDbError> {
        let c_tag = tag_name.map(CString::new).transpose().map_err(|_| EzDbError::StringConversionError)?;
        let p_tag = c_tag.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        self.check_status(unsafe { ffi::ez_db_skip(self.handle, tag_id, p_tag, step) })
    }

    pub fn go_to(&self, record_number: u64, tag_id: u32, tag_name: Option<&str>) -> Result<(), EzDbError> {
        let c_tag = tag_name.map(CString::new).transpose().map_err(|_| EzDbError::StringConversionError)?;
        let p_tag = c_tag.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        self.check_status(unsafe { ffi::ez_db_goto(self.handle, tag_id, p_tag, record_number) })
    }

    pub fn is_eof(&self, tag_id: u32, tag_name: Option<&str>) -> bool {
        let c_tag = tag_name.and_then(|s| CString::new(s).ok());
        let p_tag = c_tag.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        unsafe { ffi::ez_db_is_eof(self.handle, tag_id, p_tag) }
    }

    pub fn is_bof(&self, tag_id: u32, tag_name: Option<&str>) -> bool {
        let c_tag = tag_name.and_then(|s| CString::new(s).ok());
        let p_tag = c_tag.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        unsafe { ffi::ez_db_is_bof(self.handle, tag_id, p_tag) }
    }

    pub fn is_found(&self, tag_id: u32, tag_name: Option<&str>) -> bool {
        let c_tag = tag_name.and_then(|s| CString::new(s).ok());
        let p_tag = c_tag.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        unsafe { ffi::ez_db_is_found(self.handle, tag_id, p_tag) }
    }

    pub fn record_no(&self, tag_id: u32, tag_name: Option<&str>) -> i64 {
        let c_tag = tag_name.and_then(|s| CString::new(s).ok());
        let p_tag = c_tag.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        unsafe { ffi::ez_db_recno(self.handle, tag_id, p_tag) }
    }

    pub fn last_rec(&self, tag_id: u32, tag_name: Option<&str>) -> i64 {
        let c_tag = tag_name.and_then(|s| CString::new(s).ok());
        let p_tag = c_tag.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        unsafe { ffi::ez_db_lastrec(self.handle, tag_id, p_tag) }
    }

    pub fn total_records(&self) -> u64 {
        unsafe { ffi::ez_db_record_count(self.handle) }
    }

    pub fn current_rec(&self) -> u64 {
        let r = self.record_no(0, None);
        if r > 0 { r as u64 } else { 0 }
    }

    pub fn record_size(&self) -> u32 {
        unsafe { ffi::ez_db_recsize(self.handle) }
    }

    pub fn db_recsiz(&self) -> u32 {
        self.record_size()
    }

    pub fn delete_count(&self) -> u64 {
        unsafe { ffi::ez_db_get_delete_count(self.handle) }
    }

    pub fn get_fdt(&self) -> Vec<FieldDefinition> {
        let fdt_ptr = unsafe { ffi::ez_db_get_fdt(self.handle) };
        if fdt_ptr.is_null() {
            return Vec::new();
        }

        let mut fields = Vec::new();
        let mut i = 0;
        loop {
            let node = unsafe { &*fdt_ptr.add(i) };
            let name_bytes = node.name.split(|&b| b == 0).next().unwrap_or(&[]);
            if name_bytes.is_empty() {
                break;
            }

            let name_str = String::from_utf8_lossy(name_bytes).into_owned();
            let field_type = FieldType::from_code(node.type_);

            fields.push(FieldDefinition::new(name_str, field_type, node.len, node.dec));
            i += 1;
            if i >= 94 {
                break;
            }
        }
        fields
    }

    pub fn get_field_names(&self, delimiter: &str) -> Result<String, EzDbError> {
        let c_delim = CString::new(delimiter).map_err(|_| EzDbError::StringConversionError)?;
        let mut buf = vec![0 as c_char; 2048]; // 🎯 已修正為 0 as c_char

        let status = unsafe {
            ffi::ez_db_get_field_names(self.handle, buf.as_mut_ptr(), 2048, c_delim.as_ptr())
        };

        if status == 0 {
            let c_str = unsafe { CStr::from_ptr(buf.as_ptr()) };
            Ok(c_str.to_string_lossy().into_owned())
        } else {
            Err(EzDbError::OperationFailed(status))
        }
    }

    pub fn get_record_vector(
        &self,
        count: u32,
        struct_size: u32,
        tag_id: u32,
        tag_name: Option<&str>,
        strip_str: bool,
        include_deleted: bool,
    ) -> Result<Vec<Vec<u8>>, EzDbError> {
        let mut buffer = vec![0u8; (count * struct_size) as usize];
        let mut actual_count = count;
        let c_tag = tag_name.map(CString::new).transpose().map_err(|_| EzDbError::StringConversionError)?;
        let p_tag = c_tag.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());

        let status = unsafe {
            ffi::ez_db_get_record_vector(
                self.handle,
                tag_id,
                p_tag,
                buffer.as_mut_ptr() as *mut c_void,
                &mut actual_count,
                struct_size,
                strip_str,
                include_deleted,
            )
        };

        if status == 0 {
            let mut records = Vec::with_capacity(actual_count as usize);
            for i in 0..actual_count as usize {
                let start = i * struct_size as usize;
                let end = start + struct_size as usize;
                records.push(buffer[start..end].to_vec());
            }
            Ok(records)
        } else {
            Err(EzDbError::OperationFailed(status))
        }
    }

    // --- Group C: Data Manipulation & Record Lifetime ---

    pub fn append(&self, csv_data: &str, rec_count: u32, delimiter: &str) -> Result<(), EzDbError> {
        let c_csv = CString::new(csv_data).map_err(|_| EzDbError::StringConversionError)?;
        let c_delim = CString::new(delimiter).map_err(|_| EzDbError::StringConversionError)?;

        let status = unsafe {
            ffi::ez_db_append(self.handle, c_csv.as_ptr(), rec_count, c_delim.as_ptr())
        };
        self.check_status(status)
    }

    pub fn row_replace(&self, row_id: u64, csv_data: &str, delimiter: &str) -> Result<(), EzDbError> {
        let target_row = if row_id == 0 { self.current_rec() } else { row_id };
        let c_csv = CString::new(csv_data).map_err(|_| EzDbError::StringConversionError)?;
        let c_delim = CString::new(delimiter).map_err(|_| EzDbError::StringConversionError)?;

        let status = unsafe {
            ffi::ez_db_row_replace(self.handle, target_row, c_csv.as_ptr(), c_delim.as_ptr())
        };
        self.check_status(status)
    }

    pub fn insert(&self, csv_data: &str, rec_count: u32, delimiter: &str) -> Result<(), EzDbError> {
        let c_csv = CString::new(csv_data).map_err(|_| EzDbError::StringConversionError)?;
        let c_delim = CString::new(delimiter).map_err(|_| EzDbError::StringConversionError)?;

        let status = unsafe {
            ffi::ez_db_insert(self.handle, c_csv.as_ptr(), rec_count, c_delim.as_ptr())
        };
        self.check_status(status)
    }

    pub fn replace_field_str(&self, row_id: u64, fieldname: &str, value: &str) -> Result<(), EzDbError> {
        let target_row = if row_id == 0 { self.current_rec() } else { row_id };
        let c_field = CString::new(fieldname).map_err(|_| EzDbError::StringConversionError)?;
        let c_val = CString::new(value).map_err(|_| EzDbError::StringConversionError)?;

        let status = unsafe {
            ffi::ez_db_replace(self.handle, target_row, c_field.as_ptr(), c_val.as_ptr() as *const c_void)
        };
        self.check_status(status)
    }

    pub fn get_record(&self, include_deleted: bool, tag_id: u32, tag_name: Option<&str>) -> Result<Vec<u8>, EzDbError> {
        let rec_size = self.record_size();
        let mut buffer = vec![0u8; rec_size as usize];
        let c_tag = tag_name.map(CString::new).transpose().map_err(|_| EzDbError::StringConversionError)?;
        let p_tag = c_tag.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());

        let status = unsafe {
            ffi::ez_db_get_record(self.handle, tag_id, p_tag, buffer.as_mut_ptr(), rec_size, include_deleted)
        };

        if status == 0 {
            Ok(buffer)
        } else {
            Err(EzDbError::OperationFailed(status))
        }
    }

    pub fn is_deleted(&self, row_id: u64) -> bool {
        let target_row = if row_id == 0 { self.current_rec() } else { row_id };
        unsafe { ffi::ez_db_is_deleted(self.handle, target_row) }
    }

    pub fn delete(&self, row_id: u64) -> Result<(), EzDbError> {
        let target_row = if row_id == 0 { self.current_rec() } else { row_id };
        self.check_status(unsafe { ffi::ez_db_delete(self.handle, target_row) })
    }

    pub fn recall(&self, row_id: u64) -> Result<(), EzDbError> {
        let target_row = if row_id == 0 { self.current_rec() } else { row_id };
        self.check_status(unsafe { ffi::ez_db_recall(self.handle, target_row) })
    }

    pub fn pack(&self, temp_path: impl AsRef<Path>) -> Result<(), EzDbError> {
        let path_str = temp_path.as_ref().to_str().unwrap_or("");
        let c_path = CString::new(path_str).map_err(|_| EzDbError::StringConversionError)?;
        let p_path = if path_str.is_empty() { std::ptr::null() } else { c_path.as_ptr() };
        self.check_status(unsafe { ffi::ez_db_pack(self.handle, p_path) })
    }

    pub fn zap(&self) -> Result<(), EzDbError> {
        self.check_status(unsafe { ffi::ez_db_zap(self.handle) })
    }

    pub fn commit(&self) -> Result<(), EzDbError> {
        self.check_status(unsafe { ffi::ez_db_commit(self.handle) })
    }

    // --- Group C-2: Search APIs ---

    pub fn locate_str(&self, fieldname: &str, target_value: &str, partial_match: bool) -> Result<(), EzDbError> {
        let c_field = CString::new(fieldname).map_err(|_| EzDbError::StringConversionError)?;
        let c_val = CString::new(target_value).map_err(|_| EzDbError::StringConversionError)?;

        let status = unsafe {
            ffi::ez_db_locate(
                self.handle,
                c_field.as_ptr(),
                c_val.as_ptr() as *const c_void,
                partial_match,
            )
        };
        self.check_status(status)
    }

    pub fn seek_by_tag(&self, tag_name: &str, keys: &[&str]) -> Result<(), EzDbError> {
        let c_tag = CString::new(tag_name).map_err(|_| EzDbError::StringConversionError)?;
        let c_keys: Result<Vec<CString>, _> = keys.iter().map(|&k| CString::new(k)).collect();
        let c_keys = c_keys.map_err(|_| EzDbError::StringConversionError)?;

        let ptrs: Vec<*const c_void> = c_keys.iter().map(|k| k.as_ptr() as *const c_void).collect();

        let status = unsafe {
            ffi::ez_db_seek_by_tag_array(self.handle, c_tag.as_ptr(), ptrs.as_ptr())
        };
        self.check_status(status)
    }

    pub fn seek_by_tag_id(&self, tag_id: u32, keys: &[&str]) -> Result<(), EzDbError> {
        let c_keys: Result<Vec<CString>, _> = keys.iter().map(|&k| CString::new(k)).collect();
        let c_keys = c_keys.map_err(|_| EzDbError::StringConversionError)?;

        let ptrs: Vec<*const c_void> = c_keys.iter().map(|k| k.as_ptr() as *const c_void).collect();

        let status = unsafe {
            ffi::ez_db_seek_by_tag_id_array(self.handle, tag_id, ptrs.as_ptr())
        };
        self.check_status(status)
    }

    // --- Group F: Index Management ---

    pub fn create_index(&self, tag_name: &str, fields_str: &str, is_unique: bool) -> Result<(), EzDbError> {
        let c_idx = CString::new(tag_name).map_err(|_| EzDbError::StringConversionError)?;
        let c_fields = CString::new(fields_str).map_err(|_| EzDbError::StringConversionError)?;

        let status = unsafe {
            ffi::ez_db_create_index(self.handle, c_idx.as_ptr(), c_fields.as_ptr(), is_unique)
        };
        self.check_status(status)
    }

    pub fn mount_index(&self, edx_path: impl AsRef<Path>, slot_id: u32) -> Result<(), EzDbError> {
        let path_str = edx_path.as_ref().to_str().ok_or(EzDbError::StringConversionError)?;
        let c_path = CString::new(path_str).map_err(|_| EzDbError::StringConversionError)?;

        let status = unsafe { ffi::ez_db_mount_index(self.handle, c_path.as_ptr(), slot_id) };
        self.check_status(status)
    }

    pub fn purge_duplicates(&self, tag_id: u32, keep_row_id: u64) -> Result<(), EzDbError> {
        self.check_status(unsafe { ffi::ez_db_purge_duplicates(self.handle, tag_id, keep_row_id) })
    }

    pub fn extract_duplicates(&self, tag_id: u32) -> Result<(), EzDbError> {
        self.check_status(unsafe { ffi::ez_db_extract_duplicates(self.handle, tag_id) })
    }

    // --- Group G: Diagnostics ---

    pub fn debug_dump_workarea(&self) {
        unsafe { ffi::ez_db_dump_workarea(self.handle) };
    }

    pub fn dump_record(&self, raw_payload: &[u8]) {
        unsafe { ffi::ez_db_dump_record(self.handle, raw_payload.as_ptr() as *const c_void) };
    }

    // Helper method to convert C status codes into Result
    fn check_status(&self, status: i32) -> Result<(), EzDbError> {
        if status == 0 {
            Ok(())
        } else {
            Err(EzDbError::OperationFailed(status))
        }
    }
}

/// RAII Drop Implementation: Guarantees automatic handle cleanup upon going out of scope.
impl Drop for EzDbEngine {
    fn drop(&mut self) {
        if self.auto_close && self.handle != 0 {
            let _ = self.close();
        }
    }
}