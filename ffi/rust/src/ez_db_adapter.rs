//! ez_db_adapter.rs - Shared Instance Data Mapper for Rust Web Services (Axum / Actix)

use std::collections::HashMap;
use std::sync::{OnceLock, RwLock};
use std::path::Path;
use crate::ez_dbengine::EzDbEngine;
use crate::ez_dbengine::{ffi::RawBlobPtr, EzDbEngine};

pub struct EzDbAdapter {
    engine: &'static EzDbEngine,
    handles: RwLock<HashMap<String, u64>>,
}

static ADAPTER_INSTANCE: OnceLock<EzDbAdapter> = OnceLock::new();

impl EzDbAdapter {
    pub fn global() -> &'static EzDbAdapter {
        ADAPTER_INSTANCE.get_or_init(|| EzDbAdapter {
            engine: EzDbEngine::global(),
            handles: RwLock::new(HashMap::new()),
        })
    }

    pub fn get_handle(&self, table_name: &str) -> Result<u64, String> {
        let path = format!("data/{}.ebf", table_name);

        {
            let map = self.handles.read().map_err(|e| e.to_string())?;
            if let Some(&h) = map.get(&path) {
                return Ok(h);
            }
        }

        let mut map = self.handles.write().map_err(|e| e.to_string())?;
        if let Some(&h) = map.get(&path) {
            return Ok(h);
        }

        let (h, _) = self.engine.use_table(&path).map_err(|e| e.to_string())?;
        map.insert(path, h);
        Ok(h)
    }

    pub fn insert(&self, table_name: &str, csv_payload: &str) -> Result<u64, String> {
        let h = self.get_handle(table_name)?;
        let st = self.engine.append(h, csv_payload, 1, ",");
        if st != 0 {
            return Err(format!("Insert failed on table {}: {}", table_name, self.engine.get_detailed_error(st)));
        }
        let commit_st = self.engine.commit(h);
        if commit_st != 0 {
            return Err(format!("Commit failed on table {}: {}", table_name, self.engine.get_detailed_error(commit_st)));
        }
        Ok(self.engine.get_record_count(h))
    }

    pub fn get_blob_data(
        &self,
        table_name: &str,
        row_id: u64,
        field_name: &str,
        sequence: u32,
        max_buf_size: u32,
    ) -> Result<Option<Vec<u8>>, String> {
        let h = self.get_handle(table_name)?;
        Ok(self.engine.get_blob_data(h, row_id, field_name, sequence, max_buf_size))
    }

    pub fn get_blob_data_by_ptr(
        &self,
        table_name: &str,
        blob_ptr: &RawBlobPtr,
    ) -> Result<Option<Vec<u8>>, String> {
        let h = self.get_handle(table_name)?;
        Ok(self.engine.get_blob_data_by_ptr(h, blob_ptr))
    }

    pub fn quant_compress_f32_to_4bit(&self, in_vec: &[f32]) -> Option<(Vec<u8>, f32, f32)> {
        self.engine.quant_compress_f32_4bit(in_vec)
    }

    pub fn quant_decompress_4bit_to_f32(
        &self,
        in_packed: &[u8],
        min_val: f32,
        max_val: f32,
        dim: u32,
    ) -> Option<Vec<f32>> {
        self.engine.quant_decompress_4bit_f32(in_packed, min_val, max_val, dim)
    }
}