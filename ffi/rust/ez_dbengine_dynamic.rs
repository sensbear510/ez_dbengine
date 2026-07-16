/* --- [ez_dbengine_dynamic.rs] Pure Runtime Dynamic Loader --- */
/* 🧱 Technical English Dynamic Linkage Matrix (100% ABI Aligned) */

use std::ffi::{CString, CStr};
use std::os::raw::{c_char, c_void};
use std::path::Path;

// Import the physical memory constraints verified from ez_def.h
use crate::ez_dbengine::{EzMigrateReport, EzFieldNode, EZ_MAX_FDT_NODES, EZ_MAX_TAGS}; 

/* ⚙️ Core ABI Function Pointer Signatures - Perfectly Paired with ez_engine_core.c */
type FnEzDbUse = unsafe extern "C" fn(path: *const c_char, report: *mut EzMigrateReport) -> u64;
type FnEzDbClose = unsafe extern "C" fn(h: u64) -> i32;
type FnEzDbRecNo = unsafe extern "C" fn(h: u64) -> i64;
type FnEzDbLastRec = unsafe extern "C" fn(h: u64) -> i64;
type FnEzDbGoTop = unsafe extern "C" fn(h: u64) -> i32;
type FnEzDbGoBottom = unsafe extern "C" fn(h: u64) -> i32;
type FnEzDbSkip = unsafe extern "C" fn(h: u64, n: i32) -> i32;
type FnEzDbEof = unsafe extern "C" fn(h: u64) -> bool;
type FnEzDbBof = unsafe extern "C" fn(h: u64) -> bool;
type FnEzDbDebugDumpWorkArea = unsafe extern "C" fn(h: u64);

/* 🚀 ABI ALIGNED PATHWAYS: Refactored to void pointers to secure string/struct dual-rail pass */
type FnEzDbAppend = unsafe extern "C" fn(h: u64, data: *const c_void, rec_count: u32, delim: *const c_char) -> i32;
type FnEzDbRowReplace = unsafe extern "C" fn(h: u64, data: *const c_void, delim: *const c_char) -> i32;
type FnEzDbDelete = unsafe extern "C" fn(h: u64) -> i32;
type FnEzDbPack = unsafe extern "C" fn(h: u64, path: *const c_char) -> i32;
type FnEzDbGetRecordVector = unsafe extern "C" fn(h: u64, out_struct_array: *mut c_void, p_count: *mut u32, struct_size: u32, strip_str: bool) -> i32;

/// Object-Oriented Host Core tracking live OS Library Handles.
pub struct EzDynamicDBEngine {
    _lib: libloading::Library, // Keeps the underlying OS dlopen/LoadLibrary handle alive in scope
    
    /* Cached raw memory pointers to specific engine symbol markers */
    _ez_dbuse: FnEzDbUse,
    _ez_dbclose: FnEzDbClose,
    _ez_db_recno: FnEzDbRecNo,
    _ez_db_lastrec: FnEzDbLastRec,
    _ez_dbgotop: FnEzDbGoTop,
    _ez_dbgobottom: FnEzDbGoBottom,
    _ez_dbskip: FnEzDbSkip,
    _ez_db_eof: FnEzDbEof,
    _ez_db_bof: FnEzDbBof,
    _ez_db_debug_dump_workarea: FnEzDbDebugDumpWorkArea,
    
    /* Atomic multi-threaded system symbols */
    _ez_dbappend: FnEzDbAppend,
    _ez_dbrowreplace: FnEzDbRowReplace,
    _ez_dbdelete: FnEzDbDelete,
    _ez_dbpack: FnEzDbPack,
    _ez_db_get_record_vector: FnEzDbGetRecordVector,

    pub handle: u64, // The 64-bit fingerprint handle returned from the core
    pub report: Box<EzMigrateReport>,
    pub active_ebf_path: String, // Tracked to ensure PACK operation possesses target path parameters
}

impl EzDynamicDBEngine {
    /// Explicit runtime binary loading mapping natively to dlopen / LoadLibrary.
    pub unsafe fn load_and_use<P: AsRef<Path>>(lib_path: P, ebf_path: &str) -> Result<Self, String> {
        /* Open the physical library block tracking architecture boundaries */
        let lib = libloading::Library::new(lib_path.as_ref())
            .map_err(|e| format!("OS Loader Error: Failed to dynamic load binary file. Details: {}", e))?;

        /* Harvest pristine function pointer virtual addresses from the loaded code segment */
        let _ez_dbuse: libloading::Symbol<FnEzDbUse> = lib.get(b"ez_dbuse\0").map_err(|_| "Symbol Missing: ez_dbuse")?;
        let _ez_dbclose: libloading::Symbol<FnEzDbClose> = lib.get(b"ez_dbclose\0").map_err(|_| "Symbol Missing: ez_dbclose")?;
        let _ez_db_recno: libloading::Symbol<FnEzDbRecNo> = lib.get(b"ez_db_recno\0").map_err(|_| "Symbol Missing: ez_db_recno")?;
        let _ez_db_lastrec: libloading::Symbol<FnEzDbLastRec> = lib.get(b"ez_db_lastrec\0").map_err(|_| "Symbol Missing: ez_db_lastrec")?;
        let _ez_dbgotop: libloading::Symbol<FnEzDbGoTop> = lib.get(b"ez_dbgotop\0").map_err(|_| "Symbol Missing: ez_dbgotop")?;
        let _ez_dbgobottom: libloading::Symbol<FnEzDbGoBottom> = lib.get(b"ez_dbgobottom\0").map_err(|_| "Symbol Missing: ez_dbgobottom")?;
        let _ez_dbskip: libloading::Symbol<FnEzDbSkip> = lib.get(b"ez_dbskip\0").map_err(|_| "Symbol Missing: ez_dbskip")?;
        let _ez_db_eof: libloading::Symbol<FnEzDbEof> = lib.get(b"ez_db_eof\0").map_err(|_| "Symbol Missing: ez_db_eof")?;
        let _ez_db_bof: libloading::Symbol<FnEzDbBof> = lib.get(b"ez_db_bof\0").map_err(|_| "Symbol Missing: ez_db_bof")?;
        let _ez_db_debug_dump_workarea: libloading::Symbol<FnEzDbDebugDumpWorkArea> = lib.get(b"ez_db_debug_dump_workarea\0").map_err(|_| "Symbol Missing: ez_db_debug_dump_workarea")?;

        /* Capture the multi-threaded atomic symbols */
        let _ez_dbappend: libloading::Symbol<FnEzDbAppend> = lib.get(b"ez_dbappend\0").map_err(|_| "Symbol Missing: ez_dbappend")?;
        let _ez_dbrowreplace: libloading::Symbol<FnEzDbRowReplace> = lib.get(b"ez_dbrowreplace\0").map_err(|_| "Symbol Missing: ez_dbrowreplace")?;
        let _ez_dbdelete: libloading::Symbol<FnEzDbDelete> = lib.get(b"ez_dbdelete\0").map_err(|_| "Symbol Missing: ez_dbdelete")?;
        let _ez_dbpack: libloading::Symbol<FnEzDbPack> = lib.get(b"ez_dbpack\0").map_err(|_| "Symbol Missing: ez_dbpack")?;
        let _ez_db_get_record_vector: libloading::Symbol<FnEzDbGetRecordVector> = lib.get(b"ez_db_get_record_vector\0").map_err(|_| "Symbol Missing: ez_db_get_record_vector")?;

        /* Dereference symbols to copy naked raw function pointers */
        let _ez_dbuse = *_ez_dbuse; let _ez_dbclose = *_ez_dbclose;
        let _ez_db_recno = *_ez_db_recno; let _ez_db_lastrec = *_ez_db_lastrec;
        let _ez_dbgotop = *_ez_dbgotop; let _ez_dbgobottom = *_ez_dbgobottom;
        let _ez_dbskip = *_ez_dbskip; let _ez_db_eof = *_ez_db_eof;
        let _ez_db_bof = *_ez_db_bof; 
        let _ez_db_debug_dump_workarea = *_ez_db_debug_dump_workarea;
        
        let _ez_dbappend = *_ez_dbappend;
        let _ez_dbrowreplace = *_ez_dbrowreplace;
        let _ez_dbdelete = *_ez_dbdelete;
        let _ez_dbpack = *_ez_dbpack;
        let _ez_db_get_record_vector = *_ez_db_get_record_vector;

        /* Prepare memory workspace alignment for header caching */
        let c_ebf_path = CString::new(ebf_path).map_err(|_| "String mapping mismatch")?;
        let mut report = Box::new(std::mem::zeroed::<EzMigrateReport>());

        /* Fire the harvested pointer to capture active WorkArea context */
        let handle = _ez_dbuse(c_ebf_path.as_ptr(), report.as_mut() as *mut EzMigrateReport);
        if handle == 0 {
            return Err("Core Injection Denied: Target EBF context instantiation failed.".to_string());
        }

        Ok(Self {
            _lib: lib,
            _ez_dbuse, _ez_dbclose, _ez_db_recno, _ez_db_lastrec,
            _ez_dbgotop, _ez_dbgobottom, _ez_dbskip, _ez_db_eof, _ez_db_bof,
            _ez_db_debug_dump_workarea,
            _ez_dbappend, _ez_dbrowreplace, _ez_dbdelete, _ez_dbpack, _ez_db_get_record_vector,
            handle,
            report,
            active_ebf_path: ebf_path.to_string(),
        })
    }

    // --- [Naked Runtime Vector Passthroughs] ---
    pub fn go_top(&self) { unsafe { (self._ez_dbgotop)(self.handle); } }
    pub fn go_bottom(&self) { unsafe { (self._ez_dbgobottom)(self.handle); } }
    pub fn skip(&self, n: i32) { unsafe { (self._ez_dbskip)(self.handle, n); } }
    pub fn eof(&self) -> bool { unsafe { (self._ez_db_eof)(self.handle) } }
    pub fn bof(&self) -> bool { unsafe { (self._ez_db_bof)(self.handle) } }
    pub fn rec_no(&self) -> i64 { unsafe { (self._ez_db_recno)(self.handle) } }
    pub fn last_rec(&self) -> i64 { unsafe { (self._ez_db_lastrec)(self.handle) } }
    pub fn debug_dump_workarea(&self) { unsafe { (self._ez_db_debug_dump_workarea)(self.handle); } }

    /* ----------------------------------------------------------------- */
    /* 🚀 PURE ATOMIC COUPLING INTERFACES WITH CORRECT INTEROP TYPES     */
    /* ----------------------------------------------------------------- */

    /// 📥 ATOMIC STRIP APPEND (Perfect for Web UI "SAVE" Channel)
    pub fn append_row_string(&self, row_csv_data: &str) -> Result<i32, String> {
        let c_data = CString::new(row_csv_data).map_err(|_| "Invalid string payload")?;
        let c_delim = CString::new(",").unwrap();
        
        let status = unsafe {
            (self._ez_dbappend)(self.handle, c_data.as_ptr() as *const c_void, 1, c_delim.as_ptr())
        };
        
        if status == 0 { Ok(0) } else { Err(format!("Engine Append Error: Code {}", status)) }
    }

    /// 📝 ATOMIC WHOLE-ROW OVERWRITE (Perfect for Web UI 1:1 Overwrite)
    pub fn update_row_string(&self, row_csv_data: &str) -> Result<i32, String> {
        let c_data = CString::new(row_csv_data).map_err(|_| "Invalid string payload")?;
        let c_delim = CString::new(",").unwrap();
        
        let status = unsafe {
            (self._ez_dbrowreplace)(self.handle, c_data.as_ptr() as *const c_void, c_delim.as_ptr())
        };
        
        if status == 0 { Ok(0) } else { Err(format!("Engine Overwrite Error: Code {}", status)) }
    }

    /// 🗑️ PHYSICAL LOGICAL FLIP (MSB Setter)
    pub fn delete_row(&self) -> i32 {
        unsafe { (self._ez_dbdelete)(self.handle) }
    }

    /// ⚙️ HEAVY-MODE RECONSTRUCTION PACK 
    /// Correctly forwards the tracked runtime EBF path parameters down to C sub-layer.
    pub fn pack(&self) -> i32 {
        let c_path = CString::new(self.active_ebf_path.as_str()).unwrap_or_default();
        unsafe { (self._ez_dbpack)(self.handle, c_path.as_ptr()) }
    }

    /// 📊 LONGITUDINAL VECTOR FACTOR EXTRACTION (Paged Virtual Grid Channel)
    pub fn get_record_vector(&self, raw_buffer: *mut c_void, p_count: &mut u32, struct_size: u32, strip_str: bool) -> i32 {
        unsafe {
            (self._ez_db_get_record_vector)(self.handle, raw_buffer, p_count as *mut u32, struct_size, strip_str)
        }
    }
}

impl Drop for EzDynamicDBEngine {
    /// Symmetric Asset Reclamation: Unmaps handle before dropping OS library reference.
    fn drop(&mut self) {
        if self.handle != 0 {
            unsafe { (self._ez_dbclose)(self.handle) };
            self.handle = 0;
        }
    }
}