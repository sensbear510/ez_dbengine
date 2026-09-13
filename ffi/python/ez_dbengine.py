import ctypes
import os
import platform
from typing import List, Dict, Union, Optional, Callable, Any, Tuple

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


# --- [2. Low-Level C Structure Definitions (Aligned with ez_def.h & ez_relation_mgr.h)] ---
class _EZ_FIELD_NODE(ctypes.Structure):
    """64-Byte Physical FDT Field Node"""
    _pack_ = 1
    _fields_ = [
        ("name", ctypes.c_char * 52),     # 52 Bytes UTF-8 欄位名稱
        ("type", ctypes.c_uint8),         # 1 Byte Data Type ('C', 'N' 等 ASCII/UTF-8 Byte 碼)
        ("len", ctypes.c_uint32),         # 4 Bytes Physical Length
        ("dec", ctypes.c_uint8),          # 1 Byte Decimal Places
        ("storage", ctypes.c_uint8),      # 1 Byte Storage Type (0: Inline)
        ("offset", ctypes.c_uint32),      # 4 Bytes Start Offset
        ("zbf_sequence", ctypes.c_uint8)  # 1 Byte Sequence Padding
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


class _EZ_RL_NODE_DESC(ctypes.Structure):
    """Relation Projection Node Descriptor"""
    _pack_ = 1
    _fields_ = [
        ("ebf_index", ctypes.c_uint16),
        ("field_name", ctypes.c_char * 52),
        ("alias_name", ctypes.c_char * 52),
    ]


class _EZ_RL_LINK_DESC(ctypes.Structure):
    """Relation Foreign Key Link Descriptor"""
    _pack_ = 1
    _fields_ = [
        ("parent_ebf_index", ctypes.c_uint16),
        ("child_ebf_index", ctypes.c_uint16),
        ("fk_field_count", ctypes.c_uint8),
        ("parent_fk_offsets", ctypes.c_uint16 * 8),
        ("parent_fk_lens", ctypes.c_uint16 * 8),
        ("child_tag_name", ctypes.c_char * 48),
    ]


class _EZ_RL_VIEW_DESC(ctypes.Structure):
    """Relation View Definition Descriptor"""
    _pack_ = 1
    _fields_ = [
        ("relation_name", ctypes.c_char_p),
        ("join_mode", ctypes.c_uint32),
        ("h_ebf_array", ctypes.POINTER(ctypes.c_uint64)),
        ("ebf_count", ctypes.c_uint16),
        ("nodes", ctypes.POINTER(_EZ_RL_NODE_DESC)),
        ("node_count", ctypes.c_uint16),
        ("links", ctypes.POINTER(_EZ_RL_LINK_DESC)),
        ("link_count", ctypes.c_uint16),
    ]


class _EZ_ERL_FILE_HEADER(ctypes.Structure):
    """.ERL View Binary File Header Layout"""
    _pack_ = 1
    _fields_ = [
        ("magic", ctypes.c_uint32),
        ("version", ctypes.c_uint16),
        ("join_mode", ctypes.c_uint16),
        ("node_count", ctypes.c_uint16),
        ("link_count", ctypes.c_uint16),
        ("relation_name", ctypes.c_char * 64),
    ]


# Observer callback signature definition
OBSERVER_CALLBACK_TYPE = ctypes.CFUNCTYPE(
    None, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint64, ctypes.c_uint32, ctypes.c_void_p
)


# --- [3. C API Function Signatures (1:1 Binding with ez_engine.h & ez_relation_mgr.h)] ---

# Group A: Creation & Schema Evolution
_lib.ez_db_create.argtypes = [ctypes.c_char_p, ctypes.POINTER(_EZ_FIELD_NODE)]
_lib.ez_db_create.restype = ctypes.c_int32

_lib.ez_db_alter.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.POINTER(_EZ_FIELD_NODE), ctypes.POINTER(_EZ_MIGRATE_REPORT)]
_lib.ez_db_alter.restype = ctypes.c_int32

_lib.ez_db_reconstruct.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.POINTER(_EZ_MIGRATE_REPORT)]
_lib.ez_db_reconstruct.restype = ctypes.c_int32

_lib.ez_db_use.argtypes = [ctypes.c_char_p, ctypes.POINTER(_EZ_MIGRATE_REPORT)]
_lib.ez_db_use.restype = ctypes.c_uint64

_lib.ez_db_open.argtypes = [ctypes.c_char_p, ctypes.POINTER(_EZ_MIGRATE_REPORT)]
_lib.ez_db_open.restype = ctypes.c_uint64

_lib.ez_db_close.argtypes = [ctypes.c_uint64]
_lib.ez_db_close.restype = ctypes.c_int32

_lib.ez_db_close_all.argtypes = []
_lib.ez_db_close_all.restype = ctypes.c_int32

_lib.ez_db_set_vacuum.argtypes = [ctypes.c_uint64, ctypes.c_float, ctypes.c_uint32]
_lib.ez_db_set_vacuum.restype = None

# Group B: Navigation & State (Clipper Semantics)
_lib.ez_db_gotop.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.c_char_p]
_lib.ez_db_gotop.restype = ctypes.c_int32

_lib.ez_db_gobottom.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.c_char_p]
_lib.ez_db_gobottom.restype = ctypes.c_int32

_lib.ez_db_skip.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.c_char_p, ctypes.c_int32]
_lib.ez_db_skip.restype = ctypes.c_int32

_lib.ez_db_is_eof.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.c_char_p]
_lib.ez_db_is_eof.restype = ctypes.c_bool

_lib.ez_db_is_bof.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.c_char_p]
_lib.ez_db_is_bof.restype = ctypes.c_bool

_lib.ez_db_is_found.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.c_char_p]
_lib.ez_db_is_found.restype = ctypes.c_bool

_lib.ez_db_recno.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.c_char_p]
_lib.ez_db_recno.restype = ctypes.c_int64

_lib.ez_db_lastrec.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.c_char_p]
_lib.ez_db_lastrec.restype = ctypes.c_int64

_lib.ez_db_goto.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.c_char_p, ctypes.c_uint64]
_lib.ez_db_goto.restype = ctypes.c_int32

_lib.ez_db_recsize.argtypes = [ctypes.c_uint64]
_lib.ez_db_recsize.restype = ctypes.c_uint32

_lib.ez_db_record_count.argtypes = [ctypes.c_uint64]
_lib.ez_db_record_count.restype = ctypes.c_uint64

# Group C: Data Manipulation & Search
_lib.ez_db_seek_by_tag_array.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p)]
_lib.ez_db_seek_by_tag_array.restype = ctypes.c_int32

_lib.ez_db_seek_by_tag_id_array.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.POINTER(ctypes.c_void_p)]
_lib.ez_db_seek_by_tag_id_array.restype = ctypes.c_int32

_lib.ez_db_locate.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_void_p, ctypes.c_bool]
_lib.ez_db_locate.restype = ctypes.c_int32

_lib.ez_db_append.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_char_p]
_lib.ez_db_append.restype = ctypes.c_int32

_lib.ez_db_row_replace.argtypes = [ctypes.c_uint64, ctypes.c_uint64, ctypes.c_char_p, ctypes.c_char_p]
_lib.ez_db_row_replace.restype = ctypes.c_int32

_lib.ez_db_insert.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_char_p]
_lib.ez_db_insert.restype = ctypes.c_int32

_lib.ez_db_replace.argtypes = [ctypes.c_uint64, ctypes.c_uint64, ctypes.c_char_p, ctypes.c_void_p]
_lib.ez_db_replace.restype = ctypes.c_int32

_lib.ez_db_get_record.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_bool]
_lib.ez_db_get_record.restype = ctypes.c_int32

_lib.ez_db_is_deleted.argtypes = [ctypes.c_uint64, ctypes.c_uint64]
_lib.ez_db_is_deleted.restype = ctypes.c_bool

_lib.ez_db_delete.argtypes = [ctypes.c_uint64, ctypes.c_uint64]
_lib.ez_db_delete.restype = ctypes.c_int32

_lib.ez_db_recall.argtypes = [ctypes.c_uint64, ctypes.c_uint64]
_lib.ez_db_recall.restype = ctypes.c_int32

_lib.ez_db_pack.argtypes = [ctypes.c_uint64, ctypes.c_char_p]
_lib.ez_db_pack.restype = ctypes.c_int32

_lib.ez_db_zap.argtypes = [ctypes.c_uint64]
_lib.ez_db_zap.restype = ctypes.c_int32

_lib.ez_db_commit.argtypes = [ctypes.c_uint64]
_lib.ez_db_commit.restype = ctypes.c_int32

# Group E & F: Schema Reflection & Batch Reading
_lib.ez_db_get_field_names.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_char_p]
_lib.ez_db_get_field_names.restype = ctypes.c_int32

_lib.ez_db_get_fdt.argtypes = [ctypes.c_uint64]
_lib.ez_db_get_fdt.restype = ctypes.POINTER(_EZ_FIELD_NODE)

_lib.ez_db_get_delete_count.argtypes = [ctypes.c_uint64]
_lib.ez_db_get_delete_count.restype = ctypes.c_uint64

_lib.ez_db_get_record_vector.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.c_char_p, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint32), ctypes.c_uint32, ctypes.c_bool, ctypes.c_bool]
_lib.ez_db_get_record_vector.restype = ctypes.c_int32

_lib._platform_write_raw.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_uint32]
_lib._platform_write_raw.restype = ctypes.c_int32

# Group F-2: Index Management & Maintenance
_lib.ez_db_mount_index.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_uint32]
_lib.ez_db_mount_index.restype = ctypes.c_int32

_lib.ez_db_create_index.argtypes = [ctypes.c_uint64, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_bool]
_lib.ez_db_create_index.restype = ctypes.c_int32

_lib.ez_db_purge_duplicates.argtypes = [ctypes.c_uint64, ctypes.c_uint32, ctypes.c_uint64]
_lib.ez_db_purge_duplicates.restype = ctypes.c_int32

_lib.ez_db_extract_duplicates.argtypes = [ctypes.c_uint64, ctypes.c_uint32]
_lib.ez_db_extract_duplicates.restype = ctypes.c_int32

# Group G: Observation & Debugging
_lib.ez_set_state_observer.argtypes = [OBSERVER_CALLBACK_TYPE]
_lib.ez_set_state_observer.restype = None

_lib.ez_db_dump_workarea.argtypes = [ctypes.c_uint64]
_lib.ez_db_dump_workarea.restype = None

_lib.ez_db_dump_record.argtypes = [ctypes.c_uint64, ctypes.c_void_p]
_lib.ez_db_dump_record.restype = None

# Relation Studio Subsystem APIs (ez_relation_mgr.h)
_lib.ez_rl_mgr_init.argtypes = []
_lib.ez_rl_mgr_init.restype = ctypes.c_int32

_lib.ez_rl_mgr_cleanup.argtypes = []
_lib.ez_rl_mgr_cleanup.restype = ctypes.c_int32

_lib.ez_rl_build_view.argtypes = [ctypes.POINTER(_EZ_RL_VIEW_DESC)]
_lib.ez_rl_build_view.restype = ctypes.c_uint64

_lib.ez_rl_destroy_view.argtypes = [ctypes.c_uint64]
_lib.ez_rl_destroy_view.restype = ctypes.c_int32

_lib.ez_rl_register.argtypes = [ctypes.c_void_p]
_lib.ez_rl_register.restype = ctypes.c_uint64

_lib._ez_get_relation_table.argtypes = [ctypes.c_uint64]
_lib._ez_get_relation_table.restype = ctypes.c_void_p

_lib.ez_rl_get_record_vector.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32)]
_lib.ez_rl_get_record_vector.restype = ctypes.c_int32

_lib.ez_rl_save_view_file.argtypes = [ctypes.POINTER(_EZ_RL_VIEW_DESC), ctypes.c_char_p]
_lib.ez_rl_save_view_file.restype = ctypes.c_int32

_lib.ez_rl_load_view_file.argtypes = [ctypes.c_char_p, ctypes.POINTER(ctypes.c_uint64), ctypes.c_uint16]
_lib.ez_rl_load_view_file.restype = ctypes.c_uint64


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
        # 🎯 全面採用 UTF-8 編碼轉成位元組
        node.name = self.name.encode('utf-8')[:51]
        node.type = self.type.encode('utf-8')[0]
        node.len = self.length
        node.dec = self.dec
        node.storage = 0
        node.offset = 0
        node.zbf_sequence = 0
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


class RlNode:
    """High-level Relation Field Node Projection."""
    def __init__(self, ebf_index: int, field_name: str, alias_name: str = ""):
        self.ebf_index = ebf_index
        self.field_name = field_name
        self.alias_name = alias_name if alias_name else field_name

    def _to_c_node(self) -> _EZ_RL_NODE_DESC:
        node = _EZ_RL_NODE_DESC()
        node.ebf_index = self.ebf_index
        node.field_name = self.field_name.encode('utf-8')[:51]
        node.alias_name = self.alias_name.encode('utf-8')[:51]
        return node


class RlLink:
    """High-level Relation Link Descriptor (Key Geometry)."""
    def __init__(
        self,
        parent_ebf_index: int,
        child_ebf_index: int,
        parent_fk_offsets: List[int],
        parent_fk_lens: List[int],
        child_tag_name: str
    ):
        self.parent_ebf_index = parent_ebf_index
        self.child_ebf_index = child_ebf_index
        self.parent_fk_offsets = parent_fk_offsets
        self.parent_fk_lens = parent_fk_lens
        self.child_tag_name = child_tag_name

    def _to_c_link(self) -> _EZ_RL_LINK_DESC:
        link = _EZ_RL_LINK_DESC()
        link.parent_ebf_index = self.parent_ebf_index
        link.child_ebf_index = self.child_ebf_index
        link.fk_field_count = len(self.parent_fk_offsets)
        for i in range(min(len(self.parent_fk_offsets), 8)):
            link.parent_fk_offsets[i] = self.parent_fk_offsets[i]
            link.parent_fk_lens[i] = self.parent_fk_lens[i]
        link.child_tag_name = self.child_tag_name.encode('utf-8')[:47]
        return link


class RlViewDesc:
    """High-level Relation View Descriptor."""
    def __init__(
        self,
        relation_name: str,
        join_mode: int,
        ebf_handles: List[int],
        nodes: List[RlNode],
        links: List[RlLink]
    ):
        self.relation_name = relation_name
        self.join_mode = join_mode  # 0: EZ_RL_JOIN_LEFT, 1: EZ_RL_JOIN_INNER
        self.ebf_handles = ebf_handles
        self.nodes = nodes
        self.links = links

    def _to_c_desc(self) -> Tuple[_EZ_RL_VIEW_DESC, Dict[str, Any]]:
        keep_alive = {}
        c_desc = _EZ_RL_VIEW_DESC()

        # Relation Name
        b_name = self.relation_name.encode('utf-8')
        keep_alive['name'] = b_name
        c_desc.relation_name = ctypes.c_char_p(b_name)
        c_desc.join_mode = self.join_mode

        # EBF Handles
        ebf_arr_type = ctypes.c_uint64 * len(self.ebf_handles)
        c_ebf_array = ebf_arr_type(*self.ebf_handles)
        keep_alive['ebf_array'] = c_ebf_array
        c_desc.h_ebf_array = c_ebf_array
        c_desc.ebf_count = len(self.ebf_handles)

        # Nodes
        node_arr_type = _EZ_RL_NODE_DESC * len(self.nodes)
        c_nodes = node_arr_type()
        for i, n in enumerate(self.nodes):
            c_nodes[i] = n._to_c_node()
        keep_alive['nodes'] = c_nodes
        c_desc.nodes = c_nodes
        c_desc.node_count = len(self.nodes)

        # Links
        link_arr_type = _EZ_RL_LINK_DESC * len(self.links)
        c_links = link_arr_type()
        for i, l in enumerate(self.links):
            c_links[i] = l._to_c_link()
        keep_alive['links'] = c_links
        c_desc.links = c_links
        c_desc.link_count = len(self.links)

        return c_desc, keep_alive


class EzDBEngine:
    """
    EzDBEngine High-Level Pythonic Wrapper Class.
    Fully aligned with ez_engine.h & ez_relation_mgr.h APIs, hiding C pointer manipulations completely.
    """

    # --- Group A: Global and Static Creation Methods ---

    @classmethod
    def create(cls, path: str, fields: List[Field]) -> bool:
        """Create a new database file (.ebf)."""
        # 🎯 陣列長度 +1，最後一個 Node 會自動預設為全 0 (Terminal Node)
        c_fields = (_EZ_FIELD_NODE * (len(fields) + 1))()
        for i, f in enumerate(fields):
            c_fields[i] = f._to_c_node()
        return _lib.ez_db_create(path.encode('utf-8'), c_fields) == 0
    
    @classmethod
    def close_all(cls) -> bool:
        """Close all active WorkAreas globally."""
        return _lib.ez_db_close_all() >= 0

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

    # --- Relation Manager Subsystem Static APIs ---

    @classmethod
    def rl_mgr_init(cls) -> bool:
        """Initialize global Relation Manager subsystem."""
        return _lib.ez_rl_mgr_init() == 0

    @classmethod
    def rl_mgr_cleanup(cls) -> bool:
        """Cleanup global Relation Manager subsystem."""
        return _lib.ez_rl_mgr_cleanup() == 0

    @classmethod
    def build_view(cls, desc: RlViewDesc) -> int:
        """One-shot declarative Relation View builder."""
        c_desc, keep_alive = desc._to_c_desc()
        return _lib.ez_rl_build_view(ctypes.byref(c_desc))

    @classmethod
    def destroy_view(cls, h_rel: int) -> bool:
        """Destroy relation view handle."""
        return _lib.ez_rl_destroy_view(h_rel) == 0

    @classmethod
    def save_view_file(cls, desc: RlViewDesc, erl_path: str) -> bool:
        """Export view layout definition struct to an .ERL binary file."""
        c_desc, keep_alive = desc._to_c_desc()
        return _lib.ez_rl_save_view_file(ctypes.byref(c_desc), erl_path.encode('utf-8')) == 0

    @classmethod
    def load_view_file(cls, erl_path: str, ebf_handles: List[int]) -> int:
        """Import .ERL file and spawn active relation handle dynamically."""
        arr_type = ctypes.c_uint64 * len(ebf_handles)
        c_ebf_array = arr_type(*ebf_handles)
        return _lib.ez_rl_load_view_file(erl_path.encode('utf-8'), c_ebf_array, len(ebf_handles))

    # --- Constructor & Destructor ---

    def __init__(self, path: str):
        """Open database and obtain WorkArea Handle."""
        self._c_report = _EZ_MIGRATE_REPORT()
        self._handle = _lib.ez_db_open(path.encode('utf-8'), ctypes.byref(self._c_report))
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
        # 🎯 同樣 +1 補上 Terminal Node
        c_fields = (_EZ_FIELD_NODE * (len(new_fields) + 1))()
        for i, f in enumerate(new_fields):
            c_fields[i] = f._to_c_node()
        report = _EZ_MIGRATE_REPORT()
        _lib.ez_db_alter(self._handle, new_path.encode('utf-8'), c_fields, ctypes.byref(report))
        return MigrateReport(report)

    def reconstruct(self, edx_path: str) -> MigrateReport:
        """Disaster recovery: reconstruct database headers and indexes."""
        report = _EZ_MIGRATE_REPORT()
        _lib.ez_db_reconstruct(self._handle, edx_path.encode('utf-8'), ctypes.byref(report))
        return MigrateReport(report)

    def set_vacuum(self, threshold: float, min_deleted: int):
        """Configure auto-vacuum threshold and trigger parameters."""
        _lib.ez_db_set_vacuum(self._handle, ctypes.c_float(threshold), min_deleted)

    # --- Group B: Navigation, State & Metrics (Clipper Semantics) ---

    def go_top(self, tag_id: int = 0, tag_name: str = "") -> bool:
        """Move record pointer to top (first record)."""
        b_tag = tag_name.encode('utf-8') if tag_name else None
        return _lib.ez_db_gotop(self._handle, tag_id, b_tag) == 0

    def go_bottom(self, tag_id: int = 0, tag_name: str = "") -> bool:
        """Move record pointer to bottom (last record)."""
        b_tag = tag_name.encode('utf-8') if tag_name else None
        return _lib.ez_db_gobottom(self._handle, tag_id, b_tag) == 0

    def skip(self, n: int = 1, tag_id: int = 0, tag_name: str = "") -> bool:
        """Move record pointer relative by n records."""
        b_tag = tag_name.encode('utf-8') if tag_name else None
        return _lib.ez_db_skip(self._handle, tag_id, b_tag, n) == 0

    def go_to(self, recno: int, tag_id: int = 0, tag_name: str = "") -> bool:
        """Move record pointer to absolute record number."""
        b_tag = tag_name.encode('utf-8') if tag_name else None
        return _lib.ez_db_goto(self._handle, tag_id, b_tag, recno) == 0

    def is_eof(self, tag_id: int = 0, tag_name: str = "") -> bool:
        """Check if pointer is at End-Of-File (EOF)."""
        b_tag = tag_name.encode('utf-8') if tag_name else None
        return _lib.ez_db_is_eof(self._handle, tag_id, b_tag)

    def is_bof(self, tag_id: int = 0, tag_name: str = "") -> bool:
        """Check if pointer is at Beginning-Of-File (BOF)."""
        b_tag = tag_name.encode('utf-8') if tag_name else None
        return _lib.ez_db_is_bof(self._handle, tag_id, b_tag)

    def is_found(self, tag_id: int = 0, tag_name: str = "") -> bool:
        """Check if the previous seek operation was successful."""
        b_tag = tag_name.encode('utf-8') if tag_name else None
        return _lib.ez_db_is_found(self._handle, tag_id, b_tag)

    def get_recno(self, tag_id: int = 0, tag_name: str = "") -> int:
        """Get current record position (1-based)."""
        b_tag = tag_name.encode('utf-8') if tag_name else None
        return _lib.ez_db_recno(self._handle, tag_id, b_tag)

    def get_lastrec(self, tag_id: int = 0, tag_name: str = "") -> int:
        """Get total number of valid records for track."""
        b_tag = tag_name.encode('utf-8') if tag_name else None
        return _lib.ez_db_lastrec(self._handle, tag_id, b_tag)

    @property
    def eof(self) -> bool:
        return self.is_eof()

    @property
    def bof(self) -> bool:
        return self.is_bof()

    @property
    def found(self) -> bool:
        return self.is_found()

    @property
    def recno(self) -> int:
        return self.get_recno()

    @property
    def total_records(self) -> int:
        return self.get_lastrec()

    @property
    def record_count(self) -> int:
        """Get total record count."""
        return _lib.ez_db_record_count(self._handle)

    @property
    def current_rec(self) -> int:
        """Get current record number."""
        return self.get_recno()

    @property
    def record_size(self) -> int:
        """Get physical size of a single record in bytes."""
        return _lib.ez_db_recsize(self._handle)

    @property
    def db_recsiz(self) -> int:
        """Get record size via ez_db_recsize."""
        return self.record_size

    @property
    def delete_count(self) -> int:
        """Get count of soft-deleted records."""
        return _lib.ez_db_get_delete_count(self._handle)

    def get_fdt(self) -> List[Field]:
        """Reflect and fetch FDT Schema field array (Field[]) directly from internal C WorkArea."""
        fdt_ptr = _lib.ez_db_get_fdt(self._handle)
        if not fdt_ptr:
            return []

        fields = []
        i = 0
        while True:
            node = fdt_ptr[i]
            raw_name = node.name.split(b'\x00')[0].decode('utf-8', errors='ignore')
            if not raw_name:
                break

            field_type = chr(node.type) if isinstance(node.type, int) else node.type.decode('ascii')
            fields.append(Field(raw_name, field_type, node.len, node.dec))
            i += 1
            if i >= 94:  # EZ_MAX_FDT_NODES safeguard
                break

        return fields

    def get_field_names(self, delimiter: str = ",") -> str:
        """Formats FDT field names into a delimited string."""
        buf = ctypes.create_string_buffer(2048)
        res = _lib.ez_db_get_field_names(self._handle, buf, 2048, delimiter.encode('utf-8'))
        if res == 0:
            return buf.value.decode('utf-8', errors='ignore')
        return ""

    def get_record_vector(
        self,
        count: int,
        struct_size: int,
        tag_id: int = 0,
        tag_name: str = "",
        strip_str: bool = True,
        include_deleted: bool = False
    ) -> List[bytes]:
        """High-speed vectorized batch record payload extraction."""
        buf = (ctypes.c_char * (count * struct_size))()
        p_count = ctypes.c_uint32(count)
        b_tag = tag_name.encode('utf-8') if tag_name else None

        res = _lib.ez_db_get_record_vector(
            self._handle,
            tag_id,
            b_tag,
            buf,
            ctypes.byref(p_count),
            struct_size,
            strip_str,
            include_deleted
        )

        if res != 0 or p_count.value == 0:
            return []

        actual_count = p_count.value
        raw_bytes = buf.raw[:actual_count * struct_size]
        return [raw_bytes[i * struct_size : (i + 1) * struct_size] for i in range(actual_count)]

    # --- Group C: Data Manipulation & Updates ---

    def append(self, csv_data: str, rec_count: int = 1, delimiter: str = ",") -> bool:
        """Atomic append data formatted as CSV string."""
        return _lib.ez_db_append(
            self._handle,
            csv_data.encode('utf-8'),
            rec_count,
            delimiter.encode('utf-8')
        ) == 0

    def row_replace(self, csv_data: str, row_id: int = 0, delimiter: str = ",") -> bool:
        """Replace entire record payload by row_id (default to current recno)."""
        target_row = self.get_recno() if row_id == 0 else row_id
        return _lib.ez_db_row_replace(
            self._handle,
            target_row,
            csv_data.encode('utf-8'),
            delimiter.encode('utf-8')
        ) == 0

    def insert(self, csv_data: str, rec_count: int = 1, delimiter: str = ",") -> bool:
        """Insert data at current position."""
        return _lib.ez_db_insert(
            self._handle,
            csv_data.encode('utf-8'),
            rec_count,
            delimiter.encode('utf-8')
        ) == 0

    def replace_field(self, fieldname: str, value: Union[str, int, float], row_id: int = 0) -> bool:
        """Update single field value with field-level isolation by row_id (default to current recno)."""
        target_row = self.get_recno() if row_id == 0 else row_id
        val_buf, ptr = self._encode_val_to_ptr(value)
        return _lib.ez_db_replace(self._handle, target_row, fieldname.encode('utf-8'), ptr) == 0

    def get_record(self, buffer_size: int = 4096, include_deleted: bool = False, tag_id: int = 0, tag_name: str = "") -> bytes:
        """Fetch raw byte payload at current position."""
        buf = ctypes.create_string_buffer(buffer_size)
        b_tag = tag_name.encode('utf-8') if tag_name else None
        res = _lib.ez_db_get_record(self._handle, tag_id, b_tag, buf, buffer_size, include_deleted)
        if res == 0:
            return buf.raw[:buffer_size]
        return b""

    def is_deleted(self, row_id: int = 0) -> bool:
        """Check if record is marked as deleted by row_id (default to current recno)."""
        target_row = self.get_recno() if row_id == 0 else row_id
        return _lib.ez_db_is_deleted(self._handle, target_row)

    def delete(self, row_id: int = 0) -> bool:
        """Mark record as logically deleted by row_id (default to current recno)."""
        target_row = self.get_recno() if row_id == 0 else row_id
        return _lib.ez_db_delete(self._handle, target_row) == 0

    def recall(self, row_id: int = 0) -> bool:
        """Restore soft-deleted record by row_id (default to current recno)."""
        target_row = self.get_recno() if row_id == 0 else row_id
        return _lib.ez_db_recall(self._handle, target_row) == 0

    def pack(self, temp_path: str = "") -> bool:
        """Physical purge (PACK) deleted records."""
        b_path = temp_path.encode('utf-8') if temp_path else None
        return _lib.ez_db_pack(self._handle, b_path) == 0

    def zap(self) -> bool:
        """Physical truncation of database payload (ZAP)."""
        return _lib.ez_db_zap(self._handle) == 0

    def commit(self) -> bool:
        """Physical commit/flush data to storage."""
        return _lib.ez_db_commit(self._handle) == 0

    # --- Group C-2: High-Level Search APIs (Seek & Locate) ---

    def seek_by_tag(self, tag_name: str, values: List[Union[str, int, float]]) -> bool:
        """High-level seek operation by Tag name."""
        ptr_array, keep_alive = self._build_void_ptr_array(values)
        res = _lib.ez_db_seek_by_tag_array(self._handle, tag_name.encode('utf-8'), ptr_array)
        _ = keep_alive  # 確保生命週期守衛
        return res == 0        

    def seek_by_tag_id(self, tag_id: int, values: List[Union[str, int, float]]) -> bool:
        """High-level seek operation by Tag ID."""
        ptr_array, keep_alive = self._build_void_ptr_array(values)
        return _lib.ez_db_seek_by_tag_id_array(self._handle, tag_id, ptr_array) == 0

    def locate(self, fieldname: str, value: Union[str, int, float], partial_match: bool = False) -> bool:
        """Sequential search without index (Locate)."""
        val_buf, ptr = self._encode_val_to_ptr(value)
        return _lib.ez_db_locate(self._handle, fieldname.encode('utf-8'), ptr, partial_match) == 0

    # --- Group F: Index Management ---

    def create_index(self, tag_name: str, fields_str: str, is_unique: bool = False) -> bool:
        """Build an index Tag (EDX)."""
        return _lib.ez_db_create_index(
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
        return _lib.ez_db_purge_duplicates(self._handle, tag_id, keep_row_id) == 0

    def extract_duplicates(self, tag_id: int) -> bool:
        """Extract duplicate records based on Tag ID."""
        return _lib.ez_db_extract_duplicates(self._handle, tag_id) == 0

    # --- Group G: Debugging & Inspection ---

    def debug_dump_workarea(self):
        """Dump physical internal state of current WorkArea."""
        _lib.ez_db_dump_workarea(self._handle)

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
            
        # 建立 ctypes 陣列
        arr = (ctypes.c_void_p * len(ptrs))(*ptrs)
        
        # 【核心修正】必須把 arr 本身與 ptrs 列表也綁進 keep_alive 
        # 確保這塊指針連續記憶體在外部呼叫 C API 期間絕對不會被 GC 釋放
        keep_alive.append(arr)
        keep_alive.append(ptrs) 
        
        return arr, keep_alive

    # --- Context Manager Support & Destruction ---

    def close(self):
        """Close WorkArea handle safely."""
        if self._handle != 0:
            _lib.ez_db_close(self._handle)
            self._handle = 0

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc_val, exc_tb):
        self.close()

    def __del__(self):
        self.close()