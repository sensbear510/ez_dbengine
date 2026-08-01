import ctypes
import os
import platform
from typing import List, Dict, Union, Optional, Callable, Any

# --- [1. Dynamic Library Loading and Cross-Platform Resolution] ---
_current_dir = os.path.dirname(os.path.abspath(__file__))
_system = platform.system()

if _system == "Windows":
    _lib_name = "ez_dbengine.dll"
elif _system == "Darwin":
    _lib_name = "libez_dbengine.dylib"
else:
    _lib_name = "libez_dbengine.so"

_lib_path = os.path.join(_current_dir, _lib_name)

try:
    _lib = ctypes.CDLL(_lib_path)
except Exception as e:
    raise RuntimeError(f"Failed to load engine dynamic library: {_lib_path}. Error: {e}")


# --- [2. Low-Level C Structure Definitions (Aligned with ez_def.h & FDT geometry)] ---
class _EZ_FIELD_NODE(ctypes.Structure):
    """64-Byte Physical FDT Field Node"""
    _pack_ = 1
    _fields_ = [
        ("name", ctypes.c_char * 52),     # 52 Bytes
        ("type", ctypes.c_char),           # 1 Byte ('C', 'N', 'B', etc.)
        ("len", ctypes.c_uint32),          # 4 Bytes
        ("dec", ctypes.c_uint8),           # 1 Byte
        ("reserved", ctypes.c_uint8 * 6)    # 6 Bytes Alignment Padding
    ]


class _EZ_MIGRATE_REPORT(ctypes.Structure):
    """152-Byte Migrate / Recovery Report Structure"""
    _pack_ = 1
    _fields_ = [
        ("status", ctypes.c_uint32),
        ("error_code", ctypes.c_uint32),
        ("total_recs", ctypes.c_uint64),
        ("recovered_recs", ctypes.c_uint64),
        ("message", ctypes.c_char * 128),
    ]

# Observer callback signature definition
# typedef void (*EZ_STATE_OBSERVER)(u32 slot, u32 event, u64 offset, u32 len, ez_pcvoid buffer);
OBSERVER_CALLBACK_TYPE = ctypes.CFUNCTYPE(
    None, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint64, ctypes.c_uint32, ctypes.c_void_p
)


# --- [3. C API Function Signatures (1:1 Binding with ez_engine.h)] ---

# Group A: Creation & Schema Evolution
_lib.ez_dbcreate.argtypes = [ctypes.c_char_p, ctypes.POINTER(_EZ_FIELD_NODE)]
_lib.ez_dbcreate.restype = ctypes.c_int32

_lib.ez_dbalter.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.POINTER(_EZ_FIELD_NODE), ctypes.POINTER(_EZ_MIGRATE_REPORT)]
_lib.ez_dbalter.restype = ctypes.c_int32

_lib.ez_db_reconstruct.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.POINTER(_EZ_MIGRATE_REPORT)]
_lib.ez_db_reconstruct.restype = ctypes.c_int32

_lib.ez_dbuse.argtypes = [ctypes.c_char_p, ctypes.POINTER(_EZ_MIGRATE_REPORT)]
_lib.ez_dbuse.restype = ctypes.c_uint64

_lib.ez_dbclose.argtypes = [ctypes.c_uint64]
_lib.ez_dbclose.restype = ctypes.c_int32

_lib.ez_dbclose_all.argtypes = []
_lib.ez_dbclose_all.restype = ctypes.c_int32

_lib.ez_db_set_vacumm.argtypes = [ctypes.c_uint64, ctypes.c_float, ctypes.c_uint32]
_lib.ez_db_set_vacumm.restype = None

# Group B: Navigation & State (Clipper Semantics)
_lib.ez_dbgotop.argtypes = [ctypes.c_uint64]
_lib.ez_dbgotop.restype = ctypes.c_int32

_lib.ez_dbgobottom.argtypes = [ctypes.c_uint64]
_lib.ez_dbgobottom.restype = ctypes.c_int32

_lib.ez_dbskip.argtypes = [ctypes.c_uint64, ctypes.c_int32]
_lib.ez_dbskip.restype = ctypes.c_int32

_lib.ez_db_eof.argtypes = [ctypes.c_uint64]
_lib.ez_db_eof.restype = ctypes.c_bool

_lib.ez_db_bof.argtypes = [ctypes.c_uint64]
_lib.ez_db_bof.restype = ctypes.c_bool

_lib.ez_db_found.argtypes = [ctypes.c_uint64]
_lib.ez_db_found.restype = ctypes.c_bool

_lib.ez_db_recno.argtypes = [ctypes.c_uint64]
_lib.ez_db_recno.restype = ctypes.c_int64

_lib.ez_db_lastrec.argtypes = [ctypes.c_uint64]
_lib.ez_db_lastrec.restype = ctypes.c_int64

_lib.ez_dbgoto.argtypes = [ctypes.c_uint64, ctypes.c_uint64]
_lib.ez_dbgoto.restype = ctypes.c_int32

_lib.ez_db_recsiz.argtypes = [ctypes.c_uint64]
_lib.ez_db_recsiz.restype = ctypes.c_int32

_lib.get_record_size.argtypes = [ctypes.c_uint64]
_lib.get_record_size.restype = ctypes.c_uint32

_lib.get_record_count.argtypes = [ctypes.c_uint64]
_lib.get_record_count.restype = ctypes.c_uint64

_lib.get_current_rec.argtypes = [ctypes.c_uint64]
_lib.get_current_rec.restype = ctypes.c_uint64

# Group C: Data Manipulation & Search
_lib.ez_dbseek_by_tag_array.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p)]
_lib.ez_dbseek_by_tag_array.restype = ctypes.c_int32

_lib.ez_dbseek_by_tag_id_array.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.POINTER(ctypes.c_void_p)]
_lib.ez_dbseek_by_tag_id_array.restype = ctypes.c_int32

_lib.ez_dblocate.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_void_p, ctypes.c_bool]
_lib.ez_dblocate.restype = ctypes.c_int32

_lib.ez_dbappend.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_char_p]
_lib.ez_dbappend.restype = ctypes.c_int32

_lib.ez_dbrowreplace.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_char_p]
_lib.ez_dbrowreplace.restype = ctypes.c_int32

_lib.ez_dbinsert.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_char_p]
_lib.ez_dbinsert.restype = ctypes.c_int32

_lib.ez_dbreplace.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_void_p]
_lib.ez_dbreplace.restype = ctypes.c_int32

_lib.ez_get_record.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_bool]
_lib.ez_get_record.restype = ctypes.c_int32

_lib.ez_dbdeleted.argtypes = [ctypes.c_uint64]
_lib.ez_dbdeleted.restype = ctypes.c_bool

_lib.ez_dbdelete.argtypes = [ctypes.c_uint64]
_lib.ez_dbdelete.restype = ctypes.c_int32

_lib.ez_dbpack.argtypes = [ctypes.c_uint64, ctypes.c_char_p]
_lib.ez_dbpack.restype = ctypes.c_int32

_lib.ez_dbcommit.argtypes = [ctypes.c_uint64]
_lib.ez_dbcommit.restype = ctypes.c_int32

# Group F: Index Management & Maintenance
_lib.ez_db_mount_index.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_uint32]
_lib.ez_db_mount_index.restype = ctypes.c_int32

_lib.ez_dbcreate_index.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_bool]
_lib.ez_dbcreate_index.restype = ctypes.c_int32

_lib.ez_dbpurge_duplicates.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.c_uint64]
_lib.ez_dbpurge_duplicates.restype = ctypes.c_int32

_lib.ez_dbextract_duplicates.argtypes = [ctypes.c_uint64, ctypes.c_uint32]
_lib.ez_dbextract_duplicates.restype = ctypes.c_int32

# Group G: Observation & Debugging
_lib.ez_set_state_observer.argtypes = [OBSERVER_CALLBACK_TYPE]
_lib.ez_set_state_observer.restype = None

_lib.ez_db_debug_dump_workarea.argtypes = [ctypes.c_uint64]
_lib.ez_db_debug_dump_workarea.restype = None

_lib.ez_db_dump_record.argtypes = [ctypes.c_uint64, ctypes.c_void_p]
_lib.ez_db_dump_record.restype = None


# --- [4. High-Level Python Object-Oriented Interface] ---

class Field:
    """High-level Field definition class hiding low-level C struct details."""
    def __init__(self, name: str, field_type: str, length: int, dec: int = 0):
        self.name = name
        self.type = field_type.upper()
        self.length = length
        self.dec = dec

    def _to_c_node(self) -> _EZ_FIELD_NODE:
        node = _EZ_FIELD_NODE()
        node.name = self.name.encode('utf-8')[:51]
        node.type = self.type.encode('ascii')[0]
        node.len = self.length
        node.dec = self.dec
        return node


class MigrateReport:
    """High-level migration and recovery report class."""
    def __init__(self, c_report: _EZ_MIGRATE_REPORT):
        self.status = c_report.status
        self.error_code = c_report.error_code
        self.total_recs = c_report.total_recs
        self.recovered_recs = c_report.recovered_recs
        self.message = c_report.message.decode('utf-8', errors='ignore')

    def __repr__(self):
        return f"<MigrateReport status={self.status} err={self.error_code} total={self.total_recs} msg='{self.message}'>"


class EzDBEngine:
    """
    EzDBEngine High-Level Pythonic Wrapper Class.
    Fully aligned with ez_engine.h APIs, hiding C pointer manipulations completely.
    """

    # --- Group A: Global and Static Creation Methods ---

    @classmethod
    def create(cls, path: str, fields: List[Field]) -> bool:
        """Create a new database file (.ebf)."""
        c_fields = (_EZ_FIELD_NODE * len(fields))()
        for i, f in enumerate(fields):
            c_fields[i] = f._to_c_node()
        return _lib.ez_dbcreate(path.encode('utf-8'), c_fields) == 0

    @classmethod
    def close_all(cls) -> bool:
        """Close all active WorkAreas globally."""
        return _lib.ez_dbclose_all() == 0

    @classmethod
    def set_state_observer(cls, callback: Callable[[int, int, int, int, bytes], None]):
        """Attach global I/O state observer callback."""
        def _c_cb(slot, event, offset, length, buf_ptr):
            raw_bytes = b""
            if buf_ptr and length > 0:
                raw_bytes = ctypes.string_at(buf_ptr, length)
            callback(slot, event, offset, length, raw_bytes)

        # Hold reference to prevent Python Garbage Collection
        cls._observer_ref = OBSERVER_CALLBACK_TYPE(_c_cb)
        _lib.ez_set_state_observer(cls._observer_ref)

    def __init__(self, path: str):
        """Open database and obtain WorkArea Handle."""
        self._c_report = _EZ_MIGRATE_REPORT()
        self._handle = _lib.ez_dbuse(path.encode('utf-8'), ctypes.byref(self._c_report))
        if self._handle == 0:
            report = MigrateReport(self._c_report)
            raise IOError(f"Failed to open database: {path} | {report}")

    @property
    def handle(self) -> int:
        """Return raw WorkArea handle."""
        return self._handle

    @property
    def last_report(self) -> MigrateReport:
        """Retrieve the latest system report."""
        return MigrateReport(self._c_report)

    # --- Group A-2: Management & Schema Evolution ---

    def alter_schema(self, new_path: str, new_fields: List[Field]) -> MigrateReport:
        """Evolve schema definition and migrate data to new structure."""
        c_fields = (_EZ_FIELD_NODE * len(new_fields))()
        for i, f in enumerate(new_fields):
            c_fields[i] = f._to_c_node()
        report = _EZ_MIGRATE_REPORT()
        _lib.ez_dbalter(self._handle, new_path.encode('utf-8'), c_fields, ctypes.byref(report))
        return MigrateReport(report)

    def reconstruct(self, edx_path: str) -> MigrateReport:
        """Disaster recovery: reconstruct database headers and indexes."""
        report = _EZ_MIGRATE_REPORT()
        _lib.ez_db_reconstruct(self._handle, edx_path.encode('utf-8'), ctypes.byref(report))
        return MigrateReport(report)

    def set_vacuum(self, threshold: float, min_deleted: int):
        """Configure auto-vacuum threshold and trigger parameters."""
        _lib.ez_db_set_vacumm(self._handle, ctypes.c_float(threshold), min_deleted)

    # --- Group B: Navigation & State (Clipper Semantics) ---

    def go_top(self) -> bool:
        """Move record pointer to top (first record)."""
        return _lib.ez_dbgotop(self._handle) == 0

    def go_bottom(self) -> bool:
        """Move record pointer to bottom (last record)."""
        return _lib.ez_dbgobottom(self._handle) == 0

    def skip(self, n: int = 1) -> bool:
        """Move record pointer relative by n records."""
        return _lib.ez_dbskip(self._handle, n) == 0

    def go_to(self, recno: int) -> bool:
        """Move record pointer to absolute record number."""
        return _lib.ez_dbgoto(self._handle, recno) == 0

    @property
    def eof(self) -> bool:
        """Check if pointer is at End-Of-File (EOF)."""
        return _lib.ez_db_eof(self._handle)

    @property
    def bof(self) -> bool:
        """Check if pointer is at Beginning-Of-File (BOF)."""
        return _lib.ez_db_bof(self._handle)

    @property
    def found(self) -> bool:
        """Check if the previous seek operation was successful."""
        return _lib.ez_db_found(self._handle)

    @property
    def recno(self) -> int:
        """Get current record position (1-based)."""
        return _lib.ez_db_recno(self._handle)

    @property
    def total_records(self) -> int:
        """Get total number of valid records."""
        return _lib.ez_db_lastrec(self._handle)

    @property
    def record_size(self) -> int:
        """Get physical size of a single record in bytes."""
        return _lib.get_record_size(self._handle)

    # --- Group C: Data Manipulation & Updates ---

    def append(self, csv_data: str, rec_count: int = 1, delimiter: str = ",") -> bool:
        """Atomic append data formatted as CSV string."""
        return _lib.ez_dbappend(
            self._handle,
            csv_data.encode('utf-8'),
            rec_count,
            delimiter.encode('utf-8')
        ) == 0

    def row_replace(self, csv_data: str, delimiter: str = ",") -> bool:
        """Replace current entire record payload."""
        return _lib.ez_dbrowreplace(
            self._handle,
            csv_data.encode('utf-8'),
            delimiter.encode('utf-8')
        ) == 0

    def insert(self, csv_data: str, rec_count: int = 1, delimiter: str = ",") -> bool:
        """Insert data at current position."""
        return _lib.ez_dbinsert(
            self._handle,
            csv_data.encode('utf-8'),
            rec_count,
            delimiter.encode('utf-8')
        ) == 0

    def replace_field(self, fieldname: str, value: Union[str, int, float]) -> bool:
        """Update single field value with field-level isolation."""
        val_buf, ptr = self._encode_val_to_ptr(value)
        return _lib.ez_dbreplace(self._handle, fieldname.encode('utf-8'), ptr) == 0

    def get_record(self, buffer_size: int = 4096, include_deleted: bool = False) -> bytes:
        """Fetch raw byte payload at current position."""
        buf = ctypes.create_string_buffer(buffer_size)
        res = _lib.ez_get_record(self._handle, buf, buffer_size, include_deleted)
        if res == 0:
            # Return raw binary buffer slice
            return buf.raw[:buffer_size]
        return b""    

    def is_deleted(self) -> bool:
        """Check if current record is marked as deleted."""
        return _lib.ez_dbdeleted(self._handle)

    def delete(self) -> bool:
        """Mark current record as logically deleted."""
        return _lib.ez_dbdelete(self._handle) == 0

    def pack(self, temp_path: str = "") -> bool:
        """Physical purge (PACK) deleted records."""
        return _lib.ez_dbpack(self._handle, temp_path.encode('utf-8')) == 0

    def commit(self) -> bool:
        """Physical commit/flush data to storage."""
        return _lib.ez_dbcommit(self._handle) == 0

    # --- Group C-2: High-Level Search APIs (Seek & Locate) ---

    def seek_by_tag(self, tag_name: str, values: List[Union[str, int, float]]) -> bool:
        """High-level seek operation by Tag name."""
        ptr_array, keep_alive = self._build_void_ptr_array(values)
        return _lib.ez_dbseek_by_tag_array(self._handle, tag_name.encode('utf-8'), ptr_array) == 0

    def seek_by_tag_id(self, tag_id: int, values: List[Union[str, int, float]]) -> bool:
        """High-level seek operation by Tag ID."""
        ptr_array, keep_alive = self._build_void_ptr_array(values)
        return _lib.ez_dbseek_by_tag_id_array(self._handle, tag_id, ptr_array) == 0

    def locate(self, fieldname: str, value: Union[str, int, float], partial_match: bool = False) -> bool:
        """Sequential search without index (Locate)."""
        val_buf, ptr = self._encode_val_to_ptr(value)
        return _lib.ez_dblocate(self._handle, fieldname.encode('utf-8'), ptr, partial_match) == 0

    # --- Group F: Index Management ---

    def create_index(self, tag_name: str, fields_str: str, is_unique: bool = False) -> bool:
        """Build an index Tag (EDX)."""
        return _lib.ez_dbcreate_index(
            self._handle,
            tag_name.encode('utf-8'),
            fields_str.encode('utf-8'),
            is_unique
        ) == 0

    def mount_index(self, edx_path: str, slot_id: int) -> bool:
        """Mount external EDX index file."""
        return _lib.ez_db_mount_index(self._handle, edx_path.encode('utf-8'), slot_id) == 0

    def purge_duplicates(self, tag_id: int, keep_row_id: int) -> bool:
        """Purge duplicate records based on Tag ID."""
        return _lib.ez_dbpurge_duplicates(self._handle, tag_id, keep_row_id) == 0

    def extract_duplicates(self, tag_id: int) -> bool:
        """Extract duplicate records based on Tag ID."""
        return _lib.ez_dbextract_duplicates(self._handle, tag_id) == 0

    # --- Group G: Debugging & Inspection ---

    def debug_dump_workarea(self):
        """Dump physical internal state of current WorkArea."""
        _lib.ez_db_debug_dump_workarea(self._handle)

    def dump_record(self, raw_payload: bytes):
        """Decode and dump physical payload structure."""
        _lib.ez_db_dump_record(self._handle, raw_payload)

    # --- Internal Helper Methods (Pointer Abstraction) ---

    def _encode_val_to_ptr(self, v: Union[str, int, float]):
        """Encode Python primitive value to safe C void* buffer."""
        if isinstance(v, str):
            b = v.encode('utf-8')
            return b, ctypes.cast(ctypes.c_char_p(b), ctypes.c_void_p)
        elif isinstance(v, int):
            obj = ctypes.c_int64(v)
            return obj, ctypes.cast(ctypes.pointer(obj), ctypes.c_void_p)
        elif isinstance(v, float):
            obj = ctypes.c_double(v)
            return obj, ctypes.cast(ctypes.pointer(obj), ctypes.c_void_p)
        else:
            raise TypeError(f"Unsupported data type for FFI conversion: {type(v)}")

    def _build_void_ptr_array(self, values: List[Union[str, int, float]]):
        """Convert list of values to void* array preserving memory lifespan."""
        keep_alive = []
        ptrs = []
        for v in values:
            buf, ptr = self._encode_val_to_ptr(v)
            keep_alive.append(buf)
            ptrs.append(ptr)
        arr = (ctypes.c_void_p * len(ptrs))(*ptrs)
        return arr, keep_alive

    # --- Context Manager Support & Destruction ---

    def close(self):
        """Close WorkArea handle safely."""
        if self._handle != 0:
            _lib.ez_dbclose(self._handle)
            self._handle = 0

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc_val, exc_tb):
        self.close()

    def __del__(self):
        self.close()