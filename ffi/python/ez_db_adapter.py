"""
ez_db_adapter.py - Shared Instance Data Mapper for Python Services (FastAPI / Celery)
"""

import os
import threading
from typing import Dict, Any, Optional, List, Tuple
from ez_dbengine import EzDBEngine, EZ_BLOB_PTR


class EzDbAdapter:
    _instance: Optional['EzDbAdapter'] = None
    _lock = threading.Lock()

    def __new__(cls):
        if cls._instance is None:
            with cls._lock:
                if cls._instance is None:
                    cls._instance = super(EzDbAdapter, cls).__new__(cls)
                    cls._instance._engine = EzDBEngine.get_instance()
                    cls._instance._handles: Dict[str, int] = {}
                    cls._instance._map_lock = threading.Lock()
        return cls._instance

    @classmethod
    def get_instance(cls) -> 'EzDbAdapter':
        return cls()

    def get_handle(self, table_name: str) -> int:
        file_path = os.path.join("data", f"{table_name}.ebf")
        if file_path not in self._handles:
            with self._map_lock:
                if file_path not in self._handles:
                    h = self._engine.use(file_path)
                    self._handles[file_path] = h
        return self._handles[file_path]

    def insert(self, table_name: str, data: Dict[str, Any]) -> int:
        h = self.get_handle(table_name)
        fdt = self._engine.get_fdt(h)

        values = [str(data.get(f["name"], "")) for f in fdt]
        csv_payload = ",".join(values)

        status = self._engine.append(h, csv_payload, 1, ",")
        if status != 0:
            raise RuntimeError(f"Atomic append failed on table: {table_name} | {self._engine.get_detailed_error(status)}")

        commit_status = self._engine.commit(h)
        if commit_status != 0:
            raise RuntimeError(f"Commit failed on table: {table_name} | {self._engine.get_detailed_error(commit_status)}")

        return self._engine.get_record_count(h)
    
    def get_blob_data(
        self,
        table_name: str,
        row_id: int,
        field_name: str,
        sequence: int = 0,
        max_buf_size: int = 4 * 1024 * 1024,
    ) -> Optional[bytes]:
        h = self.get_handle(table_name)
        return self._engine.get_blob_data(h, row_id, field_name, sequence, max_buf_size)

    def get_blob_data_by_ptr(self, table_name: str, blob_ptr: EZ_BLOB_PTR) -> Optional[bytes]:
        h = self.get_handle(table_name)
        return self._engine.get_blob_data_by_ptr(h, blob_ptr)

    def quant_compress_f32_to_4bit(self, in_vec: List[float]) -> Optional[Tuple[bytes, float, float]]:
        dim = len(in_vec)
        if dim == 0 or (dim & (dim - 1)) != 0:
            return None

        ok, packed, min_val, max_val = self._engine.quant_compress_f32(in_vec, dim)
        return (packed, min_val, max_val) if ok else None

    def quant_decompress_4bit_to_f32(
        self,
        in_packed: bytes,
        min_val: float,
        max_val: float,
        dim: int,
    ) -> Optional[List[float]]:
        if not in_packed or dim <= 0 or (dim & (dim - 1)) != 0 or len(in_packed) < (dim >> 1):
            return None

        ok, vec = self._engine.quant_decompress_f32(in_packed, min_val, max_val, dim)
        return vec if ok else None