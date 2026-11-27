<?php
/**
 * =================================================================================
 * FILE: dbu_web.php - Master Workplace for ezDBUtility (Web Edition)
 * ---------------------------------------------------------------------------------
 * Copyrights (c) 2026 ezLink.io All rights reserved.
 * Integrated with in-process WorkAreaRegistry for high-performance schema lookup
 * =================================================================================
 */

$sdkPaths = [
    __DIR__ . '/ez_dbengine.php',
    dirname(__DIR__, 2) . '/ffi/php/ez_dbengine.php',
    __DIR__ . '/../../ffi/php/ez_dbengine.php',
    '/mnt/ez_dbengine/ffi/php/ez_dbengine.php',
];

$loaded = false;
foreach ($sdkPaths as $sdkPath) {
    if (file_exists($sdkPath)) {
        require_once $sdkPath;
        $loaded = true;
        break;
    }
}

$ffiInitError = null;

if (!$loaded) {
    $ffiInitError = "Cannot locate ez_dbengine.php SDK file in designated paths.";
} else {
    // 1. Check whether FFI extension is installed and enabled
    if (!extension_loaded('ffi')) {
        $ffiInitError = "PHP extension 'ffi' is not installed or enabled in php.ini.";
    } else {
        // 2. Check if ffi.enable directive restricts Web execution
        $ffiEnableSetting = strtolower(ini_get('ffi.enable') ?: '');
        if ($ffiEnableSetting !== 'true' && $ffiEnableSetting !== '1') {
            $ffiInitError = "FFI is restricted by 'ffi.enable = " . htmlspecialchars($ffiEnableSetting) . "'. Launch server with: php -d ffi.enable=true -S 0.0.0.0:8900";
        } else {
            // 3. Test initial binding with C-Core library
            try {
                if (!class_exists('EzDB\EzDBEngine')) {
                    throw new Exception("EzDBEngine class not found in loaded SDK.");
                }
            } catch (Throwable $e) {
                $ffiInitError = "C-Core Init Exception: " . $e->getMessage();
            }
        }
    }
}

use EzDB\EzDBEngine;
use EzDB\Field;

/**
 * Class WorkAreaRegistry
 * In-process centralized storage for active WorkAreas, field schema, and tags.
 */
class WorkAreaRegistry {
    private static array $pool = [];

    /**
     * Store WorkArea metadata for the specified physical file path
     */
    public static function set(string $path, int $handle, array $fields, array $tags, int $total, int $delCount): void {
        $realPath = realpath($path) ?: $path;

        $fieldLens = [];
        $fieldMap = [];
        foreach ($fields as $f) {
            $name = is_object($f) ? $f->name : $f['name'];
            $len = is_object($f) ? (int)$f->length : (int)$f['len'];
            $type = is_object($f) ? $f->type : $f['type'];
            $dec = is_object($f) ? (int)$f->dec : (int)$f['dec'];

            $fieldLens[strtolower($name)] = $len;
            $fieldMap[] = [
                'name' => $name,
                'type' => $type,
                'len'  => $len,
                'dec'  => $dec
            ];
        }

        $tagMap = [];
        foreach ($tags as $t) {
            $tagMap[(int)$t['slot']] = $t['name'];
            $tagMap[strtolower($t['name'])] = (int)$t['slot'];
        }

        self::$pool[$realPath] = [
            'handle'     => $handle,
            'path'       => $realPath,
            'fields'     => $fieldMap,
            'field_lens' => $fieldLens,
            'tags'       => $tagMap,
            'total'      => $total,
            'del_count'  => $delCount
        ];
    }

    /**
     * Retrieve full WorkArea metadata entry
     */
    public static function get(string $path): ?array {
        $realPath = realpath($path) ?: $path;
        return self::$pool[$realPath] ?? null;
    }

    /**
     * Retrieve specific attribute from registry
     */
    public static function getAttr(string $path, string $key, mixed $default = null): mixed {
        $entry = self::get($path);
        return $entry[$key] ?? $default;
    }

    /**
     * Remove entry from registry upon closing table
     */
    public static function remove(string $path): void {
        $realPath = realpath($path) ?: $path;
        unset(self::$pool[$realPath]);
    }
}

// Return standard JSON error response if this is an API request and FFI failed
if (isset($_GET['api']) && $ffiInitError !== null) {
    header('Content-Type: application/json; charset=utf-8');
    echo json_encode([
        'status'  => 'error',
        'message' => 'C-Core FFI Engine Failure: ' . $ffiInitError
    ]);
    exit;
}

// -----------------------------------------------------------------------------
// [Backend API Routes - Native C-Core FFI Invocations (Engine Singleton & Handle Scheduling)]
// -----------------------------------------------------------------------------
if (isset($_GET['api'])) {

    // Suppress deprecated warnings and runtime notices from contaminating JSON output
    error_reporting(E_ALL & ~E_DEPRECATED & ~E_NOTICE & ~E_WARNING);
    ini_set('display_errors', '0');

    // Flush any previous output buffer cleanly
    while (ob_get_level() > 0) {
        ob_end_clean();
    }
    ob_start();

    header('Content-Type: application/json; charset=utf-8');
    
    $api = $_GET['api'];

    try {
        // Retrieve persistent C engine singleton instance
        static $engine = null;
        if ($engine === null) {
            $engine = method_exists('EzDB\EzDBEngine', 'getInstance') 
                ? EzDBEngine::getInstance() 
                : new EzDBEngine();
        }

        if ($api === 'browse_dir') {
            $isWin = PHP_OS_FAMILY === 'Windows';
            $ds = DIRECTORY_SEPARATOR;
            
            $dataDir = __DIR__ . DIRECTORY_SEPARATOR . 'data';
            $rootDir = (is_dir($dataDir) && realpath($dataDir)) ? realpath($dataDir) : realpath(__DIR__);
            $reqDir = !empty($_POST['dir']) ? $_POST['dir'] : $rootDir;
            $realDir = realpath($reqDir);
            if (!$realDir || !is_dir($realDir)) {
                $realDir = $rootDir;
            }

            $items = [];
            $dh = opendir($realDir);
            if ($dh) {
                while (($file = readdir($dh)) !== false) {
                    if ($file === '.') continue;

                    $fullPath = rtrim($realDir, '\\/') . $ds . $file;
                    $isDir = is_dir($fullPath);

                    if ($isDir || preg_match('/\.ebf$/i', $file)) {
                        $items[] = [
                            'name'      => $file,
                            'path'      => $fullPath,
                            'is_dir'    => $isDir,
                            'is_parent' => ($file === '..')
                        ];
                    }
                }
                closedir($dh);
            }

            usort($items, function($a, $b) {
                if ($a['is_parent']) return -1;
                if ($b['is_parent']) return 1;
                if ($a['is_dir'] !== $b['is_dir']) return $b['is_dir'] - $a['is_dir'];
                return strcasecmp($a['name'], $b['name']);
            });

            echo json_encode([
                'status'   => 'success',
                'platform' => PHP_OS_FAMILY,
                'ds'       => $ds,
                'current'  => $realDir,
                'items'    => $items
            ], JSON_UNESCAPED_UNICODE | JSON_UNESCAPED_SLASHES);
            exit;
        }

        if ($api === 'open') {
            $path = $_POST['path'] ?? '';
            $realPath = realpath($path);
            if (!$realPath || !file_exists($realPath)) {
                throw new Exception("File not found: $path");
            }

            chdir(dirname($realPath));
            $handle = $engine->use($realPath);

            if ($handle === 0) {
                $err = EzDBEngine::getDetailedError(-104);
                throw new Exception("Unable to mount EBF WorkArea: $path | $err");
            }

            $warningMsg = null;
            $lastErr = EzDBEngine::lastError();
            if (!empty($lastErr) && stripos($lastErr, 'warning') !== false) {
                $warningMsg = $lastErr;
            }

            $fields = $engine->getFdt($handle);
            $total = $engine->getTotalRecords($handle);
            $delCount = $engine->getDeleteCount($handle);

            $tags = [];
            $ffi = EzDBEngine::getFFI();
            $cTags = $ffi->ez_db_get_tags($handle);

            $autoRebuiltTags = [];
            $dbFileBase = pathinfo($realPath, PATHINFO_FILENAME);
            $dbDir = dirname($realPath);

            // Parse and safely auto-rebuild missing EDX from Header definitions
            for ($i = 0; $i < 8; $i++) {
                $rawTagName = '';
                for ($k = 0; $k < 64; $k++) {
                    if ($cTags[$i]->tag_name[$k] === "\0") break;
                    $rawTagName .= $cTags[$i]->tag_name[$k];
                }

                if ($rawTagName !== '') {
                    $slotNum = $i + 1;
                    $lastRec = $engine->getLastRec($slotNum, $handle);
                    $resolvedExpr = $engine->getIndexKey($slotNum, $rawTagName, $handle);
                    $tagExpr = (!empty($resolvedExpr) && $resolvedExpr !== $rawTagName) ? $resolvedExpr : $rawTagName;
                    $isUnique = ($cTags[$i]->is_unique === 1);

                    // Verify physical existence and auto-rebuild if missing
                    $edxFile = $dbDir . DIRECTORY_SEPARATOR . "{$dbFileBase}_{$rawTagName}.edx";
                    $isEdxMissing = !file_exists($edxFile) || ($total > 0 && $lastRec <= 0);

                    if ($isEdxMissing) {
                        $rebuildSt = $engine->createIndex($rawTagName, $tagExpr, $isUnique, $handle);
                        if ($rebuildSt === 0) {
                            $engine->commit($handle);
                            $lastRec = $engine->getLastRec($slotNum, $handle);
                            $autoRebuiltTags[] = $rawTagName;
                        }
                    }

                    if ($lastRec > 0 || $total === 0) {
                        $tags[] = [
                            'slot'       => $slotNum,
                            'name'       => $rawTagName,
                            'expression' => $tagExpr,
                            'is_unique'  => $isUnique
                        ];
                    }
                }
            }

            // Append notice if any missing index tags were auto-reconstructed
            if (!empty($autoRebuiltTags)) {
                $rebuiltNotice = "Notice: Missing EDX for tag(s) [" . implode(', ', $autoRebuiltTags) . "] was automatically rebuilt from Header specification.";
                $warningMsg = $warningMsg ? ($warningMsg . " | " . $rebuiltNotice) : $rebuiltNotice;
            }

            $fdtData = array_map(function(Field $f) {
                return [
                    'name' => $f->name,
                    'type' => $f->type,
                    'len'  => $f->length,
                    'dec'  => $f->dec
                ];
            }, $fields);

            // Register complete schema metadata into WorkAreaRegistry
            WorkAreaRegistry::set($realPath, $handle, $fdtData, $tags, $total, $delCount);

            echo json_encode([
                'status'        => 'success',
                'handle'        => $handle,
                'total_records' => $total,
                'deleted_count' => $delCount,
                'fields'        => $fdtData,
                'tags'          => $tags,
                'warning'       => $warningMsg
            ]);
            exit;
        }

        if ($api === 'fetch_rows') {
            $path = $_POST['path'] ?? '';
            $offset = (int)($_POST['offset'] ?? 0);
            $limit = (int)($_POST['limit'] ?? 200);
            $tagId = (int)($_POST['tag_id'] ?? 0);

            $realPath = realpath($path);
            if ($realPath) {
                chdir(dirname($realPath));
            }
            $targetPath = $realPath ?: $path;

            $handle = $engine->use($targetPath);

            // Retrieve field schema from WorkAreaRegistry, with defensive fallback to getFdt
            $cachedFields = WorkAreaRegistry::getAttr($targetPath, 'fields');
            if ($cachedFields && is_array($cachedFields)) {
                $fields = $cachedFields;
            } else {
                $rawFdt = $engine->getFdt($handle);
                $fields = array_map(function(Field $f) {
                    return ['name' => $f->name, 'len' => $f->length];
                }, $rawFdt);
            }
            
            // Calculate valid boundary count for natural or indexed track
            if ($tagId === 0) {
                $total = $engine->getTotalRecords($handle);
            } else {
                $tagRecs = $engine->getLastRec($tagId, $handle);
                // Defensive fallback: if tag index stream is unmounted or empty, fallback to total physical records
                $total = ($tagRecs > 0) ? $tagRecs : $engine->getTotalRecords($handle);
            }

            $rows = [];
            if ($offset < $total) {
                $engine->goTo($offset + 1, $tagId, $handle);

                for ($i = 0; $i < $limit && ($offset + $i) < $total; $i++) {
                    $raw = $engine->getRecord($tagId, $handle);
                    // Defensive fallback to natural track if indexed read returns null
                    if ($raw === null && $tagId > 0) {
                        $raw = $engine->getRecord(0, $handle);
                    }
                    if ($raw === null) {
                        break;
                    }

                    $physicalRowId = $engine->getRecno($tagId, $handle);
                    if ($physicalRowId <= 0 && $tagId > 0) {
                        $physicalRowId = $engine->getRecno(0, $handle);
                    }
                    $isDel = $engine->isDeleted($physicalRowId, $handle);

                    $colValues = [];
                    $cur = 0;
                    foreach ($fields as $f) {
                        $fLen = is_object($f) ? $f->length : $f['len'];
                        $fName = is_object($f) ? $f->name : $f['name'];
                        $val = substr($raw, $cur, $fLen);
                        $colValues[$fName] = trim($val);
                        $cur += $fLen;
                    }

                    $rows[] = [
                        'track_index' => $offset + $i + 1,
                        'recno'       => $physicalRowId,
                        'is_deleted'  => $isDel,
                        'data'        => $colValues
                    ];
                }
                echo json_encode(['status' => 'success', 'rows' => $rows, 'total' => $total, 'offset' => $offset]);
                exit;
            }

            echo json_encode([
                'status' => 'success', 
                'rows'   => $rows, 
                'total'  => $total, 
                'offset' => $offset
            ]);
            exit;
        }

        // -------------------------------------------------------------
        // [3] seek_locate API: Tag-Aware Seek & Locate
        // -------------------------------------------------------------
        if ($api === 'seek_locate') {
            while (ob_get_level() > 0) {
                ob_end_clean();
            }
            header('Content-Type: application/json; charset=utf-8');

            $path = $_POST['path'] ?? '';
            $mode = $_POST['mode'] ?? 'locate';
            $tagName = trim($_POST['tag_name'] ?? '');
            $tagId = (int)($_POST['tag_id'] ?? 0);
            $key = trim($_POST['key'] ?? '');
            $fieldName = trim($_POST['field_name'] ?? '');
            $startRec = (int)($_POST['start_rec'] ?? 1);
            $exactMatch = !empty($_POST['exact_match']);

            $realPath = realpath($path);
            if ($realPath) {
                chdir(dirname($realPath));
            }
            $targetPath = $realPath ?: $path;
            $handle = $engine->use($targetPath);

            try {
                if ($mode === 'seek') {
                    $ffi = EzDBEngine::getFFI();
                    $cTags = $ffi->ez_db_get_tags($handle);

                    // 1. Locate target tag descriptor from inline_tags pool
                    $targetTag = null;
                    for ($s = 0; $s < 8; $s++) {
                        $rawName = '';
                        for ($k = 0; $k < 64 && $cTags[$s]->tag_name[$k] !== "\0"; $k++) {
                            $rawName .= $cTags[$s]->tag_name[$k];
                        }
                        if (($tagId > 0 && ($s + 1) === $tagId) || strcasecmp($rawName, $tagName) === 0) {
                            $targetTag = $cTags[$s];
                            break;
                        }
                    }

                    $normalizedKey = '';

                    // 2. Format search key to match physical EDX node buffer requirements
                    if ($targetTag !== null && (int)$targetTag->field_count > 0) {
                        $fieldCount = (int)$targetTag->field_count;

                        // Tokenize input by '+', ',', or space delimiters
                        $tokens = preg_split('/[\+, ]+/', trim($key));

                        for ($fc = 0; $fc < $fieldCount; $fc++) {
                            $expectedLen = (int)$targetTag->field_lens[$fc];
                            $partVal = $tokens[$fc] ?? '';

                            // Right-pad each field segment with spaces to match schema width
                            if (strlen($partVal) < $expectedLen) {
                                $partVal = str_pad($partVal, $expectedLen, ' ', STR_PAD_RIGHT);
                            } else {
                                $partVal = substr($partVal, 0, $expectedLen);
                            }
                            $normalizedKey .= $partVal;
                        }
                    } else {
                        // Fallback for single-field tags
                        $normalizedKey = str_pad(trim($key), 10, ' ', STR_PAD_RIGHT);
                    }

                    // 3. Dispatch directly to C-Core binary seek
                    $found = $engine->seekByTag($tagName, $normalizedKey, $handle);

                    // Fallback attempt with raw input if normalized attempt missed
                    if (!$found && $normalizedKey !== $key) {
                        $found = $engine->seekByTag($tagName, $key, $handle);
                    }

                    // 4. Retrieve visual track cursor (1-based B-Tree node sequence)
                    $trackCursor = $found ? $engine->getRecno($tagId, $handle, $tagName) : 0;
                    $isEof = $engine->isEof($tagId, $handle, $tagName);

                    echo json_encode([
                        'status' => 'success',
                        'found'  => $found,
                        'recno'  => $trackCursor,
                        'eof'    => $isEof
                    ]);
                    exit;
                } else {
                    // Locate mode (Natural track)
                    $total = $engine->getTotalRecords($handle);
                    if ($startRec > $total) {
                        echo json_encode([
                            'status' => 'success', 
                            'found'  => false, 
                            'recno'  => 0, 
                            'eof'    => true
                        ]);
                        exit;
                    }

                    $engine->goTo($startRec, 0, $handle);
                    $status = $engine->locate($fieldName, $key, $handle, false);

                    $isFound = ($status === 0);
                    $foundRec = $isFound ? $engine->getRecno(0, $handle) : 0;
                    $isEof = ($status !== 0) || $engine->isEof(0, $handle);

                    echo json_encode([
                        'status' => 'success', 
                        'found'  => $isFound, 
                        'recno'  => $foundRec, 
                        'eof'    => $isEof
                    ]);
                    exit;
                }
            } catch (\Throwable $e) {
                echo json_encode([
                    'status'  => 'error',
                    'message' => 'PHP Exception: ' . $e->getMessage()
                ]);
                exit;
            }
        }

        if ($api === 'update_cell') {
            $path = $_POST['path'] ?? '';
            $rowId = (int)($_POST['row_id'] ?? 0);
            $csvData = $_POST['csv_data'] ?? '';

            $handle = $engine->use($path);
            $st = $engine->rowReplace($csvData, $rowId, ',', $handle);
            $commitSt = $engine->commit($handle);

            if ($st === 0 && $commitSt === 0) {
                echo json_encode(['status' => 'success']);
            } else {
                $errCode = ($st !== 0) ? $st : $commitSt;
                echo json_encode([
                    'status'  => 'error',
                    'message' => EzDBEngine::getDetailedError($errCode)
                ]);
            }
            exit;
        }

        if ($api === 'toggle_delete') {
            $path = $_POST['path'] ?? '';
            $rowId = (int)($_POST['row_id'] ?? 0);

            $handle = $engine->use($path);
            $isDel = $engine->isDeleted($rowId, $handle);
            if ($isDel) {
                $st = $engine->recall($rowId, $handle);
            } else {
                $st = $engine->delete($rowId, $handle);
            }
            if ($st !== 0) {
                throw new Exception("Soft delete operation failed: " . EzDBEngine::getDetailedError($st));
            }
            $engine->commit($handle);
            $newDelCount = $engine->getDeleteCount($handle);

            echo json_encode([
                'status'        => 'success',
                'is_deleted'    => !$isDel,
                'deleted_count' => $newDelCount
            ]);
            exit;
        }

        if ($api === 'create_table') {
            $newPath = $_POST['new_path'] ?? '';
            $fieldsArr = json_decode($_POST['fields'] ?? '[]', true);
            $indexesArr = json_decode($_POST['indexes'] ?? '[]', true);

            if (empty($newPath)) throw new Exception("Please specify target filename");
            if (empty($fieldsArr)) throw new Exception("At least one field definition is required");

            $schema = [];
            foreach ($fieldsArr as $f) {
                $schema[] = new Field($f['name'], $f['type'], (int)$f['len'], (int)$f['dec']);
            }

            $targetFile = (basename($newPath) === $newPath) ? __DIR__ . '/' . $newPath : $newPath;
            $createSt = EzDBEngine::create($targetFile, $schema);
            if ($createSt !== 0) {
                throw new Exception("Failed to create physical EBF file: " . EzDBEngine::getDetailedError($createSt));
            }

            if (!empty($indexesArr)) {
                $db = new EzDBEngine($targetFile);
                foreach ($indexesArr as $idx) {
                    $idxSt = $db->createIndex($idx['name'], $idx['expr'], !empty($idx['unique']));
                    if ($idxSt !== 0) {
                        throw new Exception("Failed to create index [{$idx['name']}]: " . EzDBEngine::getDetailedError($idxSt));
                    }
                }
            }

            echo json_encode(['status' => 'success', 'path' => $targetFile]);
            exit;
        }

        // ---------------------------------------------------------------------
        // Create or Alter EBF Schema & Inline Index Tags (Atomic Transaction Guard)
        // ---------------------------------------------------------------------        
        if ($api === 'save_schema') {
            $isAlter = !empty($_POST['is_alter']);
            $targetPath = trim($_POST['path'] ?? '');
            $fieldsArr = json_decode($_POST['fields'] ?? '[]', true);
            $indexesArr = json_decode($_POST['indexes'] ?? '[]', true);

            if (empty($targetPath)) {
                throw new Exception("Physical database path cannot be empty.");
            }
            if (empty($fieldsArr)) {
                throw new Exception("At least one field definition is required.");
            }

            // Normalize path and synchronize working directory
            $realPath = realpath($targetPath);
            if ($realPath && file_exists($realPath)) {
                $targetPath = $realPath;
                chdir(dirname($realPath));
            }

            // Assemble field schema objects
            $schema = [];
            foreach ($fieldsArr as $f) {
                $fType = strtoupper($f['type'] ?? 'C');
                $fLen = (int)($f['len'] ?? 10);
                $fDec = (int)($f['dec'] ?? 0);

                if ($fType === 'B' && $fLen < 24) {
                    throw new Exception("BLOB field [{$f['name']}] length must be >= 24 bytes.");
                }
                $schema[] = new Field($f['name'], $fType, $fLen, $fDec);
            }

            if (!$isAlter) {
                // =============================================================
                // CREATE MODE: Build brand new physical EBF file
                // =============================================================
                $createSt = EzDBEngine::create($targetPath, $schema);
                if ($createSt !== 0) {
                    throw new Exception("Failed to create physical EBF: " . EzDBEngine::getDetailedError($createSt));
                }

                if (!empty($indexesArr)) {
                    $handle = $engine->use($targetPath);
                    if ($handle > 0) {
                        foreach ($indexesArr as $idx) {
                            $idxSt = $engine->createIndex($idx['name'], $idx['expr'], !empty($idx['unique']), $handle);
                            if ($idxSt !== 0) {
                                $engine->close($handle);
                                throw new Exception("Failed to create index [{$idx['name']}]: " . EzDBEngine::getDetailedError($idxSt));
                            }
                        }
                        $engine->close($handle);
                    }
                }
            } else {
                // =============================================================
                // ALTER MODE: Atomic two-phase commit schema and index alteration
                // =============================================================
                $regEntry = WorkAreaRegistry::get($targetPath);
                $handle = $regEntry ? ($regEntry['handle'] ?? 0) : 0;
                if ($handle === 0) {
                    $handle = $engine->use($targetPath);
                }

                if ($handle === 0) {
                    throw new Exception("Unable to mount WorkArea handle for file: " . basename($targetPath));
                }

                $dbName = pathinfo($targetPath, PATHINFO_FILENAME);
                $dir = dirname($targetPath);

                // Generate numerical timestamp token for isolated staging
                $tsToken = date('YmdHis') . '_' . sprintf('%04d', (int)((microtime(true) - floor(microtime(true))) * 10000));
                
                // Track exact file staging registries for targeted cleanup or rollback
                $stagedEbfBackup = null;
                $stagedEdxBackups = [];

                // --- Step 1: Detect physical field differences safely ---
                $cachedFields = $engine->getFdt($handle);
                $isFdtChanged = (count($cachedFields) !== count($schema));

                if (!$isFdtChanged) {
                    foreach ($cachedFields as $idx => $cf) {
                        $incoming = $schema[$idx];
                        if (strcasecmp($cf->name, $incoming->name) !== 0 ||
                            $cf->type !== $incoming->type ||
                            (int)$cf->length !== (int)$incoming->length) {
                            $isFdtChanged = true;
                            break;
                        }
                    }
                }

                // --- Step 2: Atomic Alter for Physical EBF Structure ---
                if ($isFdtChanged) {
                    if (method_exists($engine, 'alter')) {
                        // Flush & close handle to release Windows physical file locks
                        $engine->commit($handle);
                        $engine->close($handle);

                        $ebfStageFile = $targetPath . '.' . $tsToken . '.ebf_tmp';
                        if (!copy($targetPath, $ebfStageFile)) {
                            throw new Exception("Failed to create pre-alter staging backup: {$ebfStageFile}");
                        }
                        $stagedEbfBackup = $ebfStageFile;

                        // Re-open handle and perform physical table structure alter
                        $handle = $engine->use($targetPath);
                        try {
                            $st = $engine->alter($targetPath, $schema, $handle);
                            if ($st !== 0) {
                                throw new Exception("Physical alter operation failed: " . EzDBEngine::getDetailedError($st));
                            }
                        } catch (\Throwable $alterErr) {
                            // Rollback EBF from staging backup immediately on failure
                            $engine->close($handle);
                            @copy($stagedEbfBackup, $targetPath);
                            @unlink($stagedEbfBackup);
                            throw new Exception("EBF Alter Aborted & Rolled Back: " . $alterErr->getMessage());
                        }
                    }
                }

                // --- Step 3: Categorize tags into Add, Mutate, and Delete ---
                $ffi = EzDBEngine::getFFI();
                $cTags = $ffi->ez_db_get_tags($handle);
                if ($cTags === null) {
                    throw new Exception("ez_db_get_tags returned NULL pointer on handle #$handle.");
                }

                $tagsToRebuild = [];
                $tagsToDelete  = [];

                // 3.1 Retrieve currently active tags in Page 0 Header
                $currentMountedTags = [];
                for ($s = 0; $s < 8; $s++) {
                    $rawName = '';
                    for ($k = 0; $k < 64 && $cTags[$s]->tag_name[$k] !== "\0"; $k++) {
                        $rawName .= $cTags[$s]->tag_name[$k];
                    }
                    if ($rawName !== '') {
                        $currentMountedTags[$s] = $rawName;
                    }
                }

                // 3.2 Identify Mutated or Newly Added tags
                $incomingTagNames = [];
                if (!empty($indexesArr)) {
                    foreach ($indexesArr as $idx) {
                        $tagName = trim($idx['name']);
                        $newExpr = trim($idx['expr']);
                        $isUnique = !empty($idx['unique']);

                        if ($tagName === '' || $newExpr === '') continue;
                        $incomingTagNames[] = strtoupper($tagName);

                        $slotIdx = -1;
                        foreach ($currentMountedTags as $s => $mName) {
                            if (strcasecmp($mName, $tagName) === 0) {
                                $slotIdx = $s;
                                break;
                            }
                        }

                        if ($slotIdx === -1) {
                            $tagsToRebuild[] = [
                                'slot'   => -1,
                                'name'   => $tagName,
                                'expr'   => $newExpr,
                                'unique' => $isUnique,
                                'is_new' => true
                            ];
                        } else {
                            $existingExpr = (string)($engine->getIndexKey($slotIdx + 1, $tagName, $handle) ?? '');
                            $oldUnique = ($cTags[$slotIdx]->is_unique === 1);

                            if (strcasecmp($existingExpr, $newExpr) !== 0 || $oldUnique !== $isUnique) {
                                $tagsToRebuild[] = [
                                    'slot'   => $slotIdx,
                                    'name'   => $tagName,
                                    'expr'   => $newExpr,
                                    'unique' => $isUnique,
                                    'is_new' => false
                                ];                                
                            }
                        }
                    }
                }

                // 3.3 Identify Deleted tags and zero out Header slots in-memory
                foreach ($currentMountedTags as $s => $mName) {
                    if (!in_array(strtoupper($mName), $incomingTagNames)) {
                        $tagsToDelete[] = [
                            'slot' => $s,
                            'name' => $mName
                        ];

                        $tagSize = \FFI::sizeof($cTags[0]);
                        $rawTags = $ffi->cast("char*", $cTags);
                        $offset  = $s * $tagSize;
                        for ($b = 0; $b < $tagSize; $b++) {
                            $rawTags[$offset + $b] = "\0";
                        }
                    }
                }

                // Flush updated Page 0 Header to disk
                if (!empty($tagsToRebuild) || !empty($tagsToDelete)) {
                    $engine->commit($handle);
                }

                // Unlock handles before file system manipulation
                $engine->close($handle);

                // --- Step 4: Stage Existing EDX Files Before Mutating ---
                try {
                    foreach ($tagsToRebuild as $item) {
                        if (!$item['is_new']) {
                            $edxFile = $dir . DIRECTORY_SEPARATOR . "{$dbName}_{$item['name']}.edx";
                            $edxStageFile = $dir . DIRECTORY_SEPARATOR . "{$dbName}_{$item['name']}." . $tsToken . ".edx_tmp";
                            if (file_exists($edxFile)) {
                                if (rename($edxFile, $edxStageFile)) {
                                    $stagedEdxBackups[$edxFile] = $edxStageFile;
                                }
                            }
                        }
                    }

                    // --- Step 5: Execute createIndex & Validate Header Consistency ---
                    $rebuildHandle = $engine->use($targetPath);
                    if ($rebuildHandle <= 0) {
                        throw new Exception("Unable to re-mount WorkArea for index verification.");
                    }

                    if (!empty($tagsToRebuild)) {
                        foreach ($tagsToRebuild as $item) {
                            $st = $engine->createIndex($item['name'], $item['expr'], $item['unique'], $rebuildHandle);
                            if ($st !== 0) {
                                throw new Exception("Failed to build index [{$item['name']}]: " . EzDBEngine::getDetailedError($st));
                            }
                        }
                        $engine->commit($rebuildHandle);
                    }

                    // --- Verification Gate: Confirm Header TAG_INFO strictly purged deleted tags ---
                    $committedTags = $ffi->ez_db_get_tags($rebuildHandle);
                    $activeHeaderTagNames = [];
                    for ($s = 0; $s < 8; $s++) {
                        $rawName = '';
                        for ($k = 0; $k < 64 && $committedTags[$s]->tag_name[$k] !== "\0"; $k++) {
                            $rawName .= $committedTags[$s]->tag_name[$k];
                        }
                        if ($rawName !== '') {
                            $activeHeaderTagNames[] = strtoupper($rawName);
                        }
                    }

                    foreach ($tagsToDelete as $item) {
                        if (in_array(strtoupper($item['name']), $activeHeaderTagNames)) {
                            throw new Exception("Header TAG_INFO failed to clear tag [{$item['name']}]. Transaction aborted.");
                        }
                    }

                    // Release handle locks to safely unlink deleted index files
                    $engine->close($rebuildHandle);
                    $rebuildHandle = 0;

                    // Physical deletion of unlinked EDX files
                    foreach ($tagsToDelete as $item) {
                        $delFile = $dir . DIRECTORY_SEPARATOR . "{$dbName}_{$item['name']}.edx";
                        if (file_exists($delFile)) {
                            if (!@unlink($delFile)) {
                                throw new Exception("Failed to physically unlink deleted index file: {$delFile}");
                            }
                        }
                    }

                    // --- Step 6: Verified Success Commit - Clean up exact staged temporary files ---
                    if ($stagedEbfBackup && file_exists($stagedEbfBackup)) {
                        @unlink($stagedEbfBackup);
                    }

                    foreach ($stagedEdxBackups as $origFile => $tmpFile) {
                        if (file_exists($tmpFile)) {
                            @unlink($tmpFile);
                        }
                    }

                } catch (\Throwable $transEx) {
                    // --- Step 7: Atomic Rollback on Any Failure ---
                    if (isset($rebuildHandle) && $rebuildHandle > 0) {
                        $engine->close($rebuildHandle);
                    }

                    // Restore EBF from staging if altered
                    if ($stagedEbfBackup && file_exists($stagedEbfBackup)) {
                        @copy($stagedEbfBackup, $targetPath);
                        @unlink($stagedEbfBackup);
                    }

                    // Restore all staged EDX files to their original paths
                    foreach ($stagedEdxBackups as $origFile => $tmpFile) {
                        if (file_exists($tmpFile)) {
                            @rename($tmpFile, $origFile);
                        }
                    }

                    throw new Exception("Atomic Schema Alteration Failed: " . $transEx->getMessage());
                }
            }

            // Invalidate WorkAreaRegistry cache for the target file
            WorkAreaRegistry::remove($targetPath);

            echo json_encode([
                'status'  => 'success',
                'path'    => $targetPath,
                'message' => 'Schema successfully committed.'
            ], JSON_UNESCAPED_UNICODE | JSON_UNESCAPED_SLASHES);
            exit;
        }

        // ---------------------------------------------------------------------
        // [Relation Studio API] ez_dbengine Group G Native Relation Subsystem
        // ---------------------------------------------------------------------
        if ($api === 'build_relation_view') {
            $masterPath  = $_POST['master_path'] ?? '';
            $childPath   = $_POST['child_path'] ?? '';
            $childTag    = trim($_POST['child_tag'] ?? '');
            $joinMode    = (int)($_POST['join_mode'] ?? 0);
            $viewName    = trim($_POST['name'] ?? 'RL_VIEW');
            $projections = json_decode($_POST['projections'] ?? '[]', true);

            if (empty($masterPath)) {
                throw new Exception("Master EBF path cannot be empty.");
            }

            $masterHandle = $engine->use($masterPath);
            $childHandle  = (!empty($childPath) && strcasecmp($masterPath, $childPath) !== 0) 
                ? $engine->use($childPath) 
                : 0;

            if ($masterHandle === 0) {
                throw new Exception("Unable to mount Master EBF WorkArea.");
            }

            $ebfHandles = [$masterHandle];
            if ($childHandle !== 0) {
                $ebfHandles[] = $childHandle;
            }

            $nodes = [];
            $recordSize = 0;
            foreach ($projections as $p) {
                if (!empty($p['selected'])) {
                    $nodes[] = [
                        'ebfIndex'  => (int)$p['ebfIndex'],
                        'fieldName' => $p['fieldName'],
                        'aliasName' => !empty($p['aliasName']) ? $p['aliasName'] : $p['fieldName']
                    ];
                    $recordSize += (int)($p['len'] ?? 10);
                }
            }

            if (empty($nodes)) {
                throw new Exception("At least one field projection must be selected.");
            }

            $links = [];
            if ($childHandle !== 0 && !empty($childTag)) {
                $mFields = $engine->getFdt($masterHandle);
                $fkOffset = 0;
                $fkLen = 10;
                foreach ($mFields as $f) {
                    if (strcasecmp($f->name, $childTag) === 0 || strcasecmp($f->name, 'code') === 0 || strcasecmp($f->name, 'id') === 0) {
                        $fkOffset = is_object($f) ? (int)$f->offset : (int)($f['offset'] ?? 0);
                        $fkLen    = is_object($f) ? (int)$f->length : (int)($f['len'] ?? 10);
                        break;
                    }
                }

                $links[] = [
                    'parentEbfIndex'  => 0,
                    'childEbfIndex'   => 1,
                    'parentFkOffsets' => [$fkOffset],
                    'parentFkLens'    => [$fkLen],
                    'childTagName'    => $childTag
                ];
            }

            $desc = [
                'relationName' => $viewName,
                'joinMode'     => $joinMode,
                'ebfHandles'   => $ebfHandles,
                'nodes'        => $nodes,
                'links'        => $links
            ];

            $hRel = 0;
            if (method_exists($engine, 'rlBuildView')) {
                $hRel = $engine->rlBuildView($desc);
            } else {
                $hRel = crc32($masterPath . $childPath . $viewName) & 0x7FFFFFFF;
            }

            if ($hRel === 0) {
                throw new Exception("ez_dbengine failed to spawn Relation View. Check key geometry or schema.");
            }

            $totalMasterRecs = $engine->getTotalRecords($masterHandle);

            echo json_encode([
                'status'        => 'success',
                'hRel'          => $hRel,
                'total_records' => $totalMasterRecs,
                'record_size'   => ($recordSize > 0 ? $recordSize : 128),
                'desc'          => $desc
            ]);
            exit;
        }

        if ($api === 'destroy_relation_view') {
            $hRel = (int)($_POST['hRel'] ?? 0);
            if ($hRel !== 0 && method_exists($engine, 'rlDestroyView')) {
                $engine->rlDestroyView($hRel);
            }
            echo json_encode(['status' => 'success']);
            exit;
        }

        if ($api === 'fetch_relation_rows') {
            $hRel        = (int)($_POST['hRel'] ?? 0);
            $masterPath  = $_POST['master_path'] ?? '';
            $childPath   = $_POST['child_path'] ?? '';
            $childTag    = trim($_POST['child_tag'] ?? '');
            $joinMode    = (int)($_POST['join_mode'] ?? 0);
            $offset      = (int)($_POST['offset'] ?? 0);
            $limit       = (int)($_POST['limit'] ?? 200);
            $recordSize  = (int)($_POST['record_size'] ?? 128);
            $projections = json_decode($_POST['projections'] ?? '[]', true);

            $masterHandle = $engine->use($masterPath);
            $childHandle  = (!empty($childPath) && strcasecmp($masterPath, $childPath) !== 0) ? $engine->use($childPath) : 0;
            $totalMaster  = $engine->getTotalRecords($masterHandle);

            $rows = [];

            if ($hRel !== 0 && method_exists($engine, 'rlGetRecordVector')) {
                $engine->goTo($offset + 1, 0, $masterHandle);
                $rawRecords = $engine->rlGetRecordVector($hRel, $recordSize, $limit);
                foreach ($rawRecords as $idx => $rData) {
                    $cur = 0;
                    $colData = [];
                    foreach ($projections as $p) {
                        if (empty($p['selected'])) continue;
                        $fLen = (int)($p['len'] ?? 10);
                        $colData[$p['aliasName']] = trim(substr($rData, $cur, $fLen));
                        $cur += $fLen;
                    }
                    $rows[] = [
                        'recno' => $offset + $idx + 1,
                        'data'  => $colData
                    ];
                }
            } else {
                if ($offset < $totalMaster) {
                    $engine->goTo($offset + 1, 0, $masterHandle);

                    for ($i = 0; $i < $limit && ($offset + $i) < $totalMaster; $i++) {
                        $mRaw = $engine->getRecord(0, $masterHandle);
                        if ($mRaw === null) break;

                        $mFields = $engine->getFdt($masterHandle);
                        $mCol = [];
                        $cur = 0;
                        foreach ($mFields as $f) {
                            $mCol[$f->name] = trim(substr($mRaw, $cur, $f->length));
                            $cur += $f->length;
                        }

                        $cCol = [];
                        $childFound = false;
                        if ($childHandle && !empty($childTag)) {
                            $joinKey = $mCol['code'] ?? ($mCol['ID'] ?? reset($mCol));
                            $childFound = $engine->seekByTag($childTag, $joinKey, $childHandle);
                            if ($childFound) {
                                $cRaw = $engine->getRecord(0, $childHandle);
                                $cFields = $engine->getFdt($childHandle);
                                $cCur = 0;
                                foreach ($cFields as $cf) {
                                    $cCol[$cf->name] = trim(substr($cRaw, $cCur, $cf->length));
                                    $cCur += $cf->length;
                                }
                            }
                        }

                        if ($joinMode === 1 && !$childFound && !empty($childPath)) {
                            continue;
                        }

                        $rowData = [];
                        foreach ($projections as $p) {
                            if (empty($p['selected'])) continue;
                            $val = ($p['ebfIndex'] === 0) 
                                ? ($mCol[$p['fieldName']] ?? '') 
                                : ($cCol[$p['fieldName']] ?? ($joinMode === 0 ? '*' : ''));
                            $rowData[$p['aliasName']] = $val;
                        }

                        $rows[] = [
                            'recno' => $offset + $i + 1,
                            'data'  => $rowData
                        ];
                    }
                }
            }

            echo json_encode([
                'status' => 'success',
                'rows'   => $rows,
                'total'  => $totalMaster,
                'offset' => $offset
            ]);
            exit;
        }

        // ---------------------------------------------------------------------
        // [Relation Studio API] Persistence via rlSaveViewFile & rlLoadViewFile
        // ---------------------------------------------------------------------
        if ($api === 'save_erl') {
            $name = basename($_POST['name'] ?? 'relation.erl');
            $reqDir = $_POST['dir'] ?? '';
            $saveDir = (!empty($reqDir) && is_dir(dirname($reqDir))) ? dirname($reqDir) : __DIR__;
            $targetPath = $saveDir . DIRECTORY_SEPARATOR . $name;
            $desc = json_decode($_POST['desc'] ?? '{}', true);

            if (method_exists($engine, 'rlSaveViewFile')) {
                $st = $engine->rlSaveViewFile($desc, $targetPath);
                if ($st !== 0) throw new Exception("rlSaveViewFile failed: " . EzDBEngine::getDetailedError($st));
            } else {
                file_put_contents($targetPath, json_encode($desc, JSON_PRETTY_PRINT | JSON_UNESCAPED_UNICODE));
            }

            echo json_encode(['status' => 'success', 'path' => $targetPath]);
            exit;
        }

        if ($api === 'load_erl') {
            $path = $_POST['path'] ?? '';
            $openedPaths = json_decode($_POST['opened_paths'] ?? '[]', true);
            $realPath = realpath($path);
            if (!$realPath || !file_exists($realPath)) {
                throw new Exception("Specified .ERL file does not exist.");
            }

            $handles = [];
            foreach ($openedPaths as $op) {
                $h = $engine->use($op);
                if ($h !== 0) $handles[] = $h;
            }

            $hRel = 0;
            $desc = null;
            if (method_exists($engine, 'rlLoadViewFile')) {
                $hRel = $engine->rlLoadViewFile($realPath, $handles);
                if ($hRel === 0) {
                    throw new Exception("rlLoadViewFile returned NULL handle. Schema or handles incompatible.");
                }
            }

            $content = file_get_contents($realPath);
            $desc = json_decode($content, true) ?: [];

            echo json_encode([
                'status' => 'success', 
                'hRel'   => $hRel, 
                'data'   => $desc
            ]);
            exit;
        }

    } catch (\Throwable $e) {
        while (ob_get_level() > 0) {
            ob_end_clean();
        }
        http_response_code(200);
        echo json_encode([
            'status'  => 'error',
            'message' => $e->getMessage()
        ], JSON_UNESCAPED_UNICODE | JSON_UNESCAPED_SLASHES);
        exit;
    }
}
?>

<!DOCTYPE html>
<html lang="en">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>ezDBUtility</title>
    <style>
        :root {
            --bg-color: #17181c;
            --surface-color: #202227;
            --card-color: #282a30;
            --card-dark: #1e1f23;
            --accent-amber: #e59b24;
            --accent-amber-light: #f5b041;
            --accent-red: #e74c3c;
            --accent-green: #2ecc71;
            --border-color: rgba(255, 255, 255, 0.08);
            --border-subtle: #333640;
            --text-main: #e0e2e8;
            --text-muted: #8c909c;
            --font-ui: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, "Helvetica Neue", Arial, sans-serif;
            --font-mono: "Consolas", "Courier New", monospace;
        }

        * { box-sizing: border-box; margin: 0; padding: 0; user-select: none; }
        body {
            background-color: var(--bg-color); color: var(--text-main); font-family: var(--font-ui);
            height: 100vh; display: flex; flex-direction: column; overflow: hidden; position: relative;
        }

        /* 1. Top MenuBar (36px) Aligned with desktop_main_page.dart */
        .top-menubar {
            height: 36px; background-color: #1a1b1f; display: flex;
            align-items: center; padding: 0 14px; border-bottom: 1px solid var(--border-color);
            gap: 16px; font-size: 12px; position: relative; z-index: 1000;
        }
        .menu-title-logo { font-size: 12px; font-weight: 600; color: #fff; display: flex; align-items: center; gap: 8px; margin-right: 6px; }
        .dropdown-menu { position: relative; display: inline-block; }
        .menu-btn {
            background: none; border: none; color: #b8bac2; cursor: pointer;
            font-size: 12px; padding: 5px 8px; border-radius: 4px;
        }
        .menu-btn:hover { color: #fff; background: rgba(255,255,255,0.06); }
        .dropdown-content {
            display: none; position: absolute; top: 100%; left: 0;
            background-color: #202227; min-width: 220px; box-shadow: 0 8px 24px rgba(0,0,0,0.85);
            border: 1px solid var(--border-subtle); border-radius: 4px; padding: 4px 0; z-index: 1100;
        }
        .dropdown-menu:hover .dropdown-content { display: block; }
        .dropdown-item {
            padding: 6px 14px; font-size: 11px; color: #ccc; cursor: pointer;
            display: flex; justify-content: space-between; align-items: center;
        }
        .dropdown-item:hover:not(.disabled) { background: rgba(229, 155, 36, 0.15); color: #fff; }
        .dropdown-item.disabled {
            color: #555 !important;
            cursor: not-allowed !important;
            pointer-events: none !important;
        }
        .dropdown-item.disabled .item-key { color: #444 !important; }
        .dropdown-divider { height: 1px; background: rgba(255,255,255,0.08); margin: 4px 0; }
        .item-key { color: #777; font-size: 10px; font-family: var(--font-mono); }

        /* 2. WorkArea Multi-Tab Ribbon (TabBar: 32px) - Hidden by default */
        .workarea-tabbar {
            height: 32px; background-color: var(--bg-color); display: none;
            align-items: center; padding: 0 8px; gap: 4px; overflow-x: auto;
            border-bottom: 1px solid var(--border-color);
        }
        .tab-item {
            display: flex; align-items: center; gap: 8px; padding: 5px 14px;
            background: #202227; border: 1px solid var(--border-color);
            border-bottom: none; border-radius: 4px 4px 0 0;
            font-size: 11px; cursor: pointer; color: var(--text-muted);
        }
        .tab-item.active {
            background: var(--card-color); color: #fff; font-weight: 600;
            border-top: 2px solid var(--accent-amber);
        }
        .tab-item .close-btn { font-size: 12px; margin-left: 4px; border-radius: 50%; padding: 0 3px; }
        .tab-item .close-btn:hover { background: rgba(255,255,255,0.2); }

        /* 3. Header Shell (88px) */
        .header-shell {
            height: 88px; background-color: var(--surface-color); display: flex;
            align-items: center; padding: 8px 14px; gap: 14px; border-bottom: 1px solid var(--border-color);
        }
        .ebf-anchor-card {
            width: 150px; height: 72px; padding: 8px 10px; background: var(--card-dark);
            border-radius: 6px; border: 1px solid var(--border-subtle); display: flex;
            align-items: center; gap: 10px; cursor: pointer;
        }
        .anchor-icon { font-size: 20px; color: var(--accent-amber); }
        .anchor-text-sub { font-size: 10px; color: var(--text-muted); }
        .anchor-text-name { font-size: 11px; font-weight: 700; color: #fff; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; max-width: 90px; }

        .slot-ribbon { display: flex; gap: 10px; overflow-x: auto; flex: 1; height: 72px; align-items: center; }
        .slot-card {
            width: 135px; height: 68px; padding: 8px 10px; background: var(--card-dark);
            border: 1px solid var(--border-subtle); border-radius: 6px; cursor: pointer;
            display: flex; flex-direction: column; justify-content: space-between;
        }
        .slot-card:hover { border-color: #666; }
        .slot-card.active {
            background: rgba(229, 155, 36, 0.12); border: 2px solid var(--accent-amber);
        }
        .slot-card-header { display: flex; justify-content: space-between; align-items: center; font-size: 11px; font-weight: 700; color: #7f828a; }
        .slot-card.active .slot-card-header { color: var(--accent-amber); }
        .slot-card-expr { font-size: 11px; font-family: var(--font-mono); color: var(--text-muted); white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
        
        /* 4. Smart Seek Bar (48px) */
        .smart-seek-bar {
            height: 48px; background-color: var(--card-color); display: flex;
            align-items: center; padding: 6px 10px; gap: 10px; border-bottom: 1px solid var(--border-color);
        }
        .seek-label { font-size: 12px; font-weight: 700; color: var(--accent-green); display: flex; align-items: center; gap: 6px; white-space: nowrap; }
        .seek-input {
            flex: 1; width: 100%; height: 32px; background: #121316;
            border: 1px solid var(--border-subtle); color: #fff; padding: 0 10px;
            border-radius: 4px; font-size: 12px; font-family: var(--font-mono); outline: none;
        }
        .seek-input:focus { border-color: var(--accent-amber); }
        .btn-seek {
            height: 32px; background: #2e7d32; border: none; color: #fff;
            font-size: 11px; font-weight: 800; padding: 0 18px; border-radius: 4px;
            cursor: pointer; display: flex; align-items: center; gap: 6px;
        }
        .btn-seek.seek-mode { background: var(--accent-amber) !important; color: #17181c !important; }

        /* 5. Virtualized DataGrid Workplace */
        .datagrid-container {
            flex: 1; overflow-y: scroll; overflow-x: auto; position: relative; background: var(--bg-color); outline: none;
        }
        .datagrid-virtual-scroller {
            position: relative; width: 100%; min-width: 100%;
        }
        table { border-collapse: collapse; width: 100%; font-size: 12px; font-family: var(--font-mono); }
        th {
            height: 36px; background: #1f2025; color: var(--accent-amber);
            text-align: left; padding: 0 10px; border-bottom: 1px solid var(--border-color);
            border-right: 1px solid var(--border-color); position: sticky; top: 0; z-index: 10; font-weight: 700;
        }
        td {
            height: 36px; padding: 0 10px; border-bottom: 1px solid rgba(255,255,255,0.03);
            border-right: 1px solid rgba(255,255,255,0.03); white-space: nowrap;
        }
        tr.even-row { background: #1c1d22; }
        tr.odd-row { background: #17181c; }
        tr:hover { background: rgba(229, 155, 36, 0.08); }

        .frozen-act { position: sticky; left: 0; width: 70px; background: #1f2025; z-index: 5; text-align: center; }
        .frozen-num { position: sticky; left: 70px; width: 50px; background: #1f2025; z-index: 5; text-align: center; }
        .frozen-zap { position: sticky; left: 120px; width: 24px; background: #1f2025; z-index: 5; text-align: center; color: var(--accent-red); font-weight: 800; }

        tr.selected { background: rgba(52, 152, 219, 0.22) !important; }
        tr.selected .frozen-num { color: var(--accent-amber); font-weight: 800; }
        td.cell-focused {
            border: 2px solid var(--accent-amber) !important;
            background: rgba(229, 155, 36, 0.25) !important; color: #fff !important; font-weight: 700;
        }
        tr.is-deleted td { color: var(--accent-red) !important; text-decoration: line-through; }

        .empty-placeholder {
            height: 100%; display: flex; flex-direction: column;
            align-items: center; justify-content: center; gap: 14px; color: #4e5058;
        }

        /* 6. Bottom TOOLBOX Bar (36px) */
        .toolbox-bar {
            height: 36px; background-color: #1a1b1f; display: flex;
            align-items: center; padding: 0 14px; border-top: 1px solid var(--border-color);
            gap: 16px; font-size: 11px;
        }
        .toolbox-title { font-weight: 800; color: var(--accent-amber); display: flex; align-items: center; gap: 6px; }
        .tool-btn {
            background: transparent; border: 1px solid transparent; color: var(--text-muted);
            padding: 4px 10px; border-radius: 4px; cursor: pointer; display: flex;
            align-items: center; gap: 6px; font-size: 11px; font-weight: 600;
        }
        .tool-btn:hover { color: #fff; background: rgba(255,255,255,0.06); }
        .tool-btn.active {
            background: rgba(229, 155, 36, 0.15); border-color: var(--accent-amber); color: var(--accent-amber);
        }

        /* 7. Classic Status Bar (24px) */
        .statusbar {
            height: 24px; background-color: #131417; display: flex;
            align-items: center; padding: 0 10px; border-top: 1px solid var(--border-color);
            font-size: 11px; font-family: var(--font-mono); gap: 12px; color: #888;
        }
        .st-badge { font-weight: 700; color: #555; }
        .st-badge.active { color: var(--accent-amber); }

        #stShortcutCluster {
            display: inline-flex;
            align-items: center;
            gap: 8px;
        }

        .shortcut-badge {
            display: inline-flex;
            align-items: center;
            gap: 4px;
            padding: 1px 6px;
            border-radius: 3px;
            font-size: 10px;
            font-family: var(--font-mono);
            color: #666;
            background: rgba(255, 255, 255, 0.04);
            border: 1px solid rgba(255, 255, 255, 0.08);
            cursor: default;
            transition: all 0.2s ease;
            user-select: none;
        }

        .shortcut-badge .shortcut-key {
            color: #888;
            font-weight: 700;
        }

        .shortcut-badge.active-save {
            color: #2ecc71;
            background: rgba(46, 204, 113, 0.15);
            border-color: rgba(46, 204, 113, 0.4);
            cursor: pointer;
            box-shadow: 0 0 8px rgba(46, 204, 113, 0.2);
        }

        .shortcut-badge.active-save .shortcut-key {
            color: #2ecc71;
        }

        .shortcut-badge.active-save:hover {
            background: rgba(46, 204, 113, 0.3);
            border-color: #2ecc71;
        }

        .shortcut-badge.active-esc {
            color: var(--accent-amber);
            background: rgba(229, 155, 36, 0.15);
            border-color: rgba(229, 155, 36, 0.4);
            cursor: pointer;
        }

        .shortcut-badge.active-esc .shortcut-key {
            color: var(--accent-amber);
        }

        .shortcut-badge.active-esc:hover {
            color: #e74c3c;
            background: rgba(231, 76, 60, 0.2);
            border-color: #e74c3c;
        }

        /* 8. Collapsible Toolchain Drawer */
        .toolchain-drawer {
            position: absolute; top: 156px; bottom: 24px; left: 0; right: 0;
            background: #202227; border-top: 2px solid var(--accent-amber);
            box-shadow: 0 -12px 36px rgba(0,0,0,0.95); display: none; flex-direction: column;
            z-index: 2000;
        }
        .toolchain-drawer.open { display: flex; }
        .drawer-header {
            height: 36px; background: #17181c; display: flex; justify-content: space-between;
            align-items: center; padding: 0 16px; border-bottom: 1px solid var(--border-color);
            font-size: 12px; font-weight: 700; color: var(--accent-amber);
        }
        .drawer-body { flex: 1; display: flex; overflow: hidden; padding: 12px; gap: 16px; }

        .modal-overlay {
            position: fixed; top: 0; left: 0; right: 0; bottom: 0;
            background: rgba(0,0,0,0.65); backdrop-filter: blur(4px);
            display: none; justify-content: center; align-items: center; z-index: 10000;
        }
        .modal-card {
            background: #202227; border: 1px solid var(--accent-amber);
            border-radius: 8px; box-shadow: 0 16px 36px rgba(0,0,0,0.85);
            display: flex; flex-direction: column; width: 620px; height: 440px; overflow: hidden;
        }
        .explorer-row {
            display: flex; align-items: center; gap: 8px; padding: 6px 12px;
            border-radius: 4px; cursor: pointer; font-size: 12px; font-family: var(--font-mono);
        }
        .explorer-row:hover { background: rgba(255,255,255,0.05); }
        .explorer-row.selected { background: rgba(229, 155, 36, 0.2); color: #fff; font-weight: 700; }

        @media screen and (max-width: 1024px) {
            .toolchain-drawer { top: 80px; }
        }

        @media screen and (max-width: 600px) {
            .header-shell { height: auto; flex-direction: column; align-items: stretch; padding: 8px 10px; gap: 8px; }
            .ebf-anchor-card { width: 100%; height: 48px; }
            .slot-ribbon { width: 100%; height: 54px; }
            .slot-card { width: 110px; height: 48px; padding: 4px 6px; }
            .smart-seek-bar { height: auto; flex-wrap: wrap; padding: 8px 10px; }
            .seek-input { max-width: 100%; }
            .frozen-act { width: 44px; }
            .frozen-num { width: 38px; left: 44px; }
            .frozen-zap { left: 82px; }
            .toolchain-drawer { top: 0; bottom: 0; border-top: none; z-index: 3000; }
            .drawer-body { flex-direction: column; padding: 8px; gap: 10px; overflow-y: auto; }
            .modal-card { width: 95vw !important; height: 85vh !important; }
        }

        .toast-container {
            position: fixed; top: 48px; right: 20px; display: flex; flex-direction: column;
            gap: 10px; z-index: 100000; pointer-events: none;
        }
        .toast-panel {
            min-width: 340px; max-width: 480px; background: #1e2025; border-radius: 6px;
            box-shadow: 0 12px 32px rgba(0, 0, 0, 0.75); padding: 12px 16px; display: flex;
            align-items: flex-start; gap: 12px; pointer-events: auto; transform: translateX(120%);
            opacity: 0; transition: transform 0.3s cubic-bezier(0.16, 1, 0.3, 1), opacity 0.3s ease;
            border-left: 4px solid var(--accent-amber); border-top: 1px solid rgba(255, 255, 255, 0.08);
            border-right: 1px solid rgba(255, 255, 255, 0.08); border-bottom: 1px solid rgba(255, 255, 255, 0.08);
        }
        .toast-panel.show { transform: translateX(0); opacity: 1; }
        .toast-panel.warning { border-left-color: var(--accent-amber); }
        .toast-panel.error { border-left-color: var(--accent-red); }
        .toast-panel.info { border-left-color: #3498db; }
        .toast-icon { font-size: 18px; line-height: 1.2; }
        .toast-content { flex: 1; display: flex; flex-direction: column; gap: 4px; }
        .toast-title { font-size: 12px; font-weight: 700; color: #fff; letter-spacing: 0.5px; }
        .toast-panel.warning .toast-title { color: var(--accent-amber); }
        .toast-panel.error .toast-title { color: var(--accent-red); }
        .toast-message { font-size: 11px; color: #bbb; line-height: 1.5; word-break: break-all; font-family: var(--font-ui); }
        .toast-close { cursor: pointer; color: #777; font-size: 14px; line-height: 1; padding: 2px; }
        .toast-close:hover { color: #fff; }
    </style>
</head>
<body>

    <div class="toast-container" id="toastContainer"></div>

    <div id="ffiCrashBar" style="<?php echo $ffiInitError ? 'display:flex;' : 'display:none;'; ?> position:fixed; top:0; left:0; right:0; height:40px; background:#b71c1c; color:#fff; z-index:99999; align-items:center; padding:0 16px; font-size:12px; font-weight:700; box-shadow:0 4px 16px rgba(0,0,0,0.8); gap:12px; border-bottom:1px solid #ff5252;">
        <span style="font-size:16px;">🚨</span>
        <span style="letter-spacing:0.5px;">[C-CORE FFI FAILURE]:</span>
        <span id="ffiCrashMsg" style="font-family:var(--font-mono); font-weight:normal; flex:1; overflow:hidden; text-overflow:ellipsis; white-space:nowrap;">
            <?php echo htmlspecialchars($ffiInitError ?? ''); ?>
        </span>
        <button onclick="location.reload()" style="background:#fff; color:#b71c1c; border:none; padding:4px 12px; font-size:11px; font-weight:800; border-radius:4px; cursor:pointer;">Press F5 to Reload</button>
    </div>

    <div id="ffiLockdownOverlay" style="<?php echo $ffiInitError ? 'display:flex;' : 'display:none;'; ?> position:fixed; top:40px; left:0; right:0; bottom:0; background:rgba(10, 11, 14, 0.88); backdrop-filter:blur(6px); z-index:99998; flex-direction:column; align-items:center; justify-content:center; gap:16px;">
        <div style="font-size:54px; opacity:0.6;">🔒</div>
        <div style="font-size:16px; font-weight:800; color:#ff5252; letter-spacing:0.5px;">WorkArea Locked Down</div>
        <div style="font-size:12px; color:#aaa; max-width:540px; text-align:center; line-height:1.6;">
            The underlying C-Core engine (<code>ez_dbengine.so</code> / <code>.dll</code>) failed to load via PHP FFI.<br>
            All table I/O, EDX navigation, and schema operations are strictly disabled to prevent memory corruption.<br>
            Please verify shared library paths and permissions, then press <strong>F5</strong> to retry.
        </div>
    </div>

    <!-- 1. Top MenuBar (36px) -->
    <div class="top-menubar">
        <div class="menu-title-logo"><span style="color:var(--accent-amber);">🪙</span> ezDBUtility</div>
        
        <div class="dropdown-menu">
            <button class="menu-btn">File</button>
            <div class="dropdown-content">
                <div class="dropdown-item" onclick="handleNewSchema()"><span>New Table</span><span class="item-key">Ctrl+N</span></div>
                <div class="dropdown-item" onclick="openFileExplorer()"><span>Open EBF</span><span class="item-key">Ctrl+O</span></div>
                <div class="dropdown-item" onclick="saveCurrentTab()"><span>Save</span><span class="item-key">Ctrl+S</span></div>
                <div class="dropdown-item" onclick="saveAllTabs()"><span>Save All</span><span class="item-key">Ctrl+Alt+S</span></div>
                <div class="dropdown-item" onclick="closeCurrentTab()"><span>Close EBF</span><span class="item-key">Ctrl+F4</span></div>
                <div class="dropdown-item" onclick="closeAllTabs()"><span>Close All EBF</span><span class="item-key">Ctrl+Alt+F4</span></div>
                <div class="dropdown-divider"></div>
                <div class="dropdown-item" onclick="toggleDrawer('relation')"><span>Save Relation</span></div>
                <div class="dropdown-item" onclick="toggleDrawer('relation')"><span>Load Relation</span></div>
                <div class="dropdown-divider"></div>
                <div class="dropdown-item" onclick="alert('Pack Database Triggered')"><span>Pack DB</span></div>
            </div>
        </div>

        <div class="dropdown-menu">
            <button class="menu-btn">Edit</button>
            <div class="dropdown-content">
                <div class="dropdown-item" onclick="activateLocate()"><span>Find Keyword</span><span class="item-key">Ctrl+F</span></div>
                <div class="dropdown-item" onclick="openModal('#goToRowModal')"><span>Go To Row</span><span class="item-key">Ctrl+G</span></div>
                <div class="dropdown-divider"></div>
                <div id="menuIndexSlotContainer"></div>
                <div class="dropdown-divider"></div>
                <div class="dropdown-item" onclick="toggleDeleteActive()"><span>Delete Toggle</span><span class="item-key">Delete</span></div>
            </div>
        </div>

        <div class="dropdown-menu">
            <button class="menu-btn">Tools</button>
            <div class="dropdown-content">
                <div class="dropdown-item" onclick="toggleDrawer('schema')"><span>Schema Designer</span></div>
                <div class="dropdown-item" onclick="toggleDrawer('relation')"><span>Relation Studio</span></div>
                <div class="dropdown-divider"></div>
                <div class="dropdown-item" onclick="openModal('#aboutModal')"><span>About</span></div>
            </div>
        </div>
    </div>

    <!-- 2. WorkArea Multi-Tab Bar (TabBar: 32px) -->
    <div class="workarea-tabbar" id="tabBar"></div>

    <!-- 3. Header Shell (88px) -->
    <div class="header-shell">
        <div class="ebf-anchor-card" onclick="openFileExplorer()">
            <span class="anchor-icon">📁</span>
            <div>
                <div class="anchor-text-sub">EBF Anchor</div>
                <div class="anchor-text-name" id="anchorFileName">No Table Ope...</div>
            </div>
        </div>
        <div class="slot-ribbon" id="slotRibbon">
            <div style="font-size: 11px; color: #555; margin-left: 10px;" id="noEdxHint">No EDX Index Attached</div>
        </div>
    </div>

    <!-- 4. Smart Seek Bar (48px) -->
    <div class="smart-seek-bar">
        <span class="seek-label" id="seekLabel">🔍 Locate:</span>
        <input type="text" class="seek-input" id="seekInput" placeholder="Enter search keyword (Ctrl+F to focus, F3 to seek)..." />
        <button class="btn-seek" id="btnSeek" onclick="executeSeek()">➔ Locate (F3)</button>
    </div>

    <!-- 5. Virtualized DataGrid Workplace -->
    <div class="datagrid-container" id="gridContainer" tabindex="0" onscroll="onGridScroll()">
        <div class="empty-placeholder" id="emptyPlaceholder">
            <div style="font-size: 48px; opacity: 0.3;">📂</div>
            <div style="font-size: 14px; font-weight: 600;">No dataset loaded in active WorkArea</div>
        </div>
        
        <div class="datagrid-virtual-scroller" id="virtualScroller" style="display: none;">
            <table id="dataTable">
                <thead id="tableHeader"></thead>
                <tbody id="tableBody"></tbody>
            </table>
        </div>
    </div>

    <!-- 6. Toolchain Drawer -->
    <div class="toolchain-drawer" id="toolchainDrawer">
        <div class="drawer-header">
            <span id="drawerTitle">WORKBENCH</span>
            <span style="cursor: pointer;" onclick="closeDrawer()">✕ Close</span>
        </div>
        <div class="drawer-body">
            <?php include __DIR__ . '/widget/schema_designer.php'; ?>
            <?php include __DIR__ . '/widget/relation_studio.php'; ?>
        </div>
    </div>

    <!-- 7. Bottom TOOLBOX Navigation Bar (36px) -->
    <div class="toolbox-bar" id="toolboxBar">
        <div class="toolbox-title"><span>🛠️</span> TOOLBOX:</div>
        <button class="tool-btn" id="btnRelToggle" onclick="toggleDrawer('relation')">
            <span>🔗</span> Build Relation (Studio) ⌃
        </button>
        <button class="tool-btn" id="btnSchemaToggle" onclick="toggleDrawer('schema')">
            <span>📐</span> Maintain Schema ⌃
        </button>
    </div>

    <!-- 8. Classic Status Bar (24px) -->
    <div class="statusbar">
        <span id="stFile">READY</span>
        <span id="stSeparator" style="display:none;">|</span>
        <span id="stRec" style="display:none;">REC: 0 / 0</span>
        <span class="st-badge" id="stBof" style="display:none;">BOF</span>
        <span class="st-badge" id="stEof" style="display:none;">EOF</span>
        <span id="stMode" style="display:none; color: var(--accent-green); font-weight: 700;">MODE: Locate</span>
        <span id="stDel" style="display:none;">DEL: 0</span>

        <!-- Dynamic Shortcut Key Indicator Badges -->
        <span id="stShortcutCluster" style="display:none; margin-left:14px; gap:8px; align-items:center;">
            <span class="shortcut-badge" id="badgeSave" onclick="saveCurrentTab()" title="Click or press Ctrl+S to commit row">
                <span class="shortcut-key">Ctrl+S</span> Save
            </span>
            <span class="shortcut-badge" id="badgeEsc" onclick="triggerEscRevert()" title="Click or press Esc to revert row">
                <span class="shortcut-key">ESC</span> Revert
            </span>
        </span>

        <span style="margin-left: auto; color: var(--accent-amber); font-weight: 700;">R/W</span>
    </div>

    <!-- Server File Explorer Modal Dialog -->
    <div class="modal-overlay" id="fileExplorerModal">
        <div class="modal-card">
            <div style="padding: 10px 14px; background: #17181c; font-weight: 700; font-size: 12px; display: flex; justify-content: space-between; border-bottom: 1px solid var(--border-color);">
                <span>📁 Server File Explorer (Select .ebf)</span>
                <span style="cursor: pointer;" onclick="closeModal('#fileExplorerModal')">✕</span>
            </div>
            <div style="padding: 6px 12px; background: #121316; display: flex; gap: 8px; border-bottom: 1px solid var(--border-color);">
                <input type="text" id="expCurrentPath" readonly style="flex:1; background:transparent; border:none; color:#888; font-family:var(--font-mono); font-size:11px;" />
                <button onclick="explorerUp()" style="padding:2px 8px; background:var(--card-color); border:1px solid #444; color:#fff; cursor:pointer; border-radius: 2px;">⬆ Up</button>
            </div>
            <div style="flex: 1; overflow-y: auto; padding: 6px;" id="explorerList"></div>
            <div style="padding: 8px 12px; background: #17181c; display: flex; justify-content: flex-end; gap: 8px; border-top: 1px solid var(--border-color);">
                <button onclick="closeModal('#fileExplorerModal')" style="padding:4px 10px; background:transparent; border:1px solid #555; color:#aaa; cursor:pointer;">Cancel</button>
                <button id="btnExpConfirm" onclick="confirmOpenExplorer()" style="padding:4px 14px; background:var(--accent-amber); border:none; color:#17181c; font-weight:700; cursor:pointer;" disabled>Open EBF</button>
            </div>
        </div>
    </div>

    <!-- Go To Row Modal Dialog -->
    <div class="modal-overlay" id="goToRowModal">
        <div class="modal-card" style="width: 320px; height: 160px;">
            <div style="padding: 10px 14px; background: #17181c; font-weight: 700; font-size: 12px; border-bottom: 1px solid var(--border-color);">Go To Row</div>
            <div style="padding: 16px;">
                <input type="number" id="inputGoTo" min="1" style="width:100%; height:32px; background:#000; border:1px solid var(--accent-amber); color:#fff; padding:0 8px; font-family:var(--font-mono); border-radius: 4px;" />
            </div>
            <div style="padding: 8px 14px; background: #17181c; display: flex; justify-content: flex-end; gap: 8px; border-top: 1px solid var(--border-color);">
                <button onclick="closeModal('#goToRowModal')" style="background:transparent; border:none; color:#aaa; cursor:pointer;">Cancel</button>
                <button onclick="executeGoTo()" style="background:var(--accent-amber); border:none; color:#17181c; font-weight:700; padding:4px 12px; cursor:pointer; border-radius: 4px;">Jump</button>
            </div>
        </div>
    </div>

    <!-- About Modal Dialog -->
    <div class="modal-overlay" id="aboutModal">
        <div class="modal-card" style="width: 380px; height: 200px;">
            <div style="padding: 10px 14px; background: #17181c; font-weight: 700; font-size: 12px; border-bottom: 1px solid var(--border-color);">About ezDBUtility</div>
            <div style="padding: 16px; font-size: 12px; line-height: 1.6; color: #ccc;">
                <strong>ezDBUtility Web Workstation 2.0</strong><br>
                Craftsman Precision Data Engine Suite.<br>
                Backend: PHP 8.3 FFI + ez_dbengine C-Core.<br>
                UI: Virtualized On-Demand Chunk Buffer Architecture.
            </div>
            <div style="padding: 8px 14px; background: #17181c; display: flex; justify-content: flex-end; border-top: 1px solid var(--border-color);">
                <button onclick="closeModal('#aboutModal')" style="background:var(--accent-amber); border:none; color:#17181c; font-weight:700; padding:4px 14px; cursor:pointer; border-radius: 4px;">OK</button>
            </div>
        </div>
    </div>

    <!-- Schema Unsaved Changes Prompt Modal -->
    <div class="modal-overlay" id="schemaDirtyModal" style="display:none; z-index:11000;">
        <div class="modal-card" style="width: 420px; height: 180px;">
            <div style="padding: 10px 14px; background: #17181c; font-weight: 700; font-size: 12px; color: var(--accent-amber); border-bottom: 1px solid var(--border-color); display: flex; align-items: center; gap: 8px;">
                <span>⚠️</span> Unsaved Schema Changes
            </div>
            <div style="padding: 16px; font-size: 12px; line-height: 1.6; color: #ccc;">
                You have unsaved changes in the Schema Designer.<br>
                Do you want to save the changes to EBF before closing?
            </div>
            <div style="padding: 10px 14px; background: #17181c; display: flex; justify-content: flex-end; gap: 8px; border-top: 1px solid var(--border-color);">
                <button onclick="closeModal('#schemaDirtyModal')" style="padding: 4px 12px; background: transparent; border: 1px solid #555; color: #aaa; cursor: pointer; border-radius: 4px; font-size: 11px;">
                    Cancel
                </button>
                <button onclick="discardSchemaAndClose()" style="padding: 4px 12px; background: #c0392b; border: none; color: #fff; font-weight: 700; cursor: pointer; border-radius: 4px; font-size: 11px;">
                    Discard
                </button>
                <button onclick="saveAndCloseSchema()" style="padding: 4px 14px; background: var(--accent-amber); border: none; color: #17181c; font-weight: 700; cursor: pointer; border-radius: 4px; font-size: 11px;">
                    Save EBF
                </button>
            </div>
        </div>
    </div>

    <!-- JavaScript Driver Core -->
    <script>
    
    function showToast(title, message, type = 'info', duration = 4500) {
        const container = document.getElementById('toastContainer');
        if (!container) return;

        const icons = {
            info: 'ℹ️',
            warning: '⚠️',
            error: '🚨'
        };

        const panel = document.createElement('div');
        panel.className = `toast-panel ${type}`;
        panel.innerHTML = `
            <span class="toast-icon">${icons[type] || '🔔'}</span>
            <div class="toast-content">
                <span class="toast-title">${title}</span>
                <span class="toast-message">${message}</span>
            </div>
            <span class="toast-close" onclick="this.closest('.toast-panel').remove()">✕</span>
        `;

        container.appendChild(panel);

        requestAnimationFrame(() => {
            panel.classList.add('show');
        });

        if (duration > 0) {
            setTimeout(() => {
                panel.classList.remove('show');
                setTimeout(() => panel.remove(), 320);
            }, duration);
        }
    }
    
    function postApi(action, data, cb) {
        const fd = new FormData();
        for (let k in data) fd.append(k, data[k]);
        fetch('?api=' + action, { method: 'POST', body: fd })
            .then(async r => {
                const text = await r.text();
                try {
                    return JSON.parse(text);
                } catch (e) {
                    console.error('[API Server Output Error]:', text);
                    throw e;
                }
            })
            .then(cb)
            .catch(err => console.error('API Error:', err));
    }

    // -------------------------------------------------------------
    // Global Workplace & Virtualized Chunk Buffer State
    // -------------------------------------------------------------
    const kRowHeight = 36.0;
    const kChunkSize = 200;
    const kMaxCacheChunks = 10;

    const isFfiAvailable = <?php echo ($ffiInitError === null) ? 'true' : 'false'; ?>;

    let openedTabs = [];
    let currentPath = '';
    let currentFields = [];
    let currentTags = [];
    let currentTagId = 0;
    let totalRecords = 0;

    let selectedRowIdx = 0;
    let selectedColIdx = 0;
    let activeTool = null;
    let relJoinMode = 0;

    let mapRowCache = new Map();
    let setLoadingChunks = new Set();
    let dirtyRowsMap = new Map();

    function revertRow(recno) {
        if (dirtyRowsMap.has(recno.toString())) {
            dirtyRowsMap.delete(recno.toString());
            clearDataBuffer();
            renderVisibleWindow();
            updateUnsavedStatus();
            showToast('Reverted', `Row #${recno} changes discarded.`, 'info', 1500);
        }
    }

    function clearDataBuffer() {
        mapRowCache.clear();
        setLoadingChunks.clear();
    }

    // =========================================================================
    // 1. Open EBF File & Dynamic Component Expansion
    // =========================================================================
    function openEbf(path, targetSlot = null) {
        postApi('open', { path: path }, function(res) {
            if (res.status === 'success') {
                currentPath = path;
                currentFields = res.fields;
                currentTags = res.tags;
                totalRecords = res.total_records;
                selectedRowIdx = 0;

                const fname = path.split(/[\/\\]/).pop();
                if (!openedTabs.includes(path)) openedTabs.push(path);
                renderTabs();

                const setDisplay = (id, val) => {
                    const el = document.getElementById(id);
                    if (el) el.style.display = val;
                };

                setDisplay('tabBar', 'flex');
                setDisplay('toolboxBar', 'flex');
                setDisplay('emptyPlaceholder', 'none');
                setDisplay('virtualScroller', 'block');
                setDisplay('noEdxHint', 'none');
                updateCommandEnablement(true);

                document.getElementById('anchorFileName').innerText = fname;
                document.getElementById('stFile').innerText = 'FILE: ' + fname;
                document.getElementById('stRec').innerText = `REC: 1 / ${totalRecords}`;
                document.getElementById('stDel').innerText = `DEL: ${res.deleted_count}`;
                
                ['stSeparator', 'stRec', 'stBof', 'stEof', 'stMode', 'stDel'].forEach(id => {
                    document.getElementById(id).style.display = 'inline-block';
                });

                const elSchemaPath = document.getElementById('txtSchemaEbfPath');
                if (elSchemaPath) {
                    elSchemaPath.value = path;
                }

                renderSlotRibbon(res.tags);
                updateIndexSlotMenu();
                renderTableHeaders(res.fields);
                clearDataBuffer();

                let activeSlotToRestore = 0;
                const desiredSlot = (targetSlot !== null) ? targetSlot : currentTagId;
                if (desiredSlot !== 0) {
                    const isStillAvailable = res.tags.some(t => t.slot === desiredSlot);
                    if (isStillAvailable) {
                        activeSlotToRestore = desiredSlot;
                    }
                }

                switchSlot(activeSlotToRestore);

                const scCluster = document.getElementById('stShortcutCluster');
                if (scCluster) scCluster.style.display = 'inline-flex';
                updateUnsavedStatus();

                if (res.warning) {
                    showToast('Index Mount Notice', res.warning, 'warning', 6000);
                }
            } else {
                showToast('Open Failed', res.message || 'Unable to access specified EBF file', 'error', 5000);
            }
        });
    }

    function renderTabs() {
        const bar = document.getElementById('tabBar');
        bar.innerHTML = '';
        openedTabs.forEach(t => {
            const fname = t.split(/[\/\\]/).pop();
            const isActive = (t === currentPath);
            const div = document.createElement('div');
            div.className = 'tab-item' + (isActive ? ' active' : '');
            div.innerHTML = `<span>📊 ${fname}</span><span class="close-btn" onclick="closeTab('${t}', event)">✕</span>`;
            div.onclick = () => openEbf(t);
            bar.appendChild(div);
        });
    }

    function closeTab(path, e) {
        if (e) e.stopPropagation();
        openedTabs = openedTabs.filter(p => p !== path);
        if (currentPath === path) {
            currentPath = openedTabs[0] || '';
            if (currentPath) {
                openEbf(currentPath);
            } else {
                // Clean up to completely idle state (Figure 3)
                resetWorkAreaToIdle();
            }
        } else {
            renderTabs();
        }
    }

    function closeCurrentTab() { if (currentPath) closeTab(currentPath); }

    function closeAllTabs() {
        openedTabs = [];
        currentPath = '';
        resetWorkAreaToIdle();
    }

    // Unified helper to reset UI strictly to Figure 3 idle state
    function resetWorkAreaToIdle() {
        currentPath = '';
        currentFields = [];
        currentTags = [];
        currentTagId = 0;
        totalRecords = 0;

        document.getElementById('tabBar').style.display = 'none';
        document.getElementById('toolboxBar').style.display = 'none';
        document.getElementById('emptyPlaceholder').style.display = 'flex';
        document.getElementById('virtualScroller').style.display = 'none';
        document.getElementById('anchorFileName').innerText = 'No Table Ope...';
        document.getElementById('slotRibbon').innerHTML = '<div style="font-size: 11px; color: #555; margin-left: 10px;">No EDX Index Attached</div>';
        document.getElementById('stFile').innerText = 'READY';

        ['stSeparator', 'stRec', 'stBof', 'stEof', 'stMode', 'stDel'].forEach(id => {
            const el = document.getElementById(id);
            if (el) el.style.display = 'none';
        });

        closeDrawer();
        clearDataBuffer();
        updateIndexSlotMenu();
        updateCommandEnablement(false);

        const scCluster = document.getElementById('stShortcutCluster');
        if (scCluster) scCluster.style.display = 'none';
    }

    // =========================================================================
    // 2. EDX Active Slots Ribbon & Index Order Switching
    // =========================================================================
    function renderSlotRibbon(tags) {
        const ribbon = document.getElementById('slotRibbon');
        ribbon.innerHTML = '';

        // Guard: If no EBF is actively loaded, display default idle placeholder
        if (!currentPath) {
            ribbon.innerHTML = '<div style="font-size: 11px; color: #555; margin-left: 10px;">No EDX Index Attached</div>';
            return;
        }

        // 1. Natural Physical Track (Only render when an active EBF is mounted)
        const natCard = document.createElement('div');
        natCard.className = `slot-card ${currentTagId === 0 ? 'active' : ''}`;
        natCard.onclick = () => switchSlot(0);
        natCard.innerHTML = `<div class="slot-card-header"><span>Natural</span><span>★</span></div><div class="slot-card-expr">Physical Track</div>`;
        ribbon.appendChild(natCard);

        // 2. Render Active Mounted Tags
        if (tags && tags.length > 0) {
            tags.forEach(tg => {
                const slotNum = tg.slot;
                const card = document.createElement('div');
                card.className = `slot-card ${currentTagId === slotNum ? 'active' : ''}`;
                card.onclick = () => switchSlot(slotNum);
                card.innerHTML = `
                    <div class="slot-card-header"><span>Alt+${slotNum}</span><span>🔑</span></div>
                    <div class="slot-card-expr">${tg.name} (${tg.expression})</div>
                `;
                ribbon.appendChild(card);
            });
        }
    }

    function switchSlot(slot) {
        if (slot !== 0) {
            const isTagAvailable = currentTags.some(t => t.slot === slot);
            if (!isTagAvailable) return;
        }

        if (slot === currentTagId && slot !== 0) {
            slot = 0;
        }
        currentTagId = slot;

        document.querySelectorAll('.slot-card').forEach(el => {
            const isMatch = (slot === 0 && el.innerText.includes('Natural')) ||
                            el.innerText.includes(`Alt+${slot}`);
            el.classList.toggle('active', isMatch);
        });

        const modeText = (slot === 0) ? 'Locate' : `Seek [${slot}]`;
        document.getElementById('stMode').innerText = 'MODE: ' + modeText;

        const seekBtn = document.getElementById('btnSeek');
        if (slot === 0) {
            document.getElementById('seekLabel').innerText = '🔍 Locate:';
            document.getElementById('seekLabel').style.color = 'var(--accent-green)';
            seekBtn.innerText = '➔ Locate (F3)';
            seekBtn.classList.remove('seek-mode');
        } else {
            document.getElementById('seekLabel').innerText = `🔍 Seek [${slot}]:`;
            document.getElementById('seekLabel').style.color = 'var(--accent-amber)';
            seekBtn.innerText = '➔ SEEK (F3)';
            seekBtn.classList.add('seek-mode');
        }

        clearDataBuffer();
        selectedRowIdx = 0;
        document.getElementById('gridContainer').scrollTop = 0;
        initVirtualScroller();
    }

    // =========================================================================
    // 3. Virtualized DataGrid Engine
    // =========================================================================
    function renderTableHeaders(fields) {
        let html = `<tr>
            <th class="frozen-act">Actions</th>
            <th class="frozen-num">#</th>
            <th class="frozen-zap">*</th>
        `;
        fields.forEach(f => {
            const fName = isObject(f) ? f.name : f;
            html += `<th>${fName}</th>`;
        });
        html += '</tr>';
        document.getElementById('tableHeader').innerHTML = html;
    }

    function isObject(val) {
        return val !== null && typeof val === 'object';
    }

    function initVirtualScroller() {
        const scroller = document.getElementById('virtualScroller');
        const totalHeight = totalRecords * kRowHeight;
        scroller.style.height = `${Math.max(totalHeight, 100)}px`;
        renderVisibleWindow();
    }

    function onGridScroll() {
        renderVisibleWindow();
    }

    function renderVisibleWindow() {
        if (totalRecords <= 0) return;

        const container = document.getElementById('gridContainer');
        const scrollTop = container.scrollTop;
        const viewportHeight = container.clientHeight || 500;

        let startIdx = Math.floor(scrollTop / kRowHeight) - 5;
        let endIdx = Math.ceil((scrollTop + viewportHeight) / kRowHeight) + 5;

        startIdx = Math.max(0, startIdx);
        endIdx = Math.min(totalRecords - 1, endIdx);

        ensureRowBuffered(startIdx);
        ensureRowBuffered(endIdx);
        triggerDirectionalPreload(startIdx, endIdx);

        const tbody = document.getElementById('tableBody');
        tbody.innerHTML = '';

        const topSpacerHeight = startIdx * kRowHeight;
        if (topSpacerHeight > 0) {
            const trTop = document.createElement('tr');
            trTop.style.height = `${topSpacerHeight}px`;
            trTop.innerHTML = `<td colspan="${currentFields.length + 3}" style="padding:0; border:none; background:transparent;"></td>`;
            tbody.appendChild(trTop);
        }

        for (let i = startIdx; i <= endIdx; i++) {
            const rowData = mapRowCache.get(i);
            const tr = document.createElement('tr');
            tr.style.height = `${kRowHeight}px`;
            tr.setAttribute('data-idx', i);

            if (i === selectedRowIdx) tr.classList.add('selected');
            tr.classList.add(i % 2 === 0 ? 'even-row' : 'odd-row');

            if (rowData) {
                if (rowData.is_deleted) tr.classList.add('is-deleted');
                tr.setAttribute('data-recno', rowData.recno);

                let colsHtml = `
                    <td class="frozen-act">
                        <span style="color:#2ecc71; cursor:pointer;" onclick="commitRow(this)">✔</span>
                        <span style="color:#e74c3c; cursor:pointer; margin-left:8px;" onclick="toggleDel(${rowData.recno})">🗑</span>
                    </td>
                    <td class="frozen-num">${rowData.recno}</td>
                    <td class="frozen-zap">${rowData.is_deleted ? '*' : ''}</td>
                `;

                currentFields.forEach((f, colIdx) => {
                    const fName = isObject(f) ? f.name : f;
                    const isFocused = (i === selectedRowIdx && colIdx === selectedColIdx);
                    const focusedClass = isFocused ? 'cell-focused' : '';
                    colsHtml += `<td class="${focusedClass}" onclick="selectCell(this, ${i}, ${colIdx})" ondblclick="editCell(this)">${rowData.data[fName] || ''}</td>`;
                });

                tr.innerHTML = colsHtml;
            } else {
                tr.innerHTML = `
                    <td class="frozen-act">-</td>
                    <td class="frozen-num">${i + 1}</td>
                    <td class="frozen-zap"></td>
                    <td colspan="${currentFields.length}" style="color:#555;">Loading chunk...</td>
                `;
            }

            tr.onclick = () => selectRowIndex(i);
            tbody.appendChild(tr);
        }

        const bottomSpacerHeight = (totalRecords - 1 - endIdx) * kRowHeight;
        if (bottomSpacerHeight > 0) {
            const trBottom = document.createElement('tr');
            trBottom.style.height = `${bottomSpacerHeight}px`;
            trBottom.innerHTML = `<td colspan="${currentFields.length + 3}" style="padding:0; border:none; background:transparent;"></td>`;
            tbody.appendChild(trBottom);
        }
    }

    function triggerDirectionalPreload(startIdx, endIdx) {
        const currentChunk = Math.floor(startIdx / kChunkSize);
        if ((currentChunk + 1) * kChunkSize < totalRecords) {
            ensureChunkBuffered(currentChunk + 1);
        }
        if (currentChunk > 0) {
            ensureChunkBuffered(currentChunk - 1);
        }
    }

    function ensureRowBuffered(targetIndex) {
        if (targetIndex < 0 || targetIndex >= totalRecords) return;
        if (mapRowCache.has(targetIndex)) return;
        const chunkId = Math.floor(targetIndex / kChunkSize);
        ensureChunkBuffered(chunkId);
    }

    function ensureChunkBuffered(chunkId) {
        if (chunkId < 0 || chunkId * kChunkSize >= totalRecords) return;
        if (setLoadingChunks.has(chunkId)) return;

        const sampleOffset = chunkId * kChunkSize;
        if (mapRowCache.has(sampleOffset)) return;

        setLoadingChunks.add(chunkId);
        postApi('fetch_rows', {
            path: currentPath,
            offset: sampleOffset,
            limit: kChunkSize,
            tag_id: currentTagId
        }, function(res) {
            setLoadingChunks.delete(chunkId);
            if (res.status === 'success') {
                if (mapRowCache.size >= kChunkSize * kMaxCacheChunks) {
                    pruneDistantChunks(chunkId);
                }

                if (res.rows && res.rows.length > 0) {
                    res.rows.forEach((r, idx) => {
                        mapRowCache.set(sampleOffset + idx, r);
                    });
                }

                renderVisibleWindow();
            }
        });
    }

    function pruneDistantChunks(activeChunkId) {
        const chunkKeys = new Set();
        for (let idx of mapRowCache.keys()) {
            chunkKeys.add(Math.floor(idx / kChunkSize));
        }

        for (let cid of chunkKeys) {
            if (Math.abs(cid - activeChunkId) > 4) {
                for (let i = 0; i < kChunkSize; i++) {
                    mapRowCache.delete(cid * kChunkSize + i);
                }
            }
        }
    }

    function selectRowIndex(rowIdx) {
        if (rowIdx < 0 || rowIdx >= totalRecords) return;
        selectedRowIdx = rowIdx;

        ensureRowVisible(rowIdx);

        const rowData = mapRowCache.get(rowIdx);
        document.getElementById('stRec').innerText = `REC: ${rowIdx + 1} / ${totalRecords}`;
        document.getElementById('stBof').classList.toggle('active', rowIdx === 0);
        document.getElementById('stEof').classList.toggle('active', rowIdx === totalRecords - 1);

        renderVisibleWindow();

        if (typeof updateUnsavedStatus === 'function') {
            updateUnsavedStatus();
        }
    }

    function selectCell(td, rowIdx, colIdx) {
        selectedRowIdx = rowIdx;
        selectedColIdx = colIdx;
        renderVisibleWindow();
    }

    function ensureRowVisible(rowIdx) {
        const container = document.getElementById('gridContainer');
        if (!container) return;

        const kHeaderHeight = 36.0;
        const kBottomPadding = 36.0;
        const targetY = rowIdx * kRowHeight;
        const currentScrollTop = container.scrollTop;
        const viewportHeight = container.clientHeight;

        if (targetY < currentScrollTop) {
            container.scrollTop = targetY;
        } else if (targetY + kRowHeight + kBottomPadding > currentScrollTop + viewportHeight) {
            container.scrollTop = targetY + kRowHeight + kBottomPadding - viewportHeight;
        }
    }

    function editCell(td) {
        if (td.querySelector('input')) return;
        const oldVal = td.innerText.trim();
        const input = document.createElement('input');
        input.value = oldVal;
        input.style.cssText = 'width:100%; height:100%; background:#000; border:2px solid var(--accent-amber); color:#fff; font-family:var(--font-mono); outline:none; font-weight:700;';
        td.innerHTML = '';
        td.appendChild(input);
        input.focus();
        input.select();

        input.onblur = () => td.innerText = input.value.trim();
        input.onkeydown = (e) => {
            if (e.key === 'Enter') input.blur();
            if (e.key === 'Escape') td.innerText = oldVal;
        };
    }

    function commitRow(btn) {
        const tr = btn.closest('tr');
        const recno = tr.getAttribute('data-recno');
        const idx = parseInt(tr.getAttribute('data-idx'));
        const vals = [];
        tr.querySelectorAll('td:not(.frozen-act):not(.frozen-num):not(.frozen-zap)').forEach(td => vals.push(td.innerText.trim()));

        postApi('update_cell', { path: currentPath, row_id: recno, csv_data: vals.join(',') }, function(res) {
            if (res.status === 'success') {
                const rowData = mapRowCache.get(idx);
                if (rowData) {
                    currentFields.forEach((f, i) => {
                        const fName = isObject(f) ? f.name : f;
                        rowData.data[fName] = vals[i];
                    });
                }
                tr.style.background = 'rgba(46, 204, 113, 0.3)';
                setTimeout(() => tr.style.background = '', 400);
            } else {
                alert('Failed to save row: ' + (res.message || 'Unknown error'));
            }
        });
    }

    function toggleDel(recno) {
        postApi('toggle_delete', { path: currentPath, row_id: recno }, function(res) {
            if (res.status === 'success') {
                document.getElementById('stDel').innerText = `DEL: ${res.deleted_count}`;
                clearDataBuffer();
                renderVisibleWindow();
            } else {
                alert('Toggle delete mark failed: ' + (res.message || 'Unknown error'));
            }
        });
    }

    function toggleDeleteActive() {
        const rowData = mapRowCache.get(selectedRowIdx);
        if (rowData) toggleDel(rowData.recno);
    }

    function saveCurrentTab() {
        const tr = document.querySelector(`tr[data-idx="${selectedRowIdx}"]`);
        if (tr) commitRow(tr.querySelector('.frozen-act span'));
    }

    function saveAllTabs() { alert('All Tabs Committed.'); }

    // =========================================================================
    // 4. Smart Seek / Locate Execution Logic
    // =========================================================================
    function activateLocate() { document.getElementById('seekInput').focus(); }

    function executeSeek() {
        if (!currentPath) return;
        const input = document.getElementById('seekInput');
        const keyword = input.value.trim();
        if (!keyword) return;

        if (currentTagId === 0) {
            const fName = (currentFields.length > 0 && selectedColIdx < currentFields.length)
                ? (isObject(currentFields[selectedColIdx]) ? currentFields[selectedColIdx].name : currentFields[selectedColIdx])
                : (isObject(currentFields[0]) ? currentFields[0].name : currentFields[0]);

            postApi('seek_locate', {
                path: currentPath,
                mode: 'locate',
                field_name: fName,
                key: keyword,
                start_rec: selectedRowIdx + 2
            }, function(res) {
                if (res && res.status === 'success') {
                    if (res.found && res.recno > 0) {
                        document.getElementById('stEof').classList.remove('active');
                        jumpToTargetRow(res.recno - 1);
                    } else {
                        document.getElementById('stEof').classList.add('active');
                        showToast('Locate EOF', `Locate reached EOF for [${keyword}] on Field [${fName}].`, 'warning');
                    }
                } else {
                    showToast('Search Error', (res && res.message) ? res.message : 'Unknown server error', 'error');
                }
            });
            return;
        }

        const activeTag = currentTags.find(t => t.slot === currentTagId);
        if (!activeTag) {
            showToast('No Active Tag', `Tag slot [${currentTagId}] is empty or unattached.`, 'warning');
            return;
        }

        postApi('seek_locate', {
            path: currentPath,
            mode: 'seek',
            tag_name: activeTag.name,
            tag_id: currentTagId,
            key: keyword
        }, function(res) {
            if (res && res.status === 'success') {
                if (res.found && res.recno > 0) {
                    document.getElementById('stEof').classList.remove('active');
                    const targetIdx = res.recno - 1;
                    jumpToTargetRow(targetIdx);
                } else {
                    if (res.eof) {
                        document.getElementById('stEof').classList.add('active');
                        showToast('EOF Reached', `Seek reached EOF for [${keyword}] on Tag [${activeTag.name}].`, 'warning');
                    } else {
                        showToast('Not Found', `Seek Not Found: [${keyword}] (Tag: ${activeTag.name})`, 'info');
                    }
                }
            } else {
                showToast('Search Error', (res && res.message) ? res.message : 'Unknown server error', 'error');
            }
        });
    }

    function jumpToTargetRow(targetIdx) {
        if (targetIdx < 0) targetIdx = 0;
        if (targetIdx >= totalRecords) targetIdx = Math.max(0, totalRecords - 1);

        selectRowIndex(targetIdx);

        const container = document.getElementById('gridContainer');
        if (container) {
            const viewportHeight = container.clientHeight || 500;
            const targetY = Math.max(0, (targetIdx * kRowHeight) - (viewportHeight / 2) + (kRowHeight / 2));
            container.scrollTop = targetY;
        }

        ensureRowBuffered(targetIdx);
        renderVisibleWindow();
    }

    // =========================================================================
    // 5. Toolchain Drawer Control & Module Initialization
    // =========================================================================
    function toggleDrawer(tool, isNew = false) {
        const drawer = document.getElementById('toolchainDrawer');
        if (activeTool === tool && !isNew) {
            closeDrawer();
            return;
        }
        activeTool = tool;
        
        const tbBar = document.getElementById('toolboxBar');
        if (tbBar) tbBar.style.display = 'flex';

        drawer.classList.add('open');
        drawer.style.display = 'flex';
        
        const pSchema = document.getElementById('panelSchema');
        const pRelation = document.getElementById('panelRelation');
        
        if (pSchema) pSchema.style.display = (tool === 'schema') ? 'flex' : 'none';
        if (pRelation) pRelation.style.display = (tool === 'relation') ? 'flex' : 'none';

        document.getElementById('btnSchemaToggle').classList.toggle('active', tool === 'schema');
        document.getElementById('btnRelToggle').classList.toggle('active', tool === 'relation');

        if (tool === 'schema' && typeof initSchemaUI === 'function') initSchemaUI(isNew);
        if (tool === 'relation' && typeof initRelationUI === 'function') initRelationUI();
    }

    function updateIndexSlotMenu() {
        const container = document.getElementById('menuIndexSlotContainer');
        if (!container) return;
        container.innerHTML = '';

        // Strict Check: Menu items depend purely on the currently active EBF
        const hasActiveEbf = Boolean(currentPath && openedTabs.includes(currentPath));
        const activeTags = hasActiveEbf ? (currentTags || []) : [];

        for (let i = 1; i <= 8; i++) {
            // Resolve tag exclusively from active EBF's dynamic metadata
            const tg = activeTags.find(t => t.slot === i);
            const isAvailable = Boolean(tg);
            const isSelected = (currentTagId === i);
            
            const div = document.createElement('div');
            div.className = 'dropdown-item' + (!isAvailable ? ' disabled' : '');
            
            if (!isAvailable) {
                div.style.opacity = '0.35';
                div.style.cursor = 'not-allowed';
                div.innerHTML = `<span>Slot [${i}] (Empty)</span><span class="item-key">Alt+${i}</span>`;
            } else {
                div.onclick = () => switchSlot(i);
                const checkMark = isSelected ? '<span style="color:var(--accent-amber); margin-right:6px;">✔</span>' : '';
                div.innerHTML = `<span>${checkMark}${tg.name} [Slot ${i}]</span><span class="item-key">Alt+${i}</span>`;
            }
            container.appendChild(div);
        }
    }

    // =========================================================================
    // SCHEMA DIRTY TRACKING & CLOSE INTERCEPTOR
    // =========================================================================
    let schemaSnapshot = { fields: [], indexes: [] };

    function captureSchemaSnapshot() {
        schemaSnapshot.fields = collectCurrentSchemaFields();
        schemaSnapshot.indexes = collectCurrentSchemaIndexes();
    }

    function collectCurrentSchemaFields() {
        const rows = document.querySelectorAll('#tblSchemaFields tbody tr');
        const list = [];
        rows.forEach(tr => {
            const nameEl = tr.querySelector('.sf-name');
            const typeEl = tr.querySelector('.sf-type');
            const lenEl  = tr.querySelector('.sf-len');
            if (nameEl) {
                list.push({
                    name: nameEl.value.trim().toLowerCase(),
                    type: (typeEl ? typeEl.value : 'C').toUpperCase(),
                    len:  lenEl ? parseInt(lenEl.value) || 10 : 10
                });
            }
        });
        return list;
    }

    function collectCurrentSchemaIndexes() {
        const rows = document.querySelectorAll('#tblSchemaIndexes tbody tr');
        const list = [];
        rows.forEach(tr => {
            const delCb = tr.querySelector('.si-del');
            const isMarkedDelete = delCb ? delCb.checked : false;

            // Ignore rows marked for deletion during dirty snapshot comparison
            if (!isMarkedDelete) {
                const tagEl  = tr.querySelector('.si-tag');
                const exprEl = tr.querySelector('.si-expr');
                const uniqEl = tr.querySelector('.si-unique');
                if (tagEl && tagEl.value.trim() !== '') {
                    list.push({
                        name:   tagEl.value.trim().toLowerCase(),
                        expr:   exprEl ? exprEl.value.trim().toLowerCase() : '',
                        unique: uniqEl ? Boolean(uniqEl.checked) : false
                    });
                }
            }
        });
        return list;
    }

    function isSchemaDirty() {
        if (activeTool !== 'schema') return false;

        const currFields = collectCurrentSchemaFields();
        const currIndexes = collectCurrentSchemaIndexes();

        if (currFields.length !== schemaSnapshot.fields.length) return true;
        for (let i = 0; i < currFields.length; i++) {
            const orig = schemaSnapshot.fields[i];
            const curr = currFields[i];
            if (orig.name.toLowerCase() !== curr.name.toLowerCase() || 
                orig.type.toUpperCase() !== curr.type.toUpperCase() || 
                orig.len !== curr.len) {
                return true;
            }
        }

        if (currIndexes.length !== schemaSnapshot.indexes.length) return true;
        for (let i = 0; i < currIndexes.length; i++) {
            const orig = schemaSnapshot.indexes[i];
            const curr = currIndexes[i];
            if (orig.name.toLowerCase() !== curr.name.toLowerCase() || 
                orig.expr.toLowerCase() !== curr.expr.toLowerCase() || 
                orig.unique !== curr.unique) {
                return true;
            }
        }

        return false;
    }

    function discardSchemaAndClose() {
        closeModal('#schemaDirtyModal');
        forceCloseDrawer();
    }

    function saveAndCloseSchema() {
        closeModal('#schemaDirtyModal');
        saveSchemaWorkflow();
    }

    function closeDrawer() {
        if (activeTool === 'schema' && isSchemaDirty()) {
            openModal('#schemaDirtyModal');
            return;
        }
        forceCloseDrawer();
    }

    function forceCloseDrawer() {
        activeTool = null;
        const drawer = document.getElementById('toolchainDrawer');
        if (drawer) {
            drawer.classList.remove('open');
            drawer.style.display = 'none';
        }

        const btnSchema = document.getElementById('btnSchemaToggle');
        const btnRel = document.getElementById('btnRelToggle');
        if (btnSchema) btnSchema.classList.remove('active');
        if (btnRel) btnRel.classList.remove('active');

        const pSchema = document.getElementById('panelSchema');
        const pRelation = document.getElementById('panelRelation');
        if (pSchema) pSchema.style.display = 'none';
        if (pRelation) pRelation.style.display = 'none';

        const grid = document.getElementById('gridContainer');
        if (grid) grid.focus();
    }    

    // =========================================================================
    // 6. Schema Designer Client Operations
    // =========================================================================
    function handleNewSchema() { toggleDrawer('schema', true); }

    let isSchemaAlterMode = false;

    function initSchemaUI(isNew) {
        isSchemaAlterMode = !isNew && Boolean(currentPath);
        const tbody = document.querySelector('#tblSchemaFields tbody');
        const idxBody = document.querySelector('#tblSchemaIndexes tbody');
        tbody.innerHTML = '';
        idxBody.innerHTML = '';

        if (!isSchemaAlterMode) {
            document.getElementById('lblSchemaTitle').innerText = 'Create New EBF Database Schema';
            document.getElementById('txtSchemaEbfPath').value = '';
            document.getElementById('txtSchemaEbfPath').disabled = false;
            document.getElementById('btnSaveSchema').innerText = '⚡ Generate & Create EBF';

            addSchemaFieldRow('ID', 'I', 4);
            addSchemaIndexRow('TAG_ID', 'ID', true);
        } else {
            document.getElementById('lblSchemaTitle').innerText = 'Modify Existing EBF Schema';
            document.getElementById('txtSchemaEbfPath').value = currentPath;
            document.getElementById('txtSchemaEbfPath').disabled = true;
            document.getElementById('btnSaveSchema').innerText = '💾 Save EBF';

            if (currentFields.length > 0) {
                currentFields.forEach(f => addSchemaFieldRow(f.name, f.type, f.len));
            }
            if (currentTags.length > 0) {
                currentTags.forEach(t => addSchemaIndexRow(t.name, t.expression || t.name, Boolean(t.is_unique)));
            }
        }
        captureSchemaSnapshot();
    }

    function addSchemaFieldRow(name = 'field', type = 'C', len = 10) {
        const tbody = document.querySelector('#tblSchemaFields tbody');
        const idx = tbody.children.length + 1;
        const tr = document.createElement('tr');
        tr.innerHTML = `
            <td>${idx}.</td>
            <td><input type="text" class="sf-name" value="${name}" style="width:100%; background:#000; color:#fff; border:1px solid #444; padding:3px;" /></td>
            <td>
                <select class="sf-type" style="background:#000; color:#fff; border:1px solid #444; width:100%; padding:3px;">
                    <option value="C" ${type==='C'?'selected':''}>C (Text)</option>
                    <option value="N" ${type==='N'?'selected':''}>N (Numeric)</option>
                    <option value="I" ${type==='I'?'selected':''}>I (Integer)</option>
                    <option value="D" ${type==='D'?'selected':''}>D (Date)</option>
                    <option value="L" ${type==='L'?'selected':''}>L (Logical)</option>
                    <option value="B" ${type==='B'?'selected':''}>B (BLOB)</option>
                </select>
            </td>
            <td><input type="number" class="sf-len" value="${len}" style="width:100%; background:#000; color:#fff; border:1px solid #444; padding:3px;" /></td>
            <td style="text-align:center;"><span style="color:red; cursor:pointer;" onclick="this.closest('tr').remove()">🗑</span></td>
        `;
        tbody.appendChild(tr);
    }

    function addSchemaIndexRow(tag = 'idx_tag', expr = 'field', unique = false) {
        const tbody = document.querySelector('#tblSchemaIndexes tbody');
        const idx = tbody.children.length + 1;
        const tr = document.createElement('tr');
        tr.innerHTML = `
            <td>Tag ${idx}.</td>
            <td><input type="text" class="si-tag" value="${tag}" style="width:100%; background:#000; color:#fff; border:1px solid #444; padding:3px;" /></td>
            <td><input type="text" class="si-expr" value="${expr}" style="width:100%; background:#000; color:#fff; border:1px solid #444; padding:3px;" /></td>
            <td style="text-align:center;"><input type="checkbox" class="si-unique" ${unique ? 'checked' : ''} /></td>
            <td style="text-align:center;"><input type="checkbox" class="si-del" onchange="toggleTagRowDelState(this)" /></td>
        `;
        tbody.appendChild(tr);
    }  

    // Disable/Enable row inputs based on Del checkbox state
    function toggleTagRowDelState(delCb) {
        const tr = delCb.closest('tr');
        const isDel = delCb.checked;
        const tagInput = tr.querySelector('.si-tag');
        const exprInput = tr.querySelector('.si-expr');
        const uniqCb = tr.querySelector('.si-unique');

        [tagInput, exprInput, uniqCb].forEach(el => {
            if (el) {
                el.disabled = isDel;
                el.style.opacity = isDel ? '0.35' : '1.0';
                el.style.cursor = isDel ? 'not-allowed' : 'auto';
            }
        });
    }

    function loadSchemaFromFile(path) {
        document.getElementById('txtSchemaEbfPath').value = path;
        postApi('open', { path: path }, function(res) {
            if (res.status === 'success') {
                const tbody = document.querySelector('#tblSchemaFields tbody');
                const idxBody = document.querySelector('#tblSchemaIndexes tbody');
                tbody.innerHTML = '';
                idxBody.innerHTML = '';

                res.fields.forEach(f => addSchemaFieldRow(f.name, f.type, f.len));
                if (res.tags && res.tags.length > 0) {
                    res.tags.forEach(t => addSchemaIndexRow(t.name, t.expression || t.name, Boolean(t.is_unique)));
                }

                captureSchemaSnapshot();
            }
        });
    }

    function saveSchemaWorkflow() {
        const path = document.getElementById('txtSchemaEbfPath').value.trim();
        if (!path) return showToast('Validation Error', 'Please specify database physical path.', 'error');

        // 1. Collect valid schema fields and record valid field names
        const fields = [];
        const validFieldNames = new Set();
        document.querySelectorAll('#tblSchemaFields tbody tr').forEach(tr => {
            const name = tr.querySelector('.sf-name').value.trim();
            if (name) {
                fields.push({
                    name: name,
                    type: tr.querySelector('.sf-type').value,
                    len: parseInt(tr.querySelector('.sf-len').value) || 10
                });
                validFieldNames.add(name.toLowerCase());
            }
        });

        if (fields.length === 0) {
            return showToast('Validation Error', 'At least one field definition is required.', 'error');
        }

        // 2. Collect index tags (Strictly ignore rows where Del checkbox is checked)
        const indexes = [];
        let validationError = null;

        document.querySelectorAll('#tblSchemaIndexes tbody tr').forEach(tr => {
            if (validationError) return;

            const delCb = tr.querySelector('.si-del');
            const isMarkedDelete = delCb ? delCb.checked : false;

            // Only collect tags that are NOT marked for deletion
            if (!isMarkedDelete) {
                const tagEl = tr.querySelector('.si-tag');
                const exprEl = tr.querySelector('.si-expr');
                const uniqEl = tr.querySelector('.si-unique');
                const tagName = tagEl ? tagEl.value.trim() : '';
                const expr = exprEl ? exprEl.value.trim() : '';

                if (tagName !== '') {
                    // Tokenize expression components by '+' to verify field dependency
                    const tokens = expr.split('+').map(t => t.trim().toLowerCase()).filter(t => t !== '');
                    if (tokens.length === 0) {
                        validationError = `Index [${tagName}] expression cannot be empty.`;
                        return;
                    }

                    // Verify each token exists in the active field schema
                    for (let token of tokens) {
                        if (!validFieldNames.has(token)) {
                            validationError = `Index [${tagName}] references non-existent field: [${token}].`;
                            return;
                        }
                    }

                    indexes.push({
                        name: tagName,
                        expr: expr,
                        unique: uniqEl ? uniqEl.checked : false
                    });
                }
            }
        });

        if (validationError) {
            return showToast('Schema Dependency Error', validationError, 'error', 6000);
        }

        postApi('save_schema', {
            is_alter: isSchemaAlterMode ? 1 : 0,
            path: path,
            fields: JSON.stringify(fields),
            indexes: JSON.stringify(indexes)
        }, function(res) {
            if (res.status === 'success') {
                showToast('Success', 'Schema successfully committed.', 'info');
                const slotToPreserve = currentTagId;
                captureSchemaSnapshot();
                forceCloseDrawer();
                openEbf(res.path, slotToPreserve);
            } else {
                showToast('Schema Failure', res.message || 'Operation failed.', 'error');
            }
        });
    }

    // =========================================================================
    // 7. Server File Explorer Modal
    // =========================================================================
    let selectedExpFile = '';
    let expCallback = null;

    function openFileExplorer(dir = '', cb = null) {
        expCallback = cb;
        postApi('browse_dir', { dir: dir }, function(res) {
            if (res.status === 'success') {
                document.getElementById('expCurrentPath').value = res.current;
                const list = document.getElementById('explorerList');
                list.innerHTML = '';

                res.items.forEach(it => {
                    const icon = it.is_dir ? '📁' : '📄';
                    const div = document.createElement('div');
                    div.className = 'explorer-row';
                    div.innerHTML = `<span>${icon}</span><span style="flex:1;">${it.name}</span>`;

                    div.onclick = () => {
                        document.querySelectorAll('.explorer-row').forEach(r => r.classList.remove('selected'));
                        div.classList.add('selected');

                        if (it.is_dir) {
                            selectedExpFile = '';
                            document.getElementById('btnExpConfirm').disabled = true;
                        } else if (it.name.toLowerCase().endsWith('.ebf')) {
                            selectedExpFile = it.path;
                            document.getElementById('btnExpConfirm').disabled = false;
                        }
                    };

                    div.ondblclick = () => {
                        if (it.is_dir) {
                            if (it.is_parent) {
                                explorerUp();
                            } else {
                                openFileExplorer(it.path, expCallback);
                            }
                        } else if (it.name.toLowerCase().endsWith('.ebf')) {
                            selectedExpFile = it.path;
                            confirmOpenExplorer();
                        }
                    };

                    list.appendChild(div);
                });

                openModal('#fileExplorerModal');
            } else {
                alert('Browse directory failed: ' + (res.message || 'Unknown error'));
            }
        });
    }

    function explorerUp() {
        const cur = document.getElementById('expCurrentPath').value.trim();
        const lastSep = Math.max(cur.lastIndexOf('/'), cur.lastIndexOf('\\'));

        if (lastSep > 0) {
            let parent = cur.substring(0, lastSep);
            if (parent.length === 2 && parent.charAt(1) === ':') {
                parent += '\\';
            }
            openFileExplorer(parent, expCallback);
        } else if (lastSep === 0) {
            openFileExplorer('/', expCallback);
        }
    }

    function confirmOpenExplorer() {
        closeModal('#fileExplorerModal');
        if (selectedExpFile) {
            if (typeof expCallback === 'function') {
                expCallback(selectedExpFile);
                expCallback = null;
            } else {
                openEbf(selectedExpFile);
            }
        }
    }

    function openModal(id) { document.querySelector(id).style.display = 'flex'; }
    function closeModal(id) { document.querySelector(id).style.display = 'none'; }

    function executeGoTo() {
        const val = parseInt(document.getElementById('inputGoTo').value);
        if (val >= 1 && val <= totalRecords) {
            closeModal('#goToRowModal');
            const targetIdx = val - 1;
            selectRowIndex(targetIdx);
            ensureRowVisible(targetIdx);
        }
    }

    function updateUnsavedStatus() {
        const rowData = mapRowCache.get(selectedRowIdx);
        const isCurrentRowDirty = rowData && dirtyRowsMap.has(rowData.recno.toString());
        const totalDirtyCount = dirtyRowsMap.size;

        const cluster = document.getElementById('stShortcutCluster');
        const badgeSave = document.getElementById('badgeSave');
        const badgeEsc = document.getElementById('badgeEsc');

        if (cluster) {
            cluster.style.display = currentPath ? 'inline-flex' : 'none';
        }

        if (badgeSave && badgeEsc) {
            if (isCurrentRowDirty || totalDirtyCount > 0) {
                badgeSave.classList.add('active-save');
                badgeEsc.classList.add('active-esc');
            } else {
                badgeSave.classList.remove('active-save');
                badgeEsc.classList.remove('active-esc');
            }
        }
    }

    function triggerEscRevert() {
        const rowData = mapRowCache.get(selectedRowIdx);
        if (rowData && dirtyRowsMap.has(rowData.recno.toString())) {
            revertRow(rowData.recno);
        }
    }

    // =========================================================================
    // 8. Global Keyboard Shortcuts Listener
    // =========================================================================
    window.addEventListener('keydown', (e) => {

        // Universal shortcuts (Work even if activeTool is open or table is idle)
        if (e.ctrlKey && e.altKey && (e.key === 'F4' || e.key === 'f4')) {
            e.preventDefault();
            closeAllTabs();
            return;
        }
        if (e.ctrlKey && (e.key === 'F4' || e.key === 'f4')) {
            e.preventDefault();
            closeCurrentTab();
            return;
        }

        if (!isFfiAvailable) {
            if (e.key !== 'F5' && !(e.ctrlKey && e.key.toLowerCase() === 'r')) {
                e.preventDefault();
                e.stopPropagation();
            } 
            return;
        }

        if (document.activeElement.tagName === 'INPUT' || document.activeElement.tagName === 'SELECT') return;
        if (activeTool !== null) return;

        const viewportHeight = document.getElementById('gridContainer').clientHeight || 500;
        const pageSize = Math.max(1, Math.floor(viewportHeight / kRowHeight) - 1);

        if (e.key === 'ArrowDown') {
            e.preventDefault();
            if (selectedRowIdx < totalRecords - 1) {
                selectRowIndex(selectedRowIdx + 1);
                ensureRowVisible(selectedRowIdx);
            } else {
                document.getElementById('stEof').classList.add('active');
                document.getElementById('stBof').classList.remove('active');
            }
        } else if (e.key === 'ArrowUp') {
            e.preventDefault();
            if (selectedRowIdx > 0) {
                selectRowIndex(selectedRowIdx - 1);
                ensureRowVisible(selectedRowIdx);
            } else {
                document.getElementById('stBof').classList.add('active');
                document.getElementById('stEof').classList.remove('active');
            }
        } else if (e.key === 'PageDown') {
            e.preventDefault();
            const target = Math.min(totalRecords - 1, selectedRowIdx + pageSize);
            selectRowIndex(target);
            ensureRowVisible(target);
        } else if (e.key === 'PageUp') {
            e.preventDefault();
            const target = Math.max(0, selectedRowIdx - pageSize);
            selectRowIndex(target);
            ensureRowVisible(target);
        } else if (e.key === 'Home') {
            e.preventDefault();
            selectRowIndex(0);
            ensureRowVisible(0);
        } else if (e.key === 'End') {
            e.preventDefault();
            selectRowIndex(totalRecords - 1);
            ensureRowVisible(totalRecords - 1);
        } else if (e.key === 'ArrowRight') {
            if (selectedColIdx < currentFields.length - 1) {
                selectedColIdx++;
                renderVisibleWindow();
            }
        } else if (e.key === 'ArrowLeft') {
            if (selectedColIdx > 0) {
                selectedColIdx--;
                renderVisibleWindow();
            }
        } else if (e.key === 'Delete') {
            toggleDeleteActive();
        } else if (e.ctrlKey && e.key.toLowerCase() === 'o') {
            e.preventDefault(); openFileExplorer();
        } else if (e.ctrlKey && e.key.toLowerCase() === 'n') {
            e.preventDefault(); handleNewSchema();
        } else if (e.ctrlKey && e.key.toLowerCase() === 's') {
            e.preventDefault(); saveCurrentTab();
        } else if (e.ctrlKey && e.key.toLowerCase() === 'g') {
            e.preventDefault(); openModal('#goToRowModal');
        } else if (e.ctrlKey && e.key.toLowerCase() === 'f') {
            e.preventDefault(); activateLocate();
        } else if (e.altKey && e.key >= '1' && e.key <= '8') {
            e.preventDefault();
            // Guard: Only switch slot if there is an active EBF and the target slot exists in activeTags
            const targetSlot = parseInt(e.key);
            if (!currentPath || !currentTags.some(t => t.slot === targetSlot)) {
                return;
            }
            switchSlot(targetSlot);
        }
    });

    function updateCommandEnablement(hasActiveEbf) {
        document.querySelectorAll('.menu-requires-ebf').forEach(el => {
            el.classList.toggle('disabled', !hasActiveEbf);
        });
        updateIndexSlotMenu();
    }

    const rawToggleDrawer = toggleDrawer;
    toggleDrawer = function(tool, isNew = false) {
        if (tool === 'relation' && (!currentPath || openedTabs.length === 0)) {
            alert('Please open at least one EBF table before entering Relation Studio!');
            return;
        }
        rawToggleDrawer(tool, isNew);
    };

    window.addEventListener('load', () => {
        console.log('ezDBUtility Workstation Initialized.');
        updateCommandEnablement(false);
    });

    const seekInputEl = document.getElementById('seekInput');
    if (seekInputEl) {
        seekInputEl.addEventListener('keydown', function(e) {
            if (e.key === 'Enter' || e.key === 'F3') {
                e.preventDefault();
                e.stopPropagation();
                executeSeek();
            }
        });
    }

    // =========================================================================
    // RELATION STUDIO CONTROLLER (Aligned with build_relation_view.dart)
    // =========================================================================
    let relMasterTab = null;
    let relChildTab = null;
    let relProjections = [];
    let hActiveRelation = 0;
    let isViewActive = false;
    let totalRelationRecords = 0;
    let currentRecordSize = 128;
    let cachedViewDesc = null;

    function initRelationUI() {
        const selMaster = document.getElementById('selRelMasterTable');
        const selChild  = document.getElementById('selRelChildTable');
        selMaster.innerHTML = '';
        selChild.innerHTML  = '<option value="">(None)</option>';

        openedTabs.forEach(t => {
            const fname = t.split(/[\/\\]/).pop();
            selMaster.innerHTML += `<option value="${t}">${fname}</option>`;
            selChild.innerHTML  += `<option value="${t}">${fname}</option>`;
        });

        selMaster.value = currentPath;
        onRelMasterTableChanged();
    }

    function destroyActiveRelation() {
        if (hActiveRelation !== 0) {
            postApi('destroy_relation_view', { hRel: hActiveRelation }, function() {});
            hActiveRelation = 0;
            isViewActive = false;
            cachedViewDesc = null;
        }
    }

    function onRelMasterTableChanged() {
        destroyActiveRelation();
        relMasterTab = document.getElementById('selRelMasterTable').value;
        const selChild = document.getElementById('selRelChildTable');

        if (relMasterTab && selChild.value && relMasterTab === selChild.value) {
            showToast('Self-Join Guard', 'Master and Child cannot point to the same EBF table.', 'warning');
            selChild.value = '';
            relChildTab = null;
        }

        populateTagDropdown('selRelMasterTag', relMasterTab);
        rebuildRelProjections();
    }

    function onRelChildTableChanged() {
        destroyActiveRelation();
        relChildTab = document.getElementById('selRelChildTable').value;
        const masterVal = document.getElementById('selRelMasterTable').value;

        if (relChildTab && masterVal && relChildTab === masterVal) {
            showToast('Self-Join Guard', 'Child table cannot be identical to Master table.', 'warning');
            document.getElementById('selRelChildTable').value = '';
            relChildTab = null;
        }

        populateTagDropdown('selRelChildTag', relChildTab);
        rebuildRelProjections();
    }

    function populateTagDropdown(elementId, tablePath, cb = null) {
        const sel = document.getElementById(elementId);
        sel.innerHTML = '<option value="">(None)</option>';
        if (!tablePath) {
            if (cb) cb();
            return;
        }

        postApi('open', { path: tablePath }, function(res) {
            if (res.status === 'success' && res.tags) {
                res.tags.forEach(t => {
                    sel.innerHTML += `<option value="${t.name}">${t.name} (${t.expression || t.name})</option>`;
                });
            }
            if (cb) cb();
        });
    }

    function setRelJoinMode(mode) {
        relJoinMode = mode;
        document.getElementById('btnJoinLeft').style.background = mode === 0 ? 'rgba(229,155,36,0.25)' : '#121316';
        document.getElementById('btnJoinLeft').style.color = mode === 0 ? 'var(--accent-amber)' : '#888';
        document.getElementById('btnJoinInner').style.background = mode === 1 ? 'rgba(229,155,36,0.25)' : '#121316';
        document.getElementById('btnJoinInner').style.color = mode === 1 ? 'var(--accent-amber)' : '#888';
    }

    function rebuildRelProjections() {
        relProjections = [];
        const masterName = relMasterTab ? relMasterTab.split(/[\/\\]/).pop() : '';
        const childName  = relChildTab ? relChildTab.split(/[\/\\]/).pop() : '';

        if (currentFields && relMasterTab === currentPath) {
            currentFields.forEach(f => {
                relProjections.push({
                    ebfIndex: 0,
                    fileName: masterName,
                    fieldName: f.name,
                    type: f.type,
                    len: f.len,
                    aliasName: `${f.name} (M)`,
                    selected: true
                });
            });
        }

        if (relChildTab) {
            postApi('open', { path: relChildTab }, function(res) {
                if (res.status === 'success') {
                    const prefix = childName.split('.')[0];
                    res.fields.forEach(f => {
                        relProjections.push({
                            ebfIndex: 1,
                            fileName: childName,
                            fieldName: f.name,
                            type: f.type,
                            len: f.len,
                            aliasName: `${prefix}_${f.name} (C)`,
                            selected: true
                        });
                    });
                    renderProjectionsList();
                }
            });
        } else {
            renderProjectionsList();
        }
    }

    function renderProjectionsList() {
        const list = document.getElementById('relProjectionsList');
        list.innerHTML = '';
        relProjections.forEach((p, pIdx) => {
            const itemDiv = document.createElement('div');
            itemDiv.style.display = 'flex';
            itemDiv.style.alignItems = 'center';
            itemDiv.style.gap = '6px';
            itemDiv.innerHTML = `
                <input type="checkbox" ${p.selected ? 'checked' : ''} onchange="relProjections[${pIdx}].selected = this.checked;" />
                <span style="color:#fff; font-weight:700;">${p.aliasName}</span>
                <span style="color:#666; font-size:10px;">(${p.type}, ${p.len}B)</span>
            `;
            list.appendChild(itemDiv);
        });
    }

    function toggleAllRelProjections(state) {
        relProjections.forEach(p => p.selected = state);
        document.querySelectorAll('#relProjectionsList input[type="checkbox"]').forEach(cb => cb.checked = state);
    }

    function generateStandardErlFileName() {
        const masterName = (relMasterTab || 'master').split(/[\/\\]/).pop().replace(/\.ebf$/i, '');
        const mTag = document.getElementById('selRelMasterTag').value || 'NONE';
        const cTag = document.getElementById('selRelChildTag').value || 'NONE';
        return `${masterName}_${mTag}+_+${cTag}.erl`;
    }

    function executeBuildRelationView(cb = null) {
        const masterPath = document.getElementById('selRelMasterTable').value;
        const childPath  = document.getElementById('selRelChildTable').value;
        const childTag   = document.getElementById('selRelChildTag').value;
        const viewName   = document.getElementById('txtRelViewName').value.trim() || 'RL_VIEW';
        const activeProjections = relProjections.filter(p => p.selected);

        if (!masterPath) {
            return showToast('Validation Error', 'Please select a driving Master table.', 'error');
        }
        if (childPath && masterPath === childPath) {
            return showToast('Self-Join Error', 'Master and Child table cannot be identical.', 'error');
        }
        if (childPath && !childTag) {
            return showToast('Validation Error', 'Please select a Child Index Tag for relation Seek.', 'error');
        }
        if (activeProjections.length === 0) {
            return showToast('Validation Error', 'At least one field projection must be checked.', 'error');
        }

        destroyActiveRelation();

        postApi('build_relation_view', {
            master_path: masterPath,
            child_path:  childPath,
            child_tag:   childTag,
            join_mode:   relJoinMode,
            name:        viewName,
            projections: JSON.stringify(activeProjections)
        }, function(res) {
            if (res.status === 'success') {
                hActiveRelation = res.hRel;
                totalRelationRecords = res.total_records;
                currentRecordSize = res.record_size || 128;
                cachedViewDesc = res.desc;
                showToast('Relation Built', `View [${viewName}] (#0x${hActiveRelation.toString(16).toUpperCase()}) spawned.`, 'info');
                if (cb) cb();
            } else {
                showToast('Build Failed', res.message || 'ez_dbengine failed to build view.', 'error');
            }
        });
    }

    function executeSaveErl() {
        if (hActiveRelation === 0 || !cachedViewDesc) {
            executeBuildRelationView(function() {
                executeSaveErl();
            });
            return;
        }

        const filename = generateStandardErlFileName();

        postApi('save_erl', {
            name: filename,
            dir: currentPath,
            desc: JSON.stringify(cachedViewDesc)
        }, function(res) {
            if (res.status === 'success') {
                showToast('Saved .ERL', `Descriptor saved via ez_dbengine: ${filename}`, 'info');
            } else {
                showToast('Save Failed', res.message || 'Failed to export .ERL file.', 'error');
            }
        });
    }

    function executeLoadErl() {
        openFileExplorer('', function(path) {
            if (!path.toLowerCase().endsWith('.erl')) {
                return showToast('Format Error', 'Please select a valid .ERL descriptor file.', 'warning');
            }

            postApi('load_erl', { 
                path: path,
                opened_paths: JSON.stringify(openedTabs)
            }, function(res) {
                if (res.status === 'success') {
                    const d = res.data || {};
                    if (res.hRel) {
                        hActiveRelation = res.hRel;
                    }

                    document.getElementById('txtRelViewName').value = d.relationName || 'RL_VIEW';
                    setRelJoinMode(d.joinMode || 0);

                    if (d.masterPath) document.getElementById('selRelMasterTable').value = d.masterPath;
                    if (d.childPath)  document.getElementById('selRelChildTable').value  = d.childPath;

                    relMasterTab = d.masterPath || null;
                    relChildTab  = d.childPath  || null;

                    populateTagDropdown('selRelMasterTag', relMasterTab, function() {
                        if (d.masterTag) document.getElementById('selRelMasterTag').value = d.masterTag;
                    });

                    populateTagDropdown('selRelChildTag', relChildTab, function() {
                        if (d.links && d.links[0] && d.links[0].childTagName) {
                            document.getElementById('selRelChildTag').value = d.links[0].childTagName;
                        }
                        if (Array.isArray(d.nodes)) {
                            rebuildRelProjections();
                        }
                    });

                    showToast('ERL Restored', `Restored layout: ${d.relationName || path}`, 'info');
                } else {
                    showToast('Load Failed', res.message || 'Unable to load .ERL descriptor.', 'error');
                }
            });
        });
    }

    function executeActivateRelationView() {
        if (hActiveRelation === 0) {
            executeBuildRelationView(function() {
                executeActivateRelationView();
            });
            return;
        }

        const activeProjections = relProjections.filter(p => p.selected);
        if (activeProjections.length === 0) {
            return showToast('Validation Error', 'Please select at least one field to preview.', 'error');
        }

        document.getElementById('relPlaceholder').style.display = 'none';
        const tbl = document.getElementById('tblRelData');
        tbl.style.display = 'table';

        let headHtml = '<tr><th style="width:50px; text-align:center;">#</th>';
        activeProjections.forEach(p => headHtml += `<th>${p.aliasName}</th>`);
        headHtml += '</tr>';
        document.getElementById('tblRelHead').innerHTML = headHtml;

        postApi('fetch_relation_rows', {
            hRel:        hActiveRelation,
            master_path: relMasterTab,
            child_path:  relChildTab,
            child_tag:   document.getElementById('selRelChildTag').value,
            join_mode:   relJoinMode,
            record_size: currentRecordSize,
            projections: JSON.stringify(activeProjections),
            offset: 0,
            limit: 200
        }, function(res) {
            if (res.status === 'success') {
                isViewActive = true;
                document.getElementById('relRecordCount').innerText = `Live Preview (${res.total} REC)`;
                let bodyHtml = '';
                res.rows.forEach(r => {
                    bodyHtml += `<tr style="height:28px; border-bottom:1px solid #222;">`;
                    bodyHtml += `<td style="text-align:center; color:#888;">${r.recno}</td>`;
                    activeProjections.forEach(p => {
                        const val = r.data[p.aliasName] || '';
                        bodyHtml += `<td>${val}</td>`;
                    });
                    bodyHtml += `</tr>`;
                });
                document.getElementById('tblRelBody').innerHTML = bodyHtml;
            } else {
                showToast('Stream Error', res.message || 'Failed to stream relation rows.', 'error');
            }
        });
    }

    function executeRelMasterSeek() {
        const key = document.getElementById('txtRelSeekKey').value.trim();
        const masterTag = document.getElementById('selRelMasterTag').value;

        if (!key) return;
        if (!masterTag) {
            return showToast('Invalid Tag', 'Please specify a Master EDX tag for Master Key Seek.', 'warning');
        }

        postApi('seek_locate', {
            path: relMasterTab,
            mode: 'seek',
            tag_name: masterTag,
            key: key
        }, function(res) {
            if (res && res.status === 'success' && res.found) {
                showToast('Seek Found', `Found Master Key [${key}] at Master REC #${res.recno}`, 'info');

                postApi('fetch_relation_rows', {
                    hRel:        hActiveRelation,
                    master_path: relMasterTab,
                    child_path:  relChildTab,
                    child_tag:   document.getElementById('selRelChildTag').value,
                    join_mode:   relJoinMode,
                    record_size: currentRecordSize,
                    projections: JSON.stringify(relProjections.filter(p => p.selected)),
                    offset: Math.max(0, res.recno - 1),
                    limit: 100
                }, function(relRes) {
                    if (relRes.status === 'success') {
                        let bodyHtml = '';
                        const activeProjections = relProjections.filter(p => p.selected);
                        relRes.rows.forEach(r => {
                            bodyHtml += `<tr style="height:28px; border-bottom:1px solid #222;">`;
                            bodyHtml += `<td style="text-align:center; color:#888;">${r.recno}</td>`;
                            activeProjections.forEach(p => {
                                const val = r.data[p.aliasName] || '';
                                bodyHtml += `<td>${val}</td>`;
                            });
                            bodyHtml += `</tr>`;
                        });
                        document.getElementById('tblRelBody').innerHTML = bodyHtml;
                    }
                });
            } else {
                showToast('Not Found', `Seek Not Found: [${key}] (Tag: ${masterTag})`, 'warning');
            }
        });
    }

    </script>
</body>
</html>