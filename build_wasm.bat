@echo off
:: Automatically load Emscripten environment variables
call "C:\Users\user\work\emsdk\emsdk_env.bat" >nul 2>&1

echo Building WebAssembly (wasm64) target with Modularize...
emcc source/ez_engine_core.c source/ez_engine_io.c source/ez_relation_mgr.c source/ez_engine_dba.c source/sha256.c source/utility.c -Isource ^
  -O3 ^
  --target=wasm64-unknown-emscripten ^
  -s WASM=1 ^
  -s MODULARIZE=1 ^
  -s EXPORT_NAME="ezEngineModule" ^
  -s INITIAL_MEMORY=268435456 ^
  -s MAXIMUM_MEMORY=2147483648 ^
  -s ALLOW_MEMORY_GROWTH=1 ^
  -s FORCE_FILESYSTEM=1 ^
  -s EXPORTED_FUNCTIONS="['_ez_dbcreate','_ez_dbalter','_ez_db_reconstruct','_ez_dbuse','_ez_dbclose','_ez_dbclose_all','_ez_db_set_vacumm','_ez_dbgotop','_ez_dbgobottom','_ez_dbskip','_ez_db_eof','_ez_db_bof','_ez_db_found','_ez_db_recno','_ez_db_lastrec','_ez_dbgoto','_ez_db_recsiz','_get_record_size','_get_record_count','_get_current_rec','_ez_dbseek_by_tag','_ez_dbseek_by_tag_id','_ez_dbseek_by_tag_array','_ez_dbseek_by_tag_id_array','_ez_dblocate','_ez_dbappend','_ez_dbrowreplace','_ez_dbinsert','_ez_dbreplace','_ez_get_record','_ez_dbdeleted','_ez_dbdelete','_ez_dbpack','_ez_dbcommit','_ez_dbget_batch_alloc','_ez_free_result','_ez_db_mount_index','_ez_db_get_record_vector','_ez_dbcreate_index','_ez_db_debug_dump_workarea','_ez_dbpurge_duplicates','_ez_dbextract_duplicates','_ez_db_dump_record','_malloc','_free']" ^
  -s EXPORTED_RUNTIME_METHODS="['cwrap','stringToUTF8','UTF8ToString','setValue','getValue','FS','HEAPU8']" ^
  -o ffi/webassembly/ez_dbengine.js

if %ERRORLEVEL% EQU 0 (
    echo [SUCCESS] WebAssembly output in ffi/webassembly/
) else (
    echo [ERROR] Build Failed!
)