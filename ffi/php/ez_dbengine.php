<?php

namespace EzDB;

use FFI;
use Exception;
use RuntimeException;
use InvalidArgumentException;

/**
 * High-level Field definition class hiding low-level C struct details.
 */
class Field
{
    public string $name;
    public string $type;
    public int $length;
    public int $dec;

    public function __construct(string $name, string $type, int $length, int $dec = 0)
    {
        $this->name = $name;
        $this->type = strtoupper($type);
        $this->length = $length;
        $this->dec = $dec;
    }
}

/**
 * High-level migration and recovery report class.
 */
class MigrateReport
{
    public int $status;
    public int $errorCode;
    public int $totalRecs;
    public int $recoveredRecs;
    public string $message;

    public function __construct(object $cReport)
    {
        $this->status = $cReport->status;
        $this->errorCode = $cReport->error_code;
        $this->totalRecs = $cReport->total_recs;
        $this->recoveredRecs = $cReport->recovered_recs;
        
        $msg = '';
        for ($i = 0; $i < 128; $i++) {
            if ($cReport->message[$i] === "\0") {
                break;
            }
            $msg .= $cReport->message[$i];
        }
        $this->message = $msg;
    }

    public function __toString(): string
    {
        return sprintf(
            "<MigrateReport status=%d err=%d total=%d msg='%s'>",
            $this->status,
            $this->errorCode,
            $this->totalRecs,
            $this->message
        );
    }
}

/**
 * EzDBEngine High-Level PHP FFI Wrapper Class.
 * Fully aligned with ez_engine.h APIs, hiding C pointer manipulations completely.
 */
class EzDBEngine
{
    private static ?FFI $ffi = null;
    private static array $observerKeepAlive = [];
    private int $handle = 0;
    private object $cReport;

    /**
     * Lazy initialization of PHP FFI binding and cross-platform dynamic library loading.
     */
    public static function getFFI(): FFI
    {
        if (self::$ffi !== null) {
            return self::$ffi;
        }

        $baseDir = __DIR__;
        $os = PHP_OS_FAMILY;

        if ($os === 'Windows') {
            $libName = 'ez_dbengine.dll';
        } elseif ($os === 'Darwin') {
            $libName = 'libez_dbengine.dylib';
        } else {
            $libName = 'libez_dbengine.so';
        }

        $libPath = $baseDir . DIRECTORY_SEPARATOR . $libName;

        if (!file_exists($libPath)) {
            throw new RuntimeException("Engine dynamic library not found at: {$libPath}");
        }

        $cdef = <<<C
            typedef unsigned char uint8_t;
            typedef unsigned short uint16_t;
            typedef unsigned int uint32_t;
            typedef unsigned long long uint64_t;
            typedef signed int int32_t;
            typedef signed long long int64_t;
            typedef float f32;
            typedef double f64;
            typedef bool ez_bool;

            typedef struct {
                char name[52];
                char type;
                uint32_t len;
                uint8_t dec;
                uint8_t reserved[6];
            } EZ_FIELD_NODE;

            typedef struct {
                uint32_t status;
                uint32_t error_code;
                uint64_t total_recs;
                uint64_t recovered_recs;
                char message[128];
            } EZ_MIGRATE_REPORT;

            typedef void (*EZ_STATE_OBSERVER)(uint32_t slot, uint32_t event, uint64_t offset, uint32_t len, const void* buffer);

            int32_t ez_dbcreate(const char* path, const EZ_FIELD_NODE* map);
            int32_t ez_dbalter(uint64_t h, const char* path, EZ_FIELD_NODE* new_map, EZ_MIGRATE_REPORT* report);
            int32_t ez_db_reconstruct(uint64_t h, const char* path, EZ_MIGRATE_REPORT* report);
            uint64_t ez_dbuse(const char* path, EZ_MIGRATE_REPORT* report);
            int32_t ez_dbclose(uint64_t h);
            int32_t ez_dbclose_all(void);
            void ez_db_set_vacumm(uint64_t h, float threshold, uint32_t min_deleted);

            int32_t ez_dbgotop(uint64_t h);
            int32_t ez_dbgobottom(uint64_t h);
            int32_t ez_dbskip(uint64_t h, int32_t n);
            ez_bool ez_db_eof(uint64_t h);
            ez_bool ez_db_bof(uint64_t h);
            ez_bool ez_db_found(uint64_t h);
            int64_t ez_db_recno(uint64_t h);
            int64_t ez_db_lastrec(uint64_t h);
            int32_t ez_dbgoto(uint64_t h, uint64_t recno);
            int32_t ez_db_recsiz(uint64_t h);
            uint32_t get_record_size(uint64_t h);
            uint64_t get_record_count(uint64_t h);
            uint64_t get_current_rec(uint64_t h);

            int32_t ez_dbseek_by_tag_array(uint64_t h, const char* tag_name, void** values);
            int32_t ez_dbseek_by_tag_id_array(uint64_t h, uint32_t tag_id, void** values);
            int32_t ez_dblocate(uint64_t h, const char* fieldname, const void* target_value, ez_bool partial_match);

            int32_t ez_dbappend(uint64_t h, const void* data, uint32_t rec_count, const char* delim);
            int32_t ez_dbrowreplace(uint64_t h, const void* data, const char* delim);
            int32_t ez_dbinsert(uint64_t h, const void* data, uint32_t rec_count, const char* delim);
            int32_t ez_dbreplace(uint64_t h, const char* fieldname, const void* val);

            int32_t ez_get_record(uint64_t h, void* buffer, uint32_t buffer_size, ez_bool include_deleted);
            ez_bool ez_dbdeleted(uint64_t h);
            int32_t ez_dbdelete(uint64_t h);
            int32_t ez_dbpack(uint64_t h, const char* temp_path);
            int32_t ez_dbcommit(uint64_t h);

            int32_t ez_db_mount_index(uint64_t h, const char* edx_path, uint32_t slot_id);
            int32_t ez_dbcreate_index(uint64_t h, const char* tag_name, const char* fields_str, ez_bool is_unique);
            int32_t ez_dbpurge_duplicates(uint64_t h, uint32_t tag_id, uint64_t keep_row_id);
            int32_t ez_dbextract_duplicates(uint64_t h, uint32_t tag_id);

            void ez_set_state_observer(EZ_STATE_OBSERVER cb);
            void ez_db_debug_dump_workarea(uint64_t h);
            void ez_db_dump_record(uint64_t h, const void* record_payload);
        C;

        self::$ffi = FFI::cdef($cdef, $libPath);
        return self::$ffi;
    }

    # --- Group A: Global and Static Creation Methods ---

    /**
     * Create a new database file (.ebf).
     * @param Field[] $fields
     */
    public static function create(string $path, array $fields): bool
    {
        $ffi = self::getFFI();
        $count = count($fields);
        $cFields = $ffi->new("EZ_FIELD_NODE[{$count}]");

        foreach ($fields as $i => $f) {
            FFI::memcpy($cFields[$i]->name, substr($f->name, 0, 51), strlen(substr($f->name, 0, 51)));
            $cFields[$i]->type = ord($f->type[0]);
            $cFields[$i]->len = $f->length;
            $cFields[$i]->dec = $f->dec;
        }

        return $ffi->ez_dbcreate($path, FFI::addr($cFields[0])) === 0;
    }

    /**
     * Close all active WorkAreas globally.
     */
    public static function closeAll(): bool
    {
        return self::getFFI()->ez_dbclose_all() === 0;
    }

    /**
     * Attach global I/O state observer callback.
     */
    public static function setStateObserver(callable $callback): void
    {
        $ffi = self::getFFI();
        
        $cCallback = function (int $slot, int $event, int $offset, int $length, $bufPtr) use ($callback, $ffi) {
            $rawBytes = '';
            if (!FFI::isNull($bufPtr) && $length > 0) {
                $rawBytes = FFI::string($bufPtr, $length);
            }
            $callback($slot, $event, $offset, $length, $rawBytes);
        };

        self::$observerKeepAlive[] = $cCallback;
        $ffi->ez_set_state_observer($cCallback);
    }

    # --- Constructor & Destructor ---

    /**
     * Open database and obtain WorkArea Handle.
     */
    public function __construct(string $path)
    {
        $ffi = self::getFFI();
        $this->cReport = $ffi->new("EZ_MIGRATE_REPORT");
        $this->handle = $ffi->ez_dbuse($path, FFI::addr($this->cReport));

        if ($this->handle === 0) {
            $report = new MigrateReport($this->cReport);
            throw new RuntimeException("Failed to open database: {$path} | {$report}");
        }
    }

    public function __destruct()
    {
        $this->close();
    }

    public function close(): void
    {
        if ($this->handle !== 0) {
            self::getFFI()->ez_dbclose($this->handle);
            $this->handle = 0;
        }
    }

    public function getHandle(): int
    {
        return $this->handle;
    }

    public function getLastReport(): MigrateReport
    {
        return new MigrateReport($this->cReport);
    }

    # --- Group A-2: Management & Schema Evolution ---

    public function alterSchema(string $newPath, array $newFields): MigrateReport
    {
        $ffi = self::getFFI();
        $count = count($newFields);
        $cFields = $ffi->new("EZ_FIELD_NODE[{$count}]");

        foreach ($newFields as $i => $f) {
            FFI::memcpy($cFields[$i]->name, substr($f->name, 0, 51), strlen(substr($f->name, 0, 51)));
            $cFields[$i]->type = ord($f->type[0]);
            $cFields[$i]->len = $f->length;
            $cFields[$i]->dec = $f->dec;
        }

        $report = $ffi->new("EZ_MIGRATE_REPORT");
        $ffi->ez_dbalter($this->handle, $newPath, FFI::addr($cFields[0]), FFI::addr($report));
        return new MigrateReport($report);
    }

    public function reconstruct(string $edxPath): MigrateReport
    {
        $ffi = self::getFFI();
        $report = $ffi->new("EZ_MIGRATE_REPORT");
        $ffi->ez_db_reconstruct($this->handle, $edxPath, FFI::addr($report));
        return new MigrateReport($report);
    }

    public function setVacuum(float $threshold, int $minDeleted): void
    {
        self::getFFI()->ez_db_set_vacumm($this->handle, $threshold, $minDeleted);
    }

    # --- Group B: Navigation & State ---

    public function goTop(): bool
    {
        return self::getFFI()->ez_dbgotop($this->handle) === 0;
    }

    public function goBottom(): bool
    {
        return self::getFFI()->ez_dbgobottom($this->handle) === 0;
    }

    public function skip(int $n = 1): bool
    {
        return self::getFFI()->ez_dbskip($this->handle, $n) === 0;
    }

    public function goTo(int $recno): bool
    {
        return self::getFFI()->ez_dbgoto($this->handle, $recno) === 0;
    }

    public function isEof(): bool
    {
        return self::getFFI()->ez_db_eof($this->handle);
    }

    public function isBof(): bool
    {
        return self::getFFI()->ez_db_bof($this->handle);
    }

    public function isFound(): bool
    {
        return self::getFFI()->ez_db_found($this->handle);
    }

    public function getRecno(): int
    {
        return self::getFFI()->ez_db_recno($this->handle);
    }

    public function getTotalRecords(): int
    {
        return self::getFFI()->ez_db_lastrec($this->handle);
    }

    public function getRecordSize(): int
    {
        return self::getFFI()->get_record_size($this->handle);
    }

    # --- Group C: Data Manipulation & Updates ---

    public function append(string $csvData, int $recCount = 1, string $delimiter = ","): bool
    {
        return self::getFFI()->ez_dbappend($this->handle, $csvData, $recCount, $delimiter) === 0;
    }

    public function rowReplace(string $csvData, string $delimiter = ","): bool
    {
        return self::getFFI()->ez_dbrowreplace($this->handle, $csvData, $delimiter) === 0;
    }

    public function insert(string $csvData, int $recCount = 1, string $delimiter = ","): bool
    {
        return self::getFFI()->ez_dbinsert($this->handle, $csvData, $recCount, $delimiter) === 0;
    }

    public function replaceField(string $fieldname, float|int|string $value): bool
    {
        [$valBuf, $ptr] = $this->encodeValToPtr($value);
        return self::getFFI()->ez_dbreplace($this->handle, $fieldname, $ptr) === 0;
    }

    /**
     * Fetch raw byte payload at current position.
     */
    public function getRecord(int $bufferSize = 4096, bool $includeDeleted = false): string
    {
        $ffi = self::getFFI();
        $buf = $ffi->new("char[{$bufferSize}]");
        $res = $ffi->ez_get_record($this->handle, FFI::addr($buf), $bufferSize, $includeDeleted);

        if ($res === 0) {
            return FFI::string($buf, $bufferSize);
        }
        return "";
    }

    public function isDeleted(): bool
    {
        return self::getFFI()->ez_dbdeleted($this->handle);
    }

    public function delete(): bool
    {
        return self::getFFI()->ez_dbdelete($this->handle) === 0;
    }

    public function pack(string $tempPath = ""): bool
    {
        return self::getFFI()->ez_dbpack($this->handle, $tempPath) === 0;
    }

    public function commit(): bool
    {
        return self::getFFI()->ez_dbcommit($this->handle) === 0;
    }

    # --- Group C-2: High-Level Search APIs ---

    public function seekByTag(string $tagName, array $values): bool
    {
        [$ptrArray, $keepAlive] = $this->buildVoidPtrArray($values);
        return self::getFFI()->ez_dbseek_by_tag_array($this->handle, $tagName, $ptrArray) === 0;
    }

    public function seekByTagId(int $tagId, array $values): bool
    {
        [$ptrArray, $keepAlive] = $this->buildVoidPtrArray($values);
        return self::getFFI()->ez_dbseek_by_tag_id_array($this->handle, $tagId, $ptrArray) === 0;
    }

    public function locate(string $fieldname, float|int|string $value, bool $partialMatch = false): bool
    {
        [$valBuf, $ptr] = $this->encodeValToPtr($value);
        return self::getFFI()->ez_dblocate($this->handle, $fieldname, $ptr, $partialMatch) === 0;
    }

    # --- Group F: Index Management ---

    public function createIndex(string $tagName, string $fieldsStr, bool $isUnique = false): bool
    {
        return self::getFFI()->ez_dbcreate_index($this->handle, $tagName, $fieldsStr, $isUnique) === 0;
    }

    public function mountIndex(string $edxPath, int $slotId): bool
    {
        return self::getFFI()->ez_db_mount_index($this->handle, $edxPath, $slotId) === 0;
    }

    public function purgeDuplicates(int $tagId, int $keepRowId): bool
    {
        return self::getFFI()->ez_dbpurge_duplicates($this->handle, $tagId, $keepRowId) === 0;
    }

    public function extractDuplicates(int $tagId): bool
    {
        return self::getFFI()->ez_dbextract_duplicates($this->handle, $tagId) === 0;
    }

    # --- Group G: Debugging & Inspection ---

    public function debugDumpWorkArea(): void
    {
        self::getFFI()->ez_db_debug_dump_workarea($this->handle);
    }

    public function dumpRecord(string $rawPayload): void
    {
        $ffi = self::getFFI();
        $len = strlen($rawPayload);
        $buf = $ffi->new("char[{$len}]");
        FFI::memcpy($buf, $rawPayload, $len);
        $ffi->ez_db_dump_record($this->handle, FFI::addr($buf));
    }

    # --- Internal Helper Methods (Pointer Abstraction) ---

    private function encodeValToPtr(float|int|string $v): array
    {
        $ffi = self::getFFI();

        if (is_string($v)) {
            $len = strlen($v) + 1;
            $buf = $ffi->new("char[{$len}]", false);
            FFI::memcpy($buf, $v, strlen($v));
            return [$buf, FFI::cast("void*", FFI::addr($buf))];
        } elseif (is_int($v)) {
            $buf = $ffi->new("int64_t", false);
            $buf->cdata = $v;
            return [$buf, FFI::cast("void*", FFI::addr($buf))];
        } elseif (is_float($v)) {
            $buf = $ffi->new("double", false);
            $buf->cdata = $v;
            return [$buf, FFI::cast("void*", FFI::addr($buf))];
        }

        throw new InvalidArgumentException("Unsupported type for FFI conversion: " . gettype($v));
    }

    private function buildVoidPtrArray(array $values): array
    {
        $ffi = self::getFFI();
        $count = count($values);
        $ptrArray = $ffi->new("void*[{$count}]");
        $keepAlive = [];

        foreach ($values as $i => $v) {
            [$buf, $ptr] = $this->encodeValToPtr($v);
            $keepAlive[] = $buf;
            $ptrArray[$i] = $ptr;
        }

        return [FFI::addr($ptrArray[0]), $keepAlive];
    }
}