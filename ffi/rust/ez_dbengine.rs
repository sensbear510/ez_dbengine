/* --- [ez_dbengine.rs] Complete Cross-Platform C11 ABI Align --- */
/* 🧱 Technical English Core Component Linkage (100% Aligned with ez_engine.h) */

use std::os::raw::{c_char, c_void};

// --- [Section 1: Physical Structure Layout Definitions] ---

#[repr(C, packed(1))]
pub struct EzFieldNode {
    pub name: [c_char; 16],
    pub field_type: c_char,
    pub len: u8,
    pub dec: u8,
    pub offset: u16,
}

#[repr(C, packed(1))]
pub struct EzMigrateReport {
    pub status: u32,
    pub error_code: u32,
    pub total_recs: u64,
    pub recovered_recs: u64,
    pub message: [u8; 128],
}

#[repr(C, packed(1))]
pub struct EzResultSet {
    pub data_ptr: *mut c_void,
    pub actual_count: u32,
    pub total_bytes: u32,
    pub reserved: u32,
}

/// Dynamic State Observer Callback Function Pointer Type.
pub type EzStateObserver = extern "C" fn(slot: u32, event: u32, offset: u64, len: u32, buffer: *const c_void);

// --- [Section 2: Native Dynamic Library Foreign Function Interface] ---

#[link(name = "ez_dbengine")]
extern "C" {
    /* Group A: Initialization, WorkArea, and File Management */
    pub fn ez_io_init(forced_mode: i32) -> i32;
    pub fn ez_createstorage(map: *mut EzFieldNode) -> i32;
    pub fn ez_dbcreate(path: *const c_char, map: *mut EzFieldNode) -> i32;
    pub fn ez_dbalter(h: u64, path: *const c_char, new_map: *mut EzFieldNode, report: *mut EzMigrateReport) -> i32;
    pub fn ez_db_reconstruct(h: u64, path: *const c_char, report: *mut EzMigrateReport) -> i32;
    pub fn ez_dbuse(path: *const c_char, report: *mut EzMigrateReport) -> u64;
    pub fn ez_dbclose(h: u64) -> i32;
    pub fn ez_dbclose_all() -> i32;

    /* Group B: Navigation and State (Clipper Semantics) */
    pub fn ez_dbgotop(h: u64) -> i32;
    pub fn ez_dbgobottom(h: u64) -> i32;
    pub fn ez_dbskip(h: u64, n: i32) -> i32;
    pub fn ez_db_eof(h: u64) -> bool;
    pub fn ez_db_bof(h: u64) -> bool;
    pub fn ez_db_found(h: u64) -> bool;
    pub fn ez_db_recno(h: u64) -> i64;
    pub fn ez_db_lastrec(h: u64) -> i64;
    pub fn ez_dbgoto(h: u64, recno: u64) -> i32;
    pub fn ez_db_recsiz(h: u64) -> i32;

    /* Group C: Data Manipulation (128B Physical Protection & Atomicity) */
    pub fn ez_dbseek_by_tag(h: u64, tag_name: *const c_char, ...) -> i32;
    pub fn ez_dbseek_by_tag_id(h: u64, tag_id: u32, ...) -> i32;
    pub fn ez_dbseek_by_tag_array(h: u64, tag_name: *const c_char, values: *const *const c_void) -> i32;
    pub fn ez_dbseek_by_tag_id_array(h: u64, tag_id: u32, values: *const *const c_void) -> i32;
    pub fn ez_dblocate(h: u64, fieldname: *const c_char, target_value: *const c_void, partial_match: bool) -> i32;
    pub fn ez_dbappend(h: u64, data: *const c_void, rec_count: u32, delim: *const c_char) -> i32;
    pub fn ez_dbrowreplace(h: u64, data: *const c_void, delim: *const c_char) -> i32;
    pub fn ez_dbinsert(h: u64, data: *const c_void, rec_count: u32, delim: *const c_char) -> i32;
    pub fn ez_dbreplace(h: u64, fieldname: *const c_char, val: *const c_void) -> i32;
    pub fn ez_get_record(h: u64, buffer: *mut c_void, buffer_size: u32, include_deleted: bool) -> i32;
    pub fn ez_dbdeleted(h: u64) -> bool;
    pub fn ez_dbdelete(h: u64) -> i32;
    pub fn ez_dbpack(h: u64, arg1: *const c_char) -> i32;
    pub fn ez_dbcommit(h: u64) -> i32;

    /* Group D: Batch Data Delivery (dba.c Core) */
    pub fn ez_dbget_batch_alloc(h: u64, out_set: *mut EzResultSet, key: *const c_void) -> i32;
    pub fn ez_free_result(set: *mut EzResultSet);

    /* Group E: Utility and Security Defense */
    pub fn ez_core_get_progress() -> f64;
    pub fn ez_db_verify_schema(wa: *mut c_void, expected_hash: u32) -> i32;

    /* Group F: Cross-Platform I/O and Tools */
    pub fn _platform_read_raw(hFile: *mut c_void, offset: u64, buffer: *const c_void, len: u32) -> i32;
    pub fn _platform_write_raw(hFile: *mut c_void, offset: u64, buf: *const c_void, len: u32) -> i32;
    pub fn ez_util_compute_hash(wa: *mut c_void, data: *const c_void, len: u32) -> u64;
    pub fn ez_util_pad_blank(str_ptr: *mut u8, len: u32);
    pub fn ez_util_file_replace(path: *const c_char, tmp_path: *const c_char) -> i32;
    pub fn ez_db_mount_index(h: u64, edx_path: *const c_char, slot_id: u32) -> i32;
    pub fn ez_db_get_record_vector(h: u64, out_struct_array: *mut c_void, p_count: *mut u32, struct_size: u32, strip_str: bool) -> i32;
    pub fn ez_handshake_verify(data_file: *const c_char) -> i32;
    pub fn ez_handshake_generate(data_file: *const c_char) -> i32;
    pub fn ez_dbcreate_index(h: u64, tag_name: *const c_char, fields_str: *const c_char) -> i32;
    pub fn _internal_build_node(tag: *mut c_void, p_rec: *mut c_void, p_node: *mut c_char);

    /* Group G: Event Observation and State Monitoring */
    pub fn ez_set_state_observer(cb: EzStateObserver);
    pub fn ez_db_debug_dump_workarea(h: u64);
    pub fn ez_dbpurge_duplicates(h: u64, tag_id: u32, keep_row_id: u64) -> i32;
    pub fn ez_dbextract_duplicates(h: u64, tag_id: u32) -> i32;
    pub fn ez_db_dump_record(h: u64, record_payload: *const c_void);
}

// --- [Section 3: Object-Oriented High-Level Wrapper Architecture] ---

pub struct EzDBEngine {
    pub handle: u64,
    pub report: Box<EzMigrateReport>,
}

impl EzDBEngine {
    /// Global Engine Subsystem Pre-Flight Initialization.
    pub fn io_init(forced_mode: i32) -> i32 {
        unsafe { ez_io_init(forced_mode) }
    }

    /// Opens the targeted table storage asset and instantiates a 64-bit DNA handle block.
    pub fn open(path: &str) -> Result<Self, i32> {
        let c_path = std::ffi::CString::new(path).map_err(|_| -1)?;
        let mut report = Box::new(unsafe { std::mem::zeroed::<EzMigrateReport>() });

        let h = unsafe { ez_dbuse(c_path.as_ptr(), report.as_mut() as *mut EzMigrateReport) };
        if h == 0 {
            return Err(-2);
        }

        Ok(Self { handle: h, report })
    }

    // --- [Navigation Operators] ---
    pub fn go_top(&self) -> i32 { unsafe { ez_dbgotop(self.handle) } }
    pub fn go_bottom(&self) -> i32 { unsafe { ez_dbgobottom(self.handle) } }
    pub fn skip(&self, n: i32) -> i32 { unsafe { ez_dbskip(self.handle, n) } }
    pub fn go_to(&self, recno: u64) -> i32 { unsafe { ez_dbgoto(self.handle, recno) } }
    
    // --- [State Indicators] ---
    pub fn eof(&self) -> bool { unsafe { ez_db_eof(self.handle) } }
    pub fn bof(&self) -> bool { unsafe { ez_db_bof(self.handle) } }
    pub fn found(&self) -> bool { unsafe { ez_db_found(self.handle) } }
    pub fn rec_no(&self) -> i64 { unsafe { ez_db_recno(self.handle) } }
    pub fn last_rec(&self) -> i64 { unsafe { ez_db_lastrec(self.handle) } }
    pub fn record_size(&self) -> i32 { unsafe { ez_db_recsiz(self.handle) } }

    // --- [Data Mutation & Ingestion Controls] ---
    pub fn seek_by_tag_id_array(&self, tag_id: u32, keys: &[&str]) -> bool {
        let mut c_strings = Vec::new();
        let mut ptr_array = Vec::with_capacity(keys.len());

        for key in keys {
            if let Ok(c_str) = std::ffi::CString::new(*key) {
                c_strings.push(c_str);
            }
        }
        if c_strings.len() != keys.len() { return false; }
        for c_str in &c_strings {
            ptr_array.push(c_str.as_ptr() as *const c_void);
        }

        let res = unsafe { ez_dbseek_by_tag_id_array(self.handle, tag_id, ptr_array.as_ptr()) };
        res == 0
    }

    pub fn append(&self, data: *const c_void, rec_count: u32, delimiter: &str) -> i32 {
        let c_delim = std::ffi::CString::new(delimiter).unwrap_or_default();
        unsafe { ez_dbappend(self.handle, data, rec_count, c_delim.as_ptr()) }
    }

    pub fn row_replace(&self, data: *const c_void, delimiter: &str) -> i32 {
        let c_delim = std::ffi::CString::new(delimiter).unwrap_or_default();
        unsafe { ez_dbrowreplace(self.handle, data, c_delim.as_ptr()) }
    }

    pub fn commit(&self) -> i32 { unsafe { ez_dbcommit(self.handle) } }

    // --- [Index Management & Utility] ---
    pub fn create_index(&self, tag_name: &str, fields_str: &str) -> i32 {
        let c_tag = std::ffi::CString::new(tag_name).unwrap_or_default();
        let c_fields = std::ffi::CString::new(fields_str).unwrap_or_default();
        unsafe { ez_dbcreate_index(self.handle, c_tag.as_ptr(), c_fields.as_ptr()) }
    }

    pub fn purge_duplicates(&self, tag_id: u32, keep_row_id: u64) -> i32 {
        unsafe { ez_dbpurge_duplicates(self.handle, tag_id, keep_row_id) }
    }

    pub fn debug_dump_workarea(&self) {
        unsafe { ez_db_debug_dump_workarea(self.handle) };
    }
}

impl Drop for EzDBEngine {
    fn drop(&mut self) {
        if self.handle != 0 {
            unsafe { ez_dbclose(self.handle) };
            self.handle = 0;
        }
    }
}