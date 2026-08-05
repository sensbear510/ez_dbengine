// ignore_for_file: non_constant_identifier_names

/*
 * Copyrights (c) 2026 ezLink.io All rights reserved.
 * This source code may not be redistributed without the copyright owner's
 * written consent.
 *
 * @ Author : CHI-HSIUNG YANG
 * @ File   : db_service.dart
 */

library services;

import 'dart:ffi';
import 'ez_dbengine.dart';
import '../toolbox/ez_output.dart';

/// Centralized Database Engine Master Service
/// 100% encapsulates all Group A ~ G APIs exposed by EzDB.
class DbService {
  // Singleton Pattern
  static final DbService _instance = DbService._internal();
  DbService._internal();

  static DbService get instance => _instance;

  // Member Variables strictly adhering to m_ + type + name convention
  late final EzDB m_ezDb = EzDB();
  int m_iWorkAreaHandle = 0;
  String m_strCurrentFilePath = '';
  String m_strCurrentFileName = '';
  bool m_bIsFileOpen = false;

  // Getters for status checking
  int get m_iHandle => m_iWorkAreaHandle;
  bool get m_bIsOpen => m_bIsFileOpen;
  String get m_strFileName => m_strCurrentFileName;
  String get m_strFilePath => m_strCurrentFilePath;

  // =========================================================================
  // 🚀 GROUP A: Initialization, Creation, and Storage Management
  // =========================================================================

  /// Initializes the underlying EZ_ENGINE I/O core
  int ioInit({int mode = -1, int slotCount = 0, int blockSize = 0}) {
    ezOutput('[訊息] Executing ioInit(mode: $mode, slots: $slotCount, blockSize: $blockSize)...');
    return m_ezDb.ioInit(mode: mode, slotCount: slotCount, blockSize: blockSize);
  }

  /// Builds database file and default index from field schema list
  int create(String strPath, List<EzField> lstFields) {
    ezOutput('[訊息] Creating database => $strPath with ${lstFields.length} fields.');
    return m_ezDb.create(strPath, lstFields);
  }

  /// Creates an index tag on specified database WorkArea
  int createIndex(String strTagName, String strFieldsStr, {bool bIsUnique = false, int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    ezOutput('[訊息] Creating index tag [$strTagName] on handle #$h...');
    return m_ezDb.createIndex(h, strTagName, strFieldsStr, isUnique: bIsUnique);
  }

  /// Schema Evolution: Alters table structure and migrates data
  int alter(String strPath, Pointer<EzFieldMap> ptrNewMap, Pointer<EzMigrateReport> ptrReport, {int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    ezOutput('[訊息] Altering schema on handle #$h => $strPath');
    return m_ezDb.alter(h, strPath, ptrNewMap, ptrReport);
  }

  /// Recovery: Reconstructs database headers and indexes from existing files
  int reconstruct(String strPath, Pointer<EzMigrateReport> ptrReport, {int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    ezOutput('[訊息] Reconstructing database on handle #$h => $strPath');
    return m_ezDb.reconstruct(h, strPath, ptrReport);
  }

  /// Opens database dataset and registers current WorkArea handle
  int use(String strPath, Pointer<EzMigrateReport> ptrReport) {
    ezOutput('[訊息] Opening database via use() => $strPath');
    int iHandle = m_ezDb.use(strPath, ptrReport);

    if (iHandle > 0) {
      m_iWorkAreaHandle = iHandle;
      m_strCurrentFilePath = strPath;
      m_strCurrentFileName = strPath.split(RegExp(r'[/\\]')).last;
      m_bIsFileOpen = true;
      ezOutput('[訊息] Database opened successfully! Handle = #$m_iWorkAreaHandle');
    } else {
      ezOutput('[錯誤] Failed to open database, error handle = $iHandle');
      m_bIsFileOpen = false;
    }
    return iHandle;
  }

  /// Closes database handle
  int close({int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    ezOutput('[訊息] Closing database handle #$h');
    int iRes = m_ezDb.close(h);
    if (h == m_iWorkAreaHandle) {
      m_iWorkAreaHandle = 0;
      m_bIsFileOpen = false;
      m_strCurrentFileName = '';
      m_strCurrentFilePath = '';
    }
    return iRes;
  }

  /// Closes all active database handles
  int closeAll() {
    ezOutput('[訊息] Closing all active database handles...');
    m_iWorkAreaHandle = 0;
    m_bIsFileOpen = false;
    m_strCurrentFileName = '';
    m_strCurrentFilePath = '';
    return m_ezDb.closeAll();
  }

  /// Sets auto-vacuum threshold parameters
  void setVacuum(double dbThreshold, int iMinDeleted, {int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    m_ezDb.setVacuum(h, dbThreshold, iMinDeleted);
  }

  // =========================================================================
  // 🚀 GROUP B: Navigation and State
  // =========================================================================

  int goTop({int? iHandle}) => m_ezDb.goTop(iHandle ?? m_iWorkAreaHandle);
  int goBottom({int? iHandle}) => m_ezDb.goBottom(iHandle ?? m_iWorkAreaHandle);
  int skip(int iCount, {int? iHandle}) => m_ezDb.skip(iHandle ?? m_iWorkAreaHandle, iCount);
  int goTo(int iRecNo, {int? iHandle}) => m_ezDb.goTo(iHandle ?? m_iWorkAreaHandle, iRecNo);

  bool isEof({int? iHandle}) => m_ezDb.isEof(iHandle ?? m_iWorkAreaHandle);
  bool isBof({int? iHandle}) => m_ezDb.isBof(iHandle ?? m_iWorkAreaHandle);
  bool isFound({int? iHandle}) => m_ezDb.isFound(iHandle ?? m_iWorkAreaHandle);

  int getRecNo({int? iHandle}) => m_ezDb.getRecNo(iHandle ?? m_iWorkAreaHandle);
  int getLastRec({int? iHandle}) => m_ezDb.getLastRec(iHandle ?? m_iWorkAreaHandle);
  int getRecSiz({int? iHandle}) => m_ezDb.getRecSiz(iHandle ?? m_iWorkAreaHandle);

  int getRecordSize({int? iHandle}) => m_ezDb.getRecordSize(iHandle ?? m_iWorkAreaHandle);
  int getRecordCount({int? iHandle}) => m_ezDb.getRecordCount(iHandle ?? m_iWorkAreaHandle);
  int getCurrentRec({int? iHandle}) => m_ezDb.getCurrentRec(iHandle ?? m_iWorkAreaHandle);
  int getDeleteCount({int? iHandle}) => m_ezDb.getDeleteCount(iHandle ?? m_iWorkAreaHandle);

  // =========================================================================
  // 🚀 GROUP C: Data Manipulation and Search
  // =========================================================================

  /// Synchronous array-based seek by Index Tag Name
  bool seekByName(String strTagName, List<String> lstKeys, {int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    return m_ezDb.seekByName(h, strTagName, lstKeys);
  }

  /// Synchronous array-based seek by Index Tag ID
  bool seekById(int iTagId, List<String> lstKeys, {int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    return m_ezDb.seekById(h, iTagId, lstKeys);
  }

  /// Locates field value in unindexed or indexed dataset
  int locate(String strFieldName, String strTargetValue, {bool bPartialMatch = false, int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    return m_ezDb.locate(h, strFieldName, strTargetValue, partialMatch: bPartialMatch);
  }

  /// Appends delimited text record
  int append(String strData, {int iRecCount = 1, String strDelimiter = '|', int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    return m_ezDb.append(h, strData, recCount: iRecCount, delimiter: strDelimiter);
  }

  /// Replaces current row with delimited text record (ez_dbrowreplace)
  int rowReplace(String strData, {String strDelimiter = '|', int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    return m_ezDb.rowReplace(h, strData, delimiter: strDelimiter);
  }

  /// Inserts delimited text record at current position
  int insert(String strData, {int iRecCount = 1, String strDelimiter = '|', int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    return m_ezDb.insert(h, strData, recCount: iRecCount, delimiter: strDelimiter);
  }

  /// Field-level update: Updates a specific field by name
  int replace(String strFieldName, String strValue, {int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    return m_ezDb.replace(h, strFieldName, strValue);
  }

  /// Low-level record fetch into native buffer
  int getRecord(Pointer<Void> ptrBuffer, int iBufferSize, {bool bIncludeDeleted = false, int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    return m_ezDb.getRecord(h, ptrBuffer, iBufferSize, includeDeleted: bIncludeDeleted);
  }

  /// Reads physical record and maps directly to a custom Dart Model Class
  T? readModel<T>(T Function(EzRecordReader reader) fnMapper, {bool bIncludeDeleted = false, int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    return m_ezDb.readModel<T>(h, fnMapper, includeDeleted: bIncludeDeleted);
  }

  /// Reads current physical record directly as a pure Dart EzRecordReader
  EzRecordReader? readRecord({bool includeDeleted = false}) {
    if (m_iWorkAreaHandle == 0) return null;
    return m_ezDb.readRecord(m_iWorkAreaHandle, includeDeleted: includeDeleted);
  }

  /// Reads batch physical records directly as EzRecordReader list
  List<EzRecordReader> readRecordVector({int iCount = 200, bool bStripStr = true, int? iHandle}) {
    final int h = iHandle ?? m_iWorkAreaHandle;
    if (h == 0) return <EzRecordReader>[];
    return m_ezDb.readRecordVector(h, count: iCount, stripStr: bStripStr);
  }

  /// Checks if current record is marked as deleted
  bool isDeleted([int? iRecNo]) {
    if (iRecNo != null) {
      goTo(iRecNo);
    }
    return m_ezDb.isDeleted(m_iWorkAreaHandle);
  }

  /// Soft deletes current record (ez_dbdelete)
  int deleteRecord({int? iHandle}) => m_ezDb.deleteRecord(iHandle ?? m_iWorkAreaHandle);

  /// Purges soft-deleted records from database file (ez_dbpack)
  int pack(String strPath, {int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    ezOutput('[訊息] Packing database handle #$h => $strPath');
    return m_ezDb.pack(h, strPath);
  }

  /// Commits pending database transaction
  int commit({int? iHandle}) => m_ezDb.commit(iHandle ?? m_iWorkAreaHandle);

  // =========================================================================
  // 🚀 GROUP D: Utility and Security Defense
  // =========================================================================

  double getProgress() => m_ezDb.getProgress();

  int verifySchema(Pointer<Void> ptrWa, int iExpectedHash) {
    return m_ezDb.verifySchema(ptrWa, iExpectedHash);
  }

  List<String> getFieldNames([int? iHandle, String strDelimiter = ',']) {
    final int h = iHandle ?? m_iWorkAreaHandle;
    return m_ezDb.getFieldNames(h, strDelimiter);
  }

  // =========================================================================
  // 🚀 GROUP E: Event Observation and State Monitoring
  // =========================================================================

  void setStateObserver(Pointer<NativeFunction<EzStateObserverNative>> ptrCb) {
    m_ezDb.setStateObserver(ptrCb);
  }

  void dumpWorkarea({int? iHandle}) {
    m_ezDb.dumpWorkarea(iHandle ?? m_iWorkAreaHandle);
  }

  int purgeDuplicates(int iTagId, int iKeepRowId, {int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    return m_ezDb.purgeDuplicates(h, iTagId, iKeepRowId);
  }

  int extractDuplicates(int iTagId, {int? iHandle}) {
    int h = iHandle ?? m_iWorkAreaHandle;
    return m_ezDb.extractDuplicates(h, iTagId);
  }

  void dumpRecord(Pointer<Void> ptrRecordPayload, {int? iHandle}) {
    m_ezDb.dumpRecord(iHandle ?? m_iWorkAreaHandle, ptrRecordPayload);
  }

  // =========================================================================
  // 🚀 GROUP F: Indexing and Vectorized Access
  // =========================================================================

  /// Vectorized record fetching wrapping C ez_db_get_record_vector
  int getRecordVector(
    Pointer<Void> ptrOutStructArray,
    Pointer<Uint32> ptrPCount,
    int iStructSize, {
    bool bStripStr = true,
    bool include_deleted = true,
    int? iHandle,
  }) {
    final int h = iHandle ?? m_iWorkAreaHandle;
    return m_ezDb.getRecordVector(
      h,
      ptrOutStructArray,
      ptrPCount,
      iStructSize,
      stripStr: bStripStr,
      include_deleted: include_deleted,
    );
  }

  /// Retrieves active WorkArea FDT field schema list directly as List<EzField>
  List<EzField> getFdt({int? iHandle}) {
    final int h = iHandle ?? m_iWorkAreaHandle;
    return m_ezDb.getFdt(h);
  }

  // =========================================================================
  // 🚀 GROUP G: Relation View Subsystem & Multi-Table Query Management
  // =========================================================================

  /// Initializes the global Relation Manager subsystem
  int rlMgrInit() {
    ezOutput('[訊息] Initializing Relation Manager Subsystem...');
    return m_ezDb.rlMgrInit();
  }

  /// Cleans up the global Relation Manager subsystem
  int rlMgrCleanup() {
    ezOutput('[訊息] Cleaning up Relation Manager Subsystem...');
    return m_ezDb.rlMgrCleanup();
  }

  /// One-Shot Declarative Builder: Audits geometry & spawns Relation View Handle
  int rlBuildView(RlViewDesc desc) {
    ezOutput('[訊息] Building Relation View [${desc.relationName}] with ${desc.ebfHandles.length} tables...');
    int hRel = m_ezDb.rlBuildView(desc);
    if (hRel != 0) {
      ezOutput('[成功] Relation View [${desc.relationName}] created! Handle = #$hRel');
    } else {
      ezOutput('[錯誤] Failed to build Relation View [${desc.relationName}], Key geometry or schema mismatch!');
    }
    return hRel;
  }

  /// Destroys and unregisters a Relation View
  int rlDestroyView(int hRel) {
    ezOutput('[訊息] Destroying Relation View Handle #$hRel...');
    return m_ezDb.rlDestroyView(hRel);
  }

  /// Retrieves stitched payload record vector directly from Relation View
  List<EzRecordReader> rlGetRecordVector(int hRel, int recordSize, {int count = 200}) {
    if (hRel == 0) {
      ezOutput('[錯誤] Invalid relation handle #$hRel');
      return <EzRecordReader>[];
    }
    return m_ezDb.rlGetRecordVector(hRel, recordSize, count: count);
  }

  /// Exports a relation view definition descriptor to an .ERL file
  int rlSaveViewFile(RlViewDesc desc, String strErlPath) {
    ezOutput('[訊息] Exporting Relation View definition to $strErlPath...');
    return m_ezDb.rlSaveViewFile(desc, strErlPath);
  }

  /// Imports an .ERL file and spawns active relation handle directly
  int rlLoadViewFile(String strErlPath, List<int> lstEbfHandles) {
    ezOutput('[訊息] Importing .ERL view file from $strErlPath...');
    int hRel = m_ezDb.rlLoadViewFile(strErlPath, lstEbfHandles);
    if (hRel != 0) {
      ezOutput('[成功] Imported .ERL View successfully! Handle = #$hRel');
    } else {
      ezOutput('[錯誤] Failed to import .ERL file. File corrupt or geometry mismatch!');
    }
    return hRel;
  }
}
