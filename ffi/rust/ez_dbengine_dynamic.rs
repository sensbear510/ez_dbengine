/* --- [ez_dbengine_dynamic.rs] Pure Runtime Dynamic Loader --- */
/* 🧱 Technical English Dynamic Linkage Matrix (0% Compile-time Binding Tax) */

use std::ffi::{CString, CStr};
use std::os::raw::{c_char, c_void};
use std::path::Path;

// Import the physical memory constraints verified from ez_def.h
use crate::ez_dbengine::{EzMigrateReport, EzFieldNode, EZ_MAX_FDT_NODES, EZ_MAX_TAGS}; 

/* Define raw function pointer signatures fully matching the C11 ABI */
type FnEzDbUse = unsafe extern "C" fn(path: *const c_char, report: *mut EzMigrateReport) -> u64;
type FnEzDbClose = unsafe extern "C" fn(h: u64) -> i32;
type FnEzDbRecNo = unsafe extern "C" fn(h: u64) -> i64;
type FnEzDbLastRec = unsafe extern "C" fn(h: u64) -> i64;
type FnEzDbGoTop = unsafe extern "C" fn(h: u64) -> i32;
type FnEzDbGoBottom = unsafe extern "C" fn(h: u64) -> i32;
type FnEzDbSkip = unsafe extern "C" fn(h: u64, n: i32) -> i32;
type FnEzDbEof = unsafe extern "C" fn(h: u64) -> bool;
type FnEzDbBof = unsafe extern "C" fn(h: u64) -> bool;
type FnEzDbPack = unsafe extern "C" fn(h: u64, arg1: *const c_char) -> i32;
type FnEzDbDebugDumpWorkArea = unsafe extern "C" fn(h: u64);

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
    _ez_dbpack: FnEzDbPack,
    _ez_db_debug_dump_workarea: FnEzDbDebugDumpWorkArea,

    pub handle: u64, // The 64-bit fingerprint handle returned from the core
    pub report: Box<EzMigrateReport>,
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
        let _ez_dbpack: libloading::Symbol<FnEzDbPack> = lib.get(b"ez_dbpack\0").map_err(|_| "Symbol Missing: ez_dbpack")?;
        let _ez_db_debug_dump_workarea: libloading::Symbol<FnEzDbDebugDumpWorkArea> = lib.get(b"ez_db_debug_dump_workarea\0").map_err(|_| "Symbol Missing: ez_db_debug_dump_workarea")?;

        /* Dereference symbols to copy naked raw function pointers */
        let _ez_dbuse = *_ez_dbuse; let _ez_dbclose = *_ez_dbclose;
        let _ez_db_recno = *_ez_db_recno; let _ez_db_lastrec = *_ez_db_lastrec;
        let _ez_dbgotop = *_ez_dbgotop; let _ez_dbgobottom = *_ez_dbgobottom;
        let _ez_dbskip = *_ez_dbskip; let _ez_db_eof = *_ez_db_eof;
        let _ez_db_bof = *_ez_db_bof; let _ez_dbpack = *_ez_dbpack;
        let _ez_db_debug_dump_workarea = *_ez_db_debug_dump_workarea;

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
            _ez_dbpack, _ez_db_debug_dump_workarea,
            handle,
            report,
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
    
    pub fn pack(&self) -> i32 {
        let c_arg = CString::new("").unwrap_or_default();
        unsafe { (self._ez_dbpack)(self.handle, c_arg.as_ptr()) }
    }
}

impl Drop for EzDynamicDBEngine {
    /// Symmetric Asset Reclamation: Unmaps handle before dropping OS library reference.
    fn drop(&mut self) {
        if self.handle != 0 {
            unsafe { (self._ez_dbclose)(self.handle) };
            self.handle = 0;
        }
        /* OS reference count for the library decrements here automatically */
    }
}