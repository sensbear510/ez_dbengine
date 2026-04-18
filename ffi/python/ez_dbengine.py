import ctypes
import os
import platform

# --- [1. 物理載入] ---
_current_dir = os.path.dirname(os.path.abspath(__file__))
if platform.system() == "Windows":
    _lib_path = os.path.join(_current_dir, "ez_dbengine.dll")
else:
    _lib_path = os.path.join(_current_dir, "libez_dbengine.so")

try:
    _lib = ctypes.CDLL(_lib_path)
except Exception as e:
    raise RuntimeError(f"❌ 找不到核心庫: {_lib_path}. 錯誤: {e}")

# --- [2. 物理結構體定義 (對齊 ez_def.h)] ---
class EZ_FIELD_MAP(ctypes.Structure):
    _pack_ = 1
    _fields_ = [
        ("name", ctypes.c_char * 16),
        ("type", ctypes.c_char),
        ("len", ctypes.c_uint8),
        ("dec", ctypes.c_uint8),
        ("offset", ctypes.c_uint16),
    ]

class EZ_RESULT_SET(ctypes.Structure):
    _pack_ = 1
    _fields_ = [
        ("data_ptr", ctypes.c_void_p),
        ("actual_count", ctypes.c_uint32),
        ("total_bytes", ctypes.c_uint32),
        ("reserved", ctypes.c_uint32),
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

# --- [3. 函式簽名定義 (Argument & Return Types)] ---
def _setup_api():
    # A. 創世與管理
    _lib.ez_dbcreate.argtypes = [ctypes.c_char_p, ctypes.POINTER(EZ_FIELD_MAP)]
    _lib.ez_dbcreate.restype = ctypes.c_int32
    
    _lib.ez_dbuse.argtypes = [ctypes.c_char_p, ctypes.POINTER(EZ_MIGRATE_REPORT)]
    _lib.ez_dbuse.restype = ctypes.c_uint64
    
    _lib.ez_dbclose.argtypes = [ctypes.c_uint64]
    _lib.ez_dbclose.restype = ctypes.c_int32
    
    _lib.ez_dbclose_all.restype = ctypes.c_int32
    
    _lib.ez_dbselect.argtypes = [ctypes.c_uint64]
    _lib.ez_dbselect.restype = ctypes.c_int32

    # B. 導航
    _lib.ez_dbgotop.argtypes = [ctypes.c_uint64]
    _lib.ez_dbgobottom.argtypes = [ctypes.c_uint64]
    _lib.ez_dbskip.argtypes = [ctypes.c_uint64, ctypes.c_int32]
    _lib.ez_dbgoto.argtypes = [ctypes.c_uint64, ctypes.c_uint64]
    
    _lib.ez_db_eof.restype = ctypes.c_bool
    _lib.ez_db_bof.restype = ctypes.c_bool
    _lib.ez_db_found.restype = ctypes.c_bool
    _lib.ez_db_recno.restype = ctypes.c_int64
    _lib.ez_db_lastrec.restype = ctypes.c_int64

    # C. 資料操作
    _lib.ez_dbseek_by_tag_id_array.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.POINTER(ctypes.c_void_p)]
    _lib.ez_dbseek_by_tag_id_array.restype = ctypes.c_int32
    
    _lib.ez_dbappend.argtypes = [ctypes.c_uint64, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_char_p]
    _lib.ez_dbappend.restype = ctypes.c_int32

    _lib.ez_dbrowreplace.argtypes = [ctypes.c_uint64, ctypes.c_void_p, ctypes.c_char_p]
    _lib.ez_dbrowreplace.restype = ctypes.c_int32

    _lib.ez_get_record.argtypes = [ctypes.c_uint64, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_bool]
    _lib.ez_get_record.restype = ctypes.c_int32

    _lib.ez_dbdelete.argtypes = [ctypes.c_uint64]
    _lib.ez_dbcommit.argtypes = [ctypes.c_uint64]

    # D. 索引與維護
    _lib.ez_dbcreate_index.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_char_p]
    _lib.ez_dbreindex.argtypes = [ctypes.c_uint64]
    _lib.ez_dbpack.argtypes = [ctypes.c_uint64, ctypes.c_char_p]

    # E. 批次提貨 (dba.c)
    _lib.ez_dbget_batch_alloc.argtypes = [ctypes.c_uint64, ctypes.POINTER(EZ_RESULT_SET), ctypes.c_void_p]
    _lib.ez_dbget_batch_alloc.restype = ctypes.c_int32
    _lib.ez_free_result.argtypes = [ctypes.POINTER(EZ_RESULT_SET)]

_setup_api()

# --- [4. 面向對象封裝 (Pythonic Class)] ---
class EzDBEngine:
    @staticmethod
    def create(path: str, fields: list):
        """建立資料庫"""
        f_array = (EZ_FIELD_MAP * len(fields))()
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
            raise ValueError(f"❌ 無法開啟資料庫: {path}")

    # 導航控制
    def go_top(self): _lib.ez_dbgotop(self.h)
    def go_bottom(self): _lib.ez_dbgobottom(self.h)
    def skip(self, n=1): _lib.ez_dbskip(self.h, n)
    def goto(self, recno): _lib.ez_dbgoto(self.h, recno)
    
    @property
    def recno(self): return _lib.ez_db_recno(self.h)
    @property
    def eof(self): return _lib.ez_db_eof(self.h)
    @property
    def found(self): return _lib.ez_db_found(self.h)

    # 搜尋 (陣列版)
    def seek(self, tag_id: int, vals: list):
        c_vals = []
        for v in vals:
            if isinstance(v, str):
                c_vals.append(ctypes.cast(ctypes.c_char_p(v.encode('utf-8')), ctypes.c_void_p))
            elif isinstance(v, (int, float)):
                c_vals.append(ctypes.cast(ctypes.pointer(ctypes.c_double(float(v))), ctypes.c_void_p))
        
        ptr_arr = (ctypes.c_void_p * len(c_vals))(*c_vals)
        return _lib.ez_dbseek_by_tag_id_array(self.h, tag_id, ptr_arr) == 0

    # 資料寫入
    def append(self, data_str: str, delimiter="|"):
        """原子新增紀錄"""
        return _lib.ez_dbappend(self.h, data_str.encode('utf-8'), 1, delimiter.encode('utf-8'))

    def commit(self):
        """強制落盤"""
        return _lib.ez_dbcommit(self.h)

    def close(self):
        """安全關閉 (引用計數)"""
        if self.h != 0:
            _lib.ez_dbclose(self.h)
            self.h = 0

    def __del__(self):
        self.close()

# --- [5. 輔助工具] ---
def close_all():
    """強制清空所有工作區"""
    return _lib.ez_dbclose_all()