import ctypes
import os
import platform

# --- [1. Physical Library Loading] ---
_current_dir = os.path.dirname(os.path.abspath(__file__))
_lib_name = "ez_dbengine.dll" if platform.system() == "Windows" else "libez_dbengine.so"
_lib_path = os.path.join(_current_dir, _lib_name)

try:
    _lib = ctypes.CDLL(_lib_path)
except Exception as e:
    raise RuntimeError(f"Physical library not found: {_lib_path}. Error: {e}")

# --- [2. Structure Definitions (Aligned with ez_def.h)] ---
class EZ_FIELD_NODE(ctypes.Structure):
    _pack_ = 1
    _fields_ = [
        ("name", ctypes.c_char * 16),
        ("type", ctypes.c_char),
        ("len", ctypes.c_uint8),
        ("dec", ctypes.c_uint8),
        ("offset", ctypes.c_uint16),
    ]

class EZ_MIGRATE_REPORT(ctypes.Structure):
    _pack_ = 1
    _fields_ = [
        ("status", ctypes.c_uint32),
        ("error_code", ctypes.c_uint32),
        ("total_recs", ctypes.c_uint64),
        ("recovered_recs", ctypes.c_uint64),
        ("message", ctypes.c_char * 128),
    ]

# --- [4. Object-Oriented Interface (Pythonic Class)] ---
class EzDBEngine:
    """ 
    High-level Python wrapper for EBF 2.0 Engine.
    Implements reference counting and automatic handle management.
    """
    @staticmethod
    def create(path: str, fields: list):
        """ Creates a new database with specified field definitions. """
        f_array = (EZ_FIELD_NODE * len(fields))()
        for i, f in enumerate(fields):
            f_array[i].name = f['name'].encode('utf-8')
            f_array[i].type = f['type'].encode('ascii')
            f_array[i].len = f['len']
            f_array[i].dec = f.get('dec', 0)
        return _lib.ez_dbcreate(path.encode('utf-8'), f_array)

    def __init__(self, path: str):
        self.report = EZ_MIGRATE_REPORT()
        self.h = _lib.ez_dbuse(path.encode('utf-8'), ctypes.byref(self.report))
        if self.h == 0:
            raise ValueError(f"Failed to open database: {path}")

    def seek(self, tag_id: int, vals: list):
        """ Atomic array-based search. Auto-calibrates index order. """
        c_vals = []
        for v in vals:
            if isinstance(v, str):
                c_vals.append(ctypes.cast(ctypes.c_char_p(v.encode('utf-8')), ctypes.c_void_p))
            elif isinstance(v, (int, float)):
                c_vals.append(ctypes.cast(ctypes.pointer(ctypes.c_double(float(v))), ctypes.c_void_p))
        
        ptr_arr = (ctypes.c_void_p * len(c_vals))(*c_vals)
        return _lib.ez_dbseek_by_tag_id_array(self.h, tag_id, ptr_arr) == 0

    def append(self, data_str: str, delimiter="|"):
        """ Atomic record append. Bypasses buffering for direct physical write. """
        return _lib.ez_dbappend(self.h, data_str.encode('utf-8'), 1, delimiter.encode('utf-8'))

    def close(self):
        """ Safely decrements reference count and closes file handles. """
        if self.h != 0:
            _lib.ez_dbclose(self.h)
            self.h = 0

    def __del__(self):
        self.close()