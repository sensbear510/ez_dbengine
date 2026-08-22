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
 * High-level Relation Field Node Projection.
 */
class RlNode
{
    public int $ebfIndex;
    public string $fieldName;
    public string $aliasName;

    public function __construct(int $ebfIndex, string $fieldName, string $aliasName = '')
    {
        $this->ebfIndex = $ebfIndex;
        $this->fieldName = $fieldName;
        $this->aliasName = $aliasName !== '' ? $aliasName : $fieldName;
    }
}

/**
 * High-level Relation Link Descriptor (Key Geometry).
 */
class RlLink
{
    public int $parentEbfIndex;
    public int $childEbfIndex;
    public array $parentFkOffsets;
    public array $parentFkLens;
    public string $childTagName;

    public function __construct(
        int $parentEbfIndex,
        int $childEbfIndex,
        array $parentFkOffsets,
        array $parentFkLens,
        string $childTagName
    ) {
        $this->parentEbfIndex = $parentEbfIndex;
        $this->childEbfIndex = $childEbfIndex;
        $this->parentFkOffsets = $parentFkOffsets;
        $this->parentFkLens = $parentFkLens;
        $this->childTagName = $childTagName;
    }
}

/**
 * High-level Relation View Descriptor.
 */
class RlViewDesc
{
    public string $relationName;
    public int $joinMode; // 0: EZ_RL_JOIN_LEFT, 1: EZ_RL_JOIN_INNER
    public array $ebfHandles;
    /** @var RlNode[] */
    public array $nodes;
    /** @var RlLink[] */
    public array $links;

    public function __construct(
        string $relationName,
        int $joinMode,
        array $ebfHandles,
        array $nodes,
        array $links
    ) {
        $this->relationName = $relationName;
        $this->joinMode = $joinMode;
        $this->ebfHandles = $ebfHandles;
        $this->nodes = $nodes;
        $this->links = $links;
    }
}

/**
 * EzDBEngine High-Level PHP FFI Wrapper Class.
 * Fully aligned with ez_engine.h, ez_def.h, & ez_relation_mgr.h APIs.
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

            /* Relation Studio C Structures (ez_relation_mgr.h) */
            typedef struct {
                uint16_t ebf_index;
                char field_name[52];
                char alias_name[52];
            } EZ_RL_NODE_DESC;

            typedef struct {
                uint16_t parent_ebf_index;
                uint16_t child_ebf_index;
                uint8_t fk_field_count;
                uint16_t parent_fk_offsets[8];
                uint16_t parent_fk_lens[8];
                char child_tag_name[48];
            } EZ_RL_LINK_DESC;

            typedef struct {
                const char* relation_name;
                uint32_t join_mode;
                const uint64_t* h_ebf_array;
                uint16_t ebf_count;
                const EZ_RL_NODE_DESC* nodes;
                uint16_t node_count;
                const EZ_RL_LINK_DESC* links;
                uint16_t link_count;
            } EZ_RL_VIEW_DESC;

            typedef struct {
                uint32_t magic;
                uint16_t version;
                uint16_t join_mode;
                uint16_t node_count;
                uint16_t link_count;
                char relation_name[64];
            } EZ_ERL_FILE_HEADER;

            typedef struct EZ_RELATION_TABLE EZ_RELATION_TABLE;

            typedef void (*EZ_STATE_OBSERVER)(uint32_t slot, uint32_t event, uint64_t offset, uint32_t len, const void* buffer);

            /* Group A: Lifecycle & Maintenance */
            int32_t ez_dbcreate(const char* path, const EZ_FIELD_NODE* map);
            int32_t ez_dbalter(uint64_t h, const char* path, EZ_FIELD_NODE* new_map, EZ_MIGRATE_REPORT* report);
            int32_t ez_db_reconstruct(uint64_t h, const char* path, EZ_MIGRATE_REPORT* report);
            uint64_t ez_dbuse(const char* path, EZ_MIGRATE_REPORT* report);
            int32_t ez_dbclose(uint64_t h);
            int32_t ez_dbclose_all(void);
            void ez_db_set_vacumm(uint64_t h, float threshold, uint32_t min_deleted);

            /* Group B: Navigation & Cursor Metrics */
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

            /* Search APIs */
            int32_t ez_dbseek_by_tag_array(uint64_t h, const char* tag_name, void** values);
            int32_t ez_dbseek_by_tag_id_array(uint64_t h, uint32_t tag_id, void** values);
            int32_t ez_dblocate(uint64_t h, const char* fieldname, const void* target_value, ez_bool partial_match);

            /* Group C: Data Manipulation & Record Lifetime */
            int32_t ez_dbappend(uint64_t h, const void* data, uint32_t rec_count, const char* delim);
            int32_t ez_dbrowreplace(uint64_t h, const void* data, const char* delim);
            int32_t ez_dbinsert(uint64_t h, const void* data, uint32_t rec_count, const char* delim);
            int32_t ez_dbreplace(uint64_t h, const char* fieldname, const void* val);

            int32_t ez_get_record(uint64_t h, void* buffer, uint32_t buffer_size, ez_bool include_deleted);
            ez_bool ez_dbdeleted(uint64_t h);
            int32_t ez_dbdelete(uint64_t h);
            int32_t ez_dbpack(uint64_t h, const char* temp_path);
            int32_t ez_dbzap(uint64_t h);
            int32_t ez_dbrecall(uint64_t h);
            int32_t ez_dbcommit(uint64_t h);

            /* Group E & F: Schema Reflection & Vector Batch Read */
            int32_t ez_db_get_field_names(uint64_t h, char* out_buf, uint32_t buf_size, const char* delim);
            const EZ_FIELD_NODE* ez_dbgetfdt(uint64_t h);
            uint64_t ez_dbget_delete_count(uint64_t h);
            int32_t ez_db_get_record_vector(uint64_t h, void* out_struct_array, uint32_t* p_count, uint32_t struct_size, ez_bool strip_str, ez_bool include_deleted);
            int32_t _platform_write_raw(void* hFile, uint64_t offset, const void* buf, uint32_t len);

            /* Group F-2: Index Management */
            int32_t ez_db_mount_index(uint64_t h, const char* edx_path, uint32_t slot_id);
            int32_t ez_dbcreate_index(uint64_t h, const char* tag_name, const char* fields_str, ez_bool is_unique);
            int32_t ez_dbpurge_duplicates(uint64_t h, uint32_t tag_id, uint64_t keep_row_id);
            int32_t ez_dbextract_duplicates(uint64_t h, uint32_t tag_id);

            /* Group G: Event Observation & Debugging */
            void ez_set_state_observer(EZ_STATE_OBSERVER cb);
            void ez_db_debug_dump_workarea(uint64_t h);
            void ez_db_dump_record(uint64_t h, const void* record_payload);

            /* Relation Studio Subsystem APIs (ez_relation_mgr.h) */
            int32_t ez_rl_mgr_init(void);
            int32_t ez_rl_mgr_cleanup(void);
            uint64_t ez_rl_build_view(const EZ_RL_VIEW_DESC* desc);
            int32_t ez_rl_destroy_view(uint64_t h_rel);
            uint64_t ez_rl_register(void* rel);
            void* _ez_get_relation_table(uint64_t h_rel);
            int32_t ez_rl_get_record_vector(EZ_RELATION_TABLE* rel, uint8_t* out_buffer, uint32_t request_count, uint32_t* actual_count);
            int32_t ez_rl_save_view_file(const EZ_RL_VIEW_DESC* desc, const char* erl_path);
            uint64_t ez_rl_load_view_file(const char* erl_path, const uint64_t* h_ebf_array, uint16_t ebf_count);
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

    # --- Relation Manager Subsystem Static APIs ---

    public static function rlMgrInit(): bool
    {
        return self::getFFI()->ez_rl_mgr_init() === 0;
    }

    public static function rlMgrCleanup(): bool
    {
        return self::getFFI()->ez_rl_mgr_cleanup() === 0;
    }

    public static function buildView(RlViewDesc $desc): int
    {
        $ffi = self::getFFI();
        $cDesc = self::convertRlViewDescToNative($desc);
        return $ffi->ez_rl_build_view(FFI::addr($cDesc));
    }

    public static function destroyView(int $hRel): bool
    {
        return self::getFFI()->ez_rl_destroy_view($hRel) === 0;
    }

    public static function saveViewFile(RlViewDesc $desc, string $erlPath): bool
    {
        $ffi = self::getFFI();
        $cDesc = self::convertRlViewDescToNative($desc);
        return $ffi->ez_rl_save_view_file(FFI::addr($cDesc), $erlPath) === 0;
    }

    public static function loadViewFile(string $erlPath, array $ebfHandles): int
    {
        $ffi = self::getFFI();
        $count = count($ebfHandles);
        $cEbfArray = $ffi->new("uint64_t[{$count}]");
        foreach ($ebfHandles as $i => $h) {
            $cEbfArray[$i] = $h;
        }
        return $ffi->ez_rl_load_view_file($erlPath, FFI::addr($cEbfArray[0]), $count);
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

    # --- Group B: Navigation, State & Metrics ---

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

    public function getLastRec(): int
    {
        return self::getFFI()->ez_db_lastrec($this->handle);
    }

    public function getTotalRecords(): int
    {
        return self::getFFI()->ez_db_lastrec($this->handle);
    }

    public function getRecordCount(): int
    {
        return self::getFFI()->get_record_count($this->handle);
    }

    public function getCurrentRec(): int
    {
        return self::getFFI()->get_current_rec($this->handle);
    }

    public function getRecordSize(): int
    {
        return self::getFFI()->get_record_size($this->handle);
    }

    public function getDbRecSiz(): int
    {
        return self::getFFI()->ez_db_recsiz($this->handle);
    }

    public function getDeleteCount(): int
    {
        return self::getFFI()->ez_dbget_delete_count($this->handle);
    }

    /**
     * Reflect and fetch FDT Schema field array (Field[]) directly from internal C WorkArea.
     * @return Field[]
     */
    public function getFdt(): array
    {
        $ffi = self::getFFI();
        $fdtPtr = $ffi->ez_dbgetfdt($this->handle);

        if (FFI::isNull($fdtPtr)) {
            return [];
        }

        $fields = [];
        $i = 0;
        while (true) {
            $node = $fdtPtr[$i];
            
            $name = '';
            for ($j = 0; $j < 52; $j++) {
                $c = $node->name[$j];
                if ($c === "\0") {
                    break;
                }
                $name .= $c;
            }

            if ($name === '') {
                break;
            }

            $type = chr($node->type);
            $length = $node->len;
            $dec = $node->dec;

            $fields[] = new Field($name, $type, $length, $dec);
            $i++;
        }

        return $fields;
    }

    public function getFieldNames(string $delimiter = ","): string
    {
        $ffi = self::getFFI();
        $buf = $ffi->new("char[2048]");
        $res = $ffi->ez_db_get_field_names($this->handle, FFI::addr($buf), 2048, $delimiter);
        if ($res === 0) {
            return FFI::string($buf);
        }
        return "";
    }

    /**
     * High-speed vectorized batch record payload extraction.
     * @return string[] Array of raw fixed-length byte records.
     */
    public function getRecordVector(int $count, int $structSize, bool $stripStr = true, bool $includeDeleted = false): array
    {
        $ffi = self::getFFI();
        $buf = $ffi->new("char[" . ($count * $structSize) . "]");
        $pCount = $ffi->new("uint32_t");
        $pCount->cdata = $count;

        $res = $ffi->ez_db_get_record_vector(
            $this->handle,
            FFI::addr($buf),
            FFI::addr($pCount),
            $structSize,
            $stripStr,
            $includeDeleted
        );

        if ($res !== 0 || $pCount->cdata === 0) {
            return [];
        }

        $actualCount = $pCount->cdata;
        $rawBytes = FFI::string($buf, $actualCount * $structSize);
        $records = [];
        for ($i = 0; $i < $actualCount; $i++) {
            $records[] = substr($rawBytes, $i * $structSize, $structSize);
        }

        return $records;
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

    public function recall(): bool
    {
        return self::getFFI()->ez_dbrecall($this->handle) === 0;
    }

    public function pack(string $tempPath = ""): bool
    {
        return self::getFFI()->ez_dbpack($this->handle, $tempPath) === 0;
    }

    public function zap(): bool
    {
        return self::getFFI()->ez_dbzap($this->handle) === 0;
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

    # --- Internal Helper Methods (Pointer Abstraction & Struct Conversion) ---

    private static function convertRlViewDescToNative(RlViewDesc $desc): object
    {
        $ffi = self::getFFI();

        $cDesc = $ffi->new("EZ_RL_VIEW_DESC");

        // Relation Name
        $relNameLen = strlen($desc->relationName) + 1;
        $cRelName = $ffi->new("char[{$relNameLen}]", false);
        FFI::memcpy($cRelName, $desc->relationName, strlen($desc->relationName));
        $cDesc->relation_name = FFI::cast("char*", FFI::addr($cRelName));

        $cDesc->join_mode = $desc->joinMode;

        // Bound EBF Handles
        $ebfCount = count($desc->ebfHandles);
        $cDesc->ebf_count = $ebfCount;
        if ($ebfCount > 0) {
            $cEbfArray = $ffi->new("uint64_t[{$ebfCount}]", false);
            foreach ($desc->ebfHandles as $i => $h) {
                $cEbfArray[$i] = $h;
            }
            $cDesc->h_ebf_array = FFI::cast("uint64_t*", FFI::addr($cEbfArray[0]));
        }

        // Projection Nodes
        $nodeCount = count($desc->nodes);
        $cDesc->node_count = $nodeCount;
        if ($nodeCount > 0) {
            $cNodes = $ffi->new("EZ_RL_NODE_DESC[{$nodeCount}]", false);
            foreach ($desc->nodes as $i => $node) {
                $cNodes[$i]->ebf_index = $node->ebfIndex;
                FFI::memcpy($cNodes[$i]->field_name, substr($node->fieldName, 0, 51), strlen(substr($node->fieldName, 0, 51)));
                FFI::memcpy($cNodes[$i]->alias_name, substr($node->aliasName, 0, 51), strlen(substr($node->aliasName, 0, 51)));
            }
            $cDesc->nodes = FFI::cast("EZ_RL_NODE_DESC*", FFI::addr($cNodes[0]));
        }

        // Relation Links
        $linkCount = count($desc->links);
        $cDesc->link_count = $linkCount;
        if ($linkCount > 0) {
            $cLinks = $ffi->new("EZ_RL_LINK_DESC[{$linkCount}]", false);
            foreach ($desc->links as $i => $link) {
                $cLinks[$i]->parent_ebf_index = $link->parentEbfIndex;
                $cLinks[$i]->child_ebf_index = $link->childEbfIndex;
                $fkCount = count($link->parentFkOffsets);
                $cLinks[$i]->fk_field_count = $fkCount;
                for ($f = 0; $f < $fkCount && $f < 8; $f++) {
                    $cLinks[$i]->parent_fk_offsets[$f] = $link->parentFkOffsets[$f];
                    $cLinks[$i]->parent_fk_lens[$f] = $link->parentFkLens[$f];
                }
                FFI::memcpy($cLinks[$i]->child_tag_name, substr($link->childTagName, 0, 47), strlen(substr($link->childTagName, 0, 47)));
            }
            $cDesc->links = FFI::cast("EZ_RL_LINK_DESC*", FFI::addr($cLinks[0]));
        }

        return $cDesc;
    }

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