//! ez_dbengine.rs - High-Level Safe Rust Binding for EDB 2.0 Engine
//! Encapsulated with Flutter-like OOP design and idiomatic Rust standards.
//! 
#![allow(dead_code, unused_imports)]

use std::ffi::{c_char, c_int, CStr, CString};
use std::fmt;
use std::path::Path;

// =============================================================================
// 1. Raw C-FFI Binding Definitions (Hidden Module)
// =============================================================================
mod ffi {
    use super::*;

    #[repr(C, packed)]
    pub struct RawFieldNode {
        pub name: [u8; 52],   /* 52 Bytes UTF-8 Field Name */
        pub type_: u8,        /* 1 Byte Data Type ('C', 'N', etc.) */
        pub len: u32,         /* 4 Bytes Physical Length */
        pub dec: u8,          /* 1 Byte Decimal Places */
        pub storage: u8,      /* 1 Byte (0: Inline, 1: Remote) */
        pub offset: u32,      /* 4 Bytes Start Offset */
        pub zbf_sequence: u8, /* 1 Byte Padding */
    }

    #[repr(C, packed)]
    pub struct RawMigrateReport {
        pub total_records: u64,
        pub field_count: u32,
        pub record_size: u32,
    }

    extern "C" {
        // Database & File Management
        pub fn ez_dbcreate(filename: *const c_char, fdt: *const RawFieldNode) -> c_int;
        pub fn ez_dbuse(filename: *const c_char, rep: *mut RawMigrateReport) -> u64;
        pub fn ez_dbclose(handle: u64) -> c_int;
        pub fn ez_dbclose_all();
        pub fn ez_dbcommit(handle: u64) -> c_int;
        pub fn ez_dbpack(handle: u64) -> c_int;

        // Record-Level CRUD Operations
        pub fn ez_dbappend(handle: u64, line: *const c_char, count: u32, delim: *const c_char) -> c_int;
        pub fn ez_get_record(handle: u64, record_buf: *mut u8, rec_size: u32, include_deleted: c_int) -> c_int;
        pub fn ez_dbreplace(handle: u64, line: *const c_char, delim: *const c_char) -> c_int;
        pub fn ez_dbdelete(handle: u64) -> c_int;
        pub fn ez_dbrecall(handle: u64) -> c_int;

        // Cursor Navigation & Control
        pub fn ez_dbskip(handle: u64, step: c_int) -> c_int;
        pub fn ez_dbgo(handle: u64, rec_no: u64) -> c_int;
        pub fn ez_dbgotop(handle: u64) -> c_int;
        pub fn ez_dbgobottom(handle: u64) -> c_int;

        // Metadata & Status Query
        pub fn get_record_size(handle: u64) -> u32;
        pub fn ez_dbreccount(handle: u64) -> u64;
        pub fn ez_dbrecno(handle: u64) -> u64;
        pub fn ez_dbeof(handle: u64) -> c_int;
        pub fn ez_dbbof(handle: u64) -> c_int;

        // Tag & Index Operations
        pub fn ez_dbcreate_index(handle: u64, idx_name: *const c_char, field_name: *const c_char, is_unique: c_int) -> c_int;
        pub fn ez_dbseek_by_tag(handle: u64, idx_name: *const c_char, key: *const c_char) -> c_int;
        pub fn ez_dbset_order(handle: u64, idx_name: *const c_char) -> c_int;
        pub fn ez_dbreindex(handle: u64) -> c_int;

        // Debug & WorkArea Diagnostics
        pub fn ez_db_debug_dump_workarea(handle: u64);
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
        let copy_len = bytes.len().min(52);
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
    pub total_records: u64,
    pub field_count: u32,
    pub record_size: u32,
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
    /// Creates a new EDB database file with the specified schema definition.
    pub fn create_db(file_path: impl AsRef<Path>, schema: &[FieldDefinition]) -> Result<(), EzDbError> {
        let path_str = file_path.as_ref().to_str().ok_or(EzDbError::StringConversionError)?;
        let c_filename = CString::new(path_str).map_err(|_| EzDbError::StringConversionError)?;

        let mut raw_fdt: Vec<ffi::RawFieldNode> = schema.iter().map(|f| f.to_raw()).collect();
        // Append null terminator node (type_ = 0)
        raw_fdt.push(ffi::RawFieldNode {
            name: [0u8; 52],
            type_: 0,
            len: 0,
            dec: 0,
            storage: 0,
            offset: 0,
            zbf_sequence: 0,
        });

        let status = unsafe { ffi::ez_dbcreate(c_filename.as_ptr(), raw_fdt.as_ptr()) };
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

        let mut raw_report = ffi::RawMigrateReport {
            total_records: 0,
            field_count: 0,
            record_size: 0,
        };

        let handle = unsafe { ffi::ez_dbuse(c_filename.as_ptr(), &mut raw_report) };
        if handle == 0 {
            return Err(EzDbError::DatabaseOpenFailed);
        }

        let engine = EzDbEngine {
            handle,
            auto_close: true,
        };

        let report = MigrateReport {
            total_records: raw_report.total_records,
            field_count: raw_report.field_count,
            record_size: raw_report.record_size,
        };

        Ok((engine, report))
    }

    /// Closes all active database handles managed by the C engine across the process.
    pub fn close_all() {
        unsafe { ffi::ez_dbclose_all() };
    }

    /// Explicitly closes the current database handle.
    pub fn close(&mut self) -> Result<(), EzDbError> {
        if self.handle != 0 {
            let status = unsafe { ffi::ez_dbclose(self.handle) };
            self.handle = 0;
            if status != 0 {
                return Err(EzDbError::OperationFailed(status));
            }
        }
        Ok(())
    }

    /// Flushes dirty pages from memory buffer to physical storage.
    pub fn commit(&self) -> Result<(), EzDbError> {
        self.check_status(unsafe { ffi::ez_dbcommit(self.handle) })
    }

    /// Physically removes soft-deleted records and compacts disk storage (PACK).
    pub fn pack(&self) -> Result<(), EzDbError> {
        self.check_status(unsafe { ffi::ez_dbpack(self.handle) })
    }

    // -------------------------------------------------------------------------
    // Record-Level CRUD Methods
    // -------------------------------------------------------------------------

    /// Appends delimited CSV record(s) into the database.
    pub fn append(&self, line: &str, count: u32, delimiter: &str) -> Result<(), EzDbError> {
        let c_line = CString::new(line).map_err(|_| EzDbError::StringConversionError)?;
        let c_delim = CString::new(delimiter).map_err(|_| EzDbError::StringConversionError)?;

        let status = unsafe {
            ffi::ez_dbappend(self.handle, c_line.as_ptr(), count, c_delim.as_ptr())
        };
        self.check_status(status)
    }

    /// Reads the current record at the cursor into a byte vector.
    pub fn get_record(&self, include_deleted: bool) -> Result<Vec<u8>, EzDbError> {
        let rec_size = self.record_size();
        let mut buffer = vec![0u8; rec_size as usize];

        let status = unsafe {
            ffi::ez_get_record(
                self.handle,
                buffer.as_mut_ptr(),
                rec_size,
                if include_deleted { 1 } else { 0 },
            )
        };

        if status == 0 {
            Ok(buffer)
        } else {
            Err(EzDbError::OperationFailed(status))
        }
    }

    /// Updates/Replaces the current record at cursor with new delimited data.
    pub fn replace(&self, line: &str, delimiter: &str) -> Result<(), EzDbError> {
        let c_line = CString::new(line).map_err(|_| EzDbError::StringConversionError)?;
        let c_delim = CString::new(delimiter).map_err(|_| EzDbError::StringConversionError)?;

        let status = unsafe { ffi::ez_dbreplace(self.handle, c_line.as_ptr(), c_delim.as_ptr()) };
        self.check_status(status)
    }

    /// Soft-deletes the record at the current cursor position.
    pub fn delete(&self) -> Result<(), EzDbError> {
        self.check_status(unsafe { ffi::ez_dbdelete(self.handle) })
    }

    /// Un-deletes (recalls) the soft-deleted record at cursor position.
    pub fn recall(&self) -> Result<(), EzDbError> {
        self.check_status(unsafe { ffi::ez_dbrecall(self.handle) })
    }

    // -------------------------------------------------------------------------
    // Cursor Navigation Methods
    // -------------------------------------------------------------------------

    /// Moves the cursor relative to its current position (+forward / -backward).
    pub fn skip(&self, step: i32) -> Result<(), EzDbError> {
        self.check_status(unsafe { ffi::ez_dbskip(self.handle, step) })
    }

    /// Jumps directly to a specific 1-based record number.
    pub fn go_to(&self, record_number: u64) -> Result<(), EzDbError> {
        self.check_status(unsafe { ffi::ez_dbgo(self.handle, record_number) })
    }

    /// Moves the cursor to the first record in active order.
    pub fn go_top(&self) -> Result<(), EzDbError> {
        self.check_status(unsafe { ffi::ez_dbgotop(self.handle) })
    }

    /// Moves the cursor to the last record in active order.
    pub fn go_bottom(&self) -> Result<(), EzDbError> {
        self.check_status(unsafe { ffi::ez_dbgobottom(self.handle) })
    }

    // -------------------------------------------------------------------------
    // Metadata & Status Query Methods
    // -------------------------------------------------------------------------

    /// Returns the fixed stride size (in bytes) of a single record.
    pub fn record_size(&self) -> u32 {
        unsafe { ffi::get_record_size(self.handle) }
    }

    /// Returns the total number of records in the database.
    pub fn record_count(&self) -> u64 {
        unsafe { ffi::ez_dbreccount(self.handle) }
    }

    /// Returns the current 1-based record index position.
    pub fn record_no(&self) -> u64 {
        unsafe { ffi::ez_dbrecno(self.handle) }
    }

    /// Checks whether the cursor has reached End of File (EOF).
    pub fn is_eof(&self) -> bool {
        unsafe { ffi::ez_dbeof(self.handle) != 0 }
    }

    /// Checks whether the cursor is at Beginning of File (BOF).
    pub fn is_bof(&self) -> bool {
        unsafe { ffi::ez_dbbof(self.handle) != 0 }
    }

    // -------------------------------------------------------------------------
    // Index & Tag Search Methods
    // -------------------------------------------------------------------------

    /// Builds a tag index (EDX) on a specific field.
    pub fn create_index(&self, index_name: &str, field_name: &str, is_unique: bool) -> Result<(), EzDbError> {
        let c_idx = CString::new(index_name).map_err(|_| EzDbError::StringConversionError)?;
        let c_field = CString::new(field_name).map_err(|_| EzDbError::StringConversionError)?;

        let status = unsafe {
            ffi::ez_dbcreate_index(
                self.handle,
                c_idx.as_ptr(),
                c_field.as_ptr(),
                if is_unique { 1 } else { 0 },
            )
        };
        self.check_status(status)
    }

    /// Performs tag index seeking for a search key and aligns cursor to the first match.
    pub fn seek_by_tag(&self, index_name: &str, key: &str) -> Result<(), EzDbError> {
        let c_idx = CString::new(index_name).map_err(|_| EzDbError::StringConversionError)?;
        let c_key = CString::new(key).map_err(|_| EzDbError::StringConversionError)?;

        let status = unsafe { ffi::ez_dbseek_by_tag(self.handle, c_idx.as_ptr(), c_key.as_ptr()) };
        self.check_status(status)
    }

    /// Changes the active controlling index tag.
    pub fn set_order(&self, index_name: &str) -> Result<(), EzDbError> {
        let c_idx = CString::new(index_name).map_err(|_| EzDbError::StringConversionError)?;
        let status = unsafe { ffi::ez_dbset_order(self.handle, c_idx.as_ptr()) };
        self.check_status(status)
    }

    /// Rebuilds all tag indices associated with this database file.
    pub fn reindex(&self) -> Result<(), EzDbError> {
        self.check_status(unsafe { ffi::ez_dbreindex(self.handle) })
    }

    // -------------------------------------------------------------------------
    // Diagnostics
    // -------------------------------------------------------------------------

    /// Dumps the internal WorkArea security audit state to stdout.
    pub fn debug_dump_workarea(&self) {
        unsafe { ffi::ez_db_debug_dump_workarea(self.handle) };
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