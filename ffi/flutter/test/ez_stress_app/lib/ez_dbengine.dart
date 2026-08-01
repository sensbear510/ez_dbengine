// ignore_for_all: unused_field
// ignore_for_file: unintended_html_in_doc_comment

import 'dart:convert';
import 'dart:ffi';
import 'dart:io';
import 'dart:typed_data';
import 'package:ffi/ffi.dart';

// =====================================================================
// 🚀 [1. High-Level Schema Builder (Pure Dart)]
// =====================================================================

class EzField {
  final String name;
  final String type;
  final int len;
  final int dec;

  const EzField(this.name, this.type, this.len, [this.dec = 0]);
}

/// Extension to convert Dart List<EzField> directly into Native EzFieldMap Pointer
extension EzFieldListNative on List<EzField> {
  /// Allocates contiguous native memory for EzFieldMap array with null terminator.
  /// Matches C-engine 64-byte EZ_FIELD_NODE alignment.
  Pointer<EzFieldMap> toNativeMap(Arena arena) {
    final mapArray = arena<EzFieldMap>(length + 1);
    int currentOffset = 0;

    for (var i = 0; i < length; i++) {
      final f = this[i];
      final nameBytes = utf8.encode(f.name);

      for (var j = 0; j < 52; j++) {
        mapArray[i].name[j] = (j < nameBytes.length && j < 51) ? nameBytes[j] : 0;
      }

      mapArray[i].type = f.type.codeUnitAt(0);
      mapArray[i].len = f.len;
      mapArray[i].dec = f.dec;
      mapArray[i].storage = 0; // 0: Inline
      mapArray[i].offset = currentOffset;
      mapArray[i].zbfSequence = 0;

      currentOffset += f.len;
    }

    // End marker: name[0] = 0
    mapArray[length].name[0] = 0;

    return mapArray;
  }
}

// =====================================================================
// 🚀 [2. Physical Struct Alignment: Aligned with ez_def.h / ez_engine.h]
// =====================================================================

/// Exactly 64 Bytes to match C `EZ_FIELD_NODE`
@Packed(1)
sealed class EzFieldMap extends Struct {
  @Array(52)
  external Array<Uint8> name; // 52 Bytes
  @Uint8()
  external int type; // 1 Byte
  @Uint32()
  external int len; // 4 Bytes (u32 in C)
  @Uint8()
  external int dec; // 1 Byte
  @Uint8()
  external int storage; // 1 Byte
  @Uint32()
  external int offset; // 4 Bytes (u32 in C)
  @Uint8()
  external int zbfSequence; // 1 Byte (Total = 64 Bytes)
}

@Packed(1)
sealed class EzMigrateReport extends Struct {
  @Uint32()
  external int status;
  @Uint32()
  external int errorCode;
  @Uint64()
  external int totalRecs;
  @Uint64()
  external int recoveredRecs;
  @Array(128)
  external Array<Uint8> message;
}

// Native State Observer Callback Signature
typedef EzStateObserverNative = Void Function(Uint32 slot, Uint32 event, Uint64 offset, Uint32 len, Pointer<Void> buffer);
typedef EzStateObserverDart = void Function(int slot, int event, int offset, int len, Pointer<Void> buffer);

// =====================================================================
// 🚀 [3. High-Level Pure Dart Record Reader (Zero C / FFI Exposure)]
// =====================================================================

class EzRecordReader {
  final Uint8List _data;

  EzRecordReader(this._data);

  /// Access raw byte array safely
  Uint8List get bytes => _data;

  /// Reads UTF-8 encoded string by offset and length (extracts & trims)
  String stringAt(int offset, int length) {
    if (offset + length > _data.length) return '';
    final sub = _data.sublist(offset, offset + length);
    return utf8.decode(sub, allowMalformed: true).trimRight();
  }

  /// Reads a 32-bit integer value from string bytes (atoi equivalent)
  int intAt(int offset, int length) {
    return int.tryParse(stringAt(offset, length)) ?? 0;
  }

  /// Reads a 64-bit long integer from string bytes (atoll equivalent)
  int longAt(int offset, int length) {
    return int.tryParse(stringAt(offset, length)) ?? 0;
  }

  /// Reads a floating point double from string bytes (atof equivalent)
  double doubleAt(int offset, int length) {
    return double.tryParse(stringAt(offset, length)) ?? 0.0;
  }

  /// Reads 1~8 byte Big-Endian binary integer value
  int binaryAt(int offset, int length) {
    int result = 0;
    final cap = (length > 8) ? 8 : length;
    for (int i = 0; i < cap; i++) {
      result = (result << 8) | _data[offset + i];
    }
    return result;
  }

  /// Extracts raw byte slice without string trimming
  Uint8List bytesAt(int offset, int length) {
    if (offset + length > _data.length) return Uint8List(0);
    return _data.sublist(offset, offset + length);
  }
}

// =====================================================================
// 🚀 [4. Primary Engine Wrapper Class (Aligned with ez_engine.h)]
// =====================================================================

class EzDB {
  late DynamicLibrary _lib;

  // --- Group A: Initialization, Creation, and Storage Management ---
  late int Function(int, int, int) _ezIoInit;
  late int Function(Pointer<Utf8>, Pointer<EzFieldMap>) _ezDbCreate;
  late int Function(int, Pointer<Utf8>, Pointer<Utf8>, bool) _ezDbCreateIndex;
  late int Function(int, Pointer<Utf8>, Pointer<EzFieldMap>, Pointer<EzMigrateReport>) _ezDbAlter;
  late int Function(int, Pointer<Utf8>, Pointer<EzMigrateReport>) _ezDbReconstruct;
  late int Function(Pointer<Utf8>, Pointer<EzMigrateReport>) _ezDbUse;
  late int Function(int) _ezDbClose;
  late int Function() _ezDbCloseAll;
  late void Function(int, double, int) _ezDbSetVacumm;

  // --- Group B: Navigation and State ---
  late int Function(int) _ezDbGoTop;
  late int Function(int) _ezDbGoBottom;
  late int Function(int, int) _ezDbSkip;
  late int Function(int, int) _ezDbGoTo;
  late bool Function(int) _ezDbEof;
  late bool Function(int) _ezDbBof;
  late bool Function(int) _ezDbFound;
  late int Function(int) _ezDbRecNo;
  late int Function(int) _ezDbLastRec;
  late int Function(int) _ezDbRecSiz;
  late int Function(int) _getRecordSize;
  late int Function(int) _getRecordCount;
  late int Function(int) _getCurrentRec;

  // --- Group C: Data Manipulation and Search ---
  late int Function(int, Pointer<Utf8>, Pointer<Pointer<Void>>) _ezDbSeekByTagNameArray;
  late int Function(int, int, Pointer<Pointer<Void>>) _ezDbSeekByTagIdArray;
  late int Function(int, Pointer<Utf8>, Pointer<Void>, bool) _ezDbLocate;
  late int Function(int, Pointer<Void>, int, Pointer<Utf8>) _ezDbAppend;
  late int Function(int, Pointer<Void>, Pointer<Utf8>) _ezDbRowReplace;
  late int Function(int, Pointer<Void>, int, Pointer<Utf8>) _ezDbInsert;
  late int Function(int, Pointer<Utf8>, Pointer<Void>) _ezDbReplace;
  late int Function(int, Pointer<Void>, int, bool) _ezGetRecord;
  late bool Function(int) _ezDbDeleted;
  late int Function(int) _ezDbDelete;
  late int Function(int, Pointer<Utf8>) _ezDbPack;
  late int Function(int) _ezDbCommit;

  // --- Group D: Utility and Security Defense ---
  late double Function() _ezCoreGetProgress;
  late int Function(Pointer<Void>, int) _ezDbVerifySchema;

  // --- Group E: Event Observation and State Monitoring ---
  late void Function(Pointer<NativeFunction<EzStateObserverNative>>) _ezSetStateObserver;
  late void Function(int) _ezDbDebugDumpWorkarea;
  late int Function(int, int, int) _ezDbPurgeDuplicates;
  late int Function(int, int) _ezDbExtractDuplicates;
  late void Function(int, Pointer<Void>) _ezDbDumpRecord;

  EzDB() {
    _lib = Platform.isWindows
        ? DynamicLibrary.open('ez_dbengine.dll')
        : (Platform.isAndroid || Platform.isLinux ? DynamicLibrary.open('libez_dbengine.so') : DynamicLibrary.process());

    _initFunctions();
  }

  void _initFunctions() {
    // Group A
    _ezIoInit = _lib.lookupFunction<Int32 Function(Int32, Uint32, Uint32), int Function(int, int, int)>('ez_io_init');
    _ezDbCreate = _lib
        .lookupFunction<Int32 Function(Pointer<Utf8>, Pointer<EzFieldMap>), int Function(Pointer<Utf8>, Pointer<EzFieldMap>)>(
          'ez_dbcreate',
        );
    _ezDbCreateIndex = _lib
        .lookupFunction<
          Int32 Function(Uint64, Pointer<Utf8>, Pointer<Utf8>, Bool),
          int Function(int, Pointer<Utf8>, Pointer<Utf8>, bool)
        >('ez_dbcreate_index');
    _ezDbAlter = _lib
        .lookupFunction<
          Int32 Function(Uint64, Pointer<Utf8>, Pointer<EzFieldMap>, Pointer<EzMigrateReport>),
          int Function(int, Pointer<Utf8>, Pointer<EzFieldMap>, Pointer<EzMigrateReport>)
        >('ez_dbalter');
    _ezDbReconstruct = _lib
        .lookupFunction<
          Int32 Function(Uint64, Pointer<Utf8>, Pointer<EzMigrateReport>),
          int Function(int, Pointer<Utf8>, Pointer<EzMigrateReport>)
        >('ez_db_reconstruct');
    _ezDbUse = _lib
        .lookupFunction<
          Uint64 Function(Pointer<Utf8>, Pointer<EzMigrateReport>),
          int Function(Pointer<Utf8>, Pointer<EzMigrateReport>)
        >('ez_dbuse');
    _ezDbClose = _lib.lookupFunction<Int32 Function(Uint64), int Function(int)>('ez_dbclose');
    _ezDbCloseAll = _lib.lookupFunction<Int32 Function(), int Function()>('ez_dbclose_all');
    _ezDbSetVacumm = _lib.lookupFunction<Void Function(Uint64, Float, Uint32), void Function(int, double, int)>('ez_db_set_vacumm');

    // Group B
    _ezDbGoTop = _lib.lookupFunction<Int32 Function(Uint64), int Function(int)>('ez_dbgotop');
    _ezDbGoBottom = _lib.lookupFunction<Int32 Function(Uint64), int Function(int)>('ez_dbgobottom');
    _ezDbSkip = _lib.lookupFunction<Int32 Function(Uint64, Int32), int Function(int, int)>('ez_dbskip');
    _ezDbGoTo = _lib.lookupFunction<Int32 Function(Uint64, Uint64), int Function(int, int)>('ez_dbgoto');
    _ezDbEof = _lib.lookupFunction<Bool Function(Uint64), bool Function(int)>('ez_db_eof');
    _ezDbBof = _lib.lookupFunction<Bool Function(Uint64), bool Function(int)>('ez_db_bof');
    _ezDbFound = _lib.lookupFunction<Bool Function(Uint64), bool Function(int)>('ez_db_found');
    _ezDbRecNo = _lib.lookupFunction<Int64 Function(Uint64), int Function(int)>('ez_db_recno');
    _ezDbLastRec = _lib.lookupFunction<Int64 Function(Uint64), int Function(int)>('ez_db_lastrec');
    _ezDbRecSiz = _lib.lookupFunction<Int32 Function(Uint64), int Function(int)>('ez_db_recsiz');
    _getRecordSize = _lib.lookupFunction<Uint32 Function(Uint64), int Function(int)>('get_record_size');
    _getRecordCount = _lib.lookupFunction<Uint64 Function(Uint64), int Function(int)>('get_record_count');
    _getCurrentRec = _lib.lookupFunction<Uint64 Function(Uint64), int Function(int)>('get_current_rec');

    // Group C
    _ezDbSeekByTagNameArray = _lib
        .lookupFunction<
          Int32 Function(Uint64, Pointer<Utf8>, Pointer<Pointer<Void>>),
          int Function(int, Pointer<Utf8>, Pointer<Pointer<Void>>)
        >('ez_dbseek_by_tag_array');
    _ezDbSeekByTagIdArray = _lib
        .lookupFunction<Int32 Function(Uint64, Uint32, Pointer<Pointer<Void>>), int Function(int, int, Pointer<Pointer<Void>>)>(
          'ez_dbseek_by_tag_id_array',
        );
    _ezDbLocate = _lib
        .lookupFunction<
          Int32 Function(Uint64, Pointer<Utf8>, Pointer<Void>, Bool),
          int Function(int, Pointer<Utf8>, Pointer<Void>, bool)
        >('ez_dblocate');
    _ezDbAppend = _lib
        .lookupFunction<
          Int32 Function(Uint64, Pointer<Void>, Uint32, Pointer<Utf8>),
          int Function(int, Pointer<Void>, int, Pointer<Utf8>)
        >('ez_dbappend');
    _ezDbRowReplace = _lib
        .lookupFunction<Int32 Function(Uint64, Pointer<Void>, Pointer<Utf8>), int Function(int, Pointer<Void>, Pointer<Utf8>)>(
          'ez_dbrowreplace',
        );
    _ezDbInsert = _lib
        .lookupFunction<
          Int32 Function(Uint64, Pointer<Void>, Uint32, Pointer<Utf8>),
          int Function(int, Pointer<Void>, int, Pointer<Utf8>)
        >('ez_dbinsert');
    _ezDbReplace = _lib
        .lookupFunction<Int32 Function(Uint64, Pointer<Utf8>, Pointer<Void>), int Function(int, Pointer<Utf8>, Pointer<Void>)>(
          'ez_dbreplace',
        );
    _ezGetRecord = _lib
        .lookupFunction<Int32 Function(Uint64, Pointer<Void>, Uint32, Bool), int Function(int, Pointer<Void>, int, bool)>(
          'ez_get_record',
        );
    _ezDbDeleted = _lib.lookupFunction<Bool Function(Uint64), bool Function(int)>('ez_dbdeleted');
    _ezDbDelete = _lib.lookupFunction<Int32 Function(Uint64), int Function(int)>('ez_dbdelete');
    _ezDbPack = _lib.lookupFunction<Int32 Function(Uint64, Pointer<Utf8>), int Function(int, Pointer<Utf8>)>('ez_dbpack');
    _ezDbCommit = _lib.lookupFunction<Int32 Function(Uint64), int Function(int)>('ez_dbcommit');    

    // Group E
    _ezSetStateObserver = _lib
        .lookupFunction<
          Void Function(Pointer<NativeFunction<EzStateObserverNative>>),
          void Function(Pointer<NativeFunction<EzStateObserverNative>>)
        >('ez_set_state_observer');
    _ezDbDebugDumpWorkarea = _lib.lookupFunction<Void Function(Uint64), void Function(int)>('ez_db_debug_dump_workarea');
    _ezDbPurgeDuplicates = _lib.lookupFunction<Int32 Function(Uint64, Uint32, Uint64), int Function(int, int, int)>(
      'ez_dbpurge_duplicates',
    );
    _ezDbExtractDuplicates = _lib.lookupFunction<Int32 Function(Uint64, Uint32), int Function(int, int)>('ez_dbextract_duplicates');
    _ezDbDumpRecord = _lib.lookupFunction<Void Function(Uint64, Pointer<Void>), void Function(int, Pointer<Void>)>(
      'ez_db_dump_record',
    );
  }

  // =====================================================================
  // 🚀 [5. High-Level Public APIs]
  // =====================================================================

  // --- Group A: Initialization, Creation, and Storage Management ---

  /// Initializes the underlying EZ_ENGINE I/O core.
  int ioInit({int mode = -1, int slotCount = 0, int blockSize = 0}) {
    return _ezIoInit(mode, slotCount, blockSize);
  }

  /// Unified Creation: Synchronously builds database file and default index
  int create(String path, List<EzField> fields) {
    return using((arena) {
      final pathPtr = path.toNativeUtf8(allocator: arena);
      final mapPtr = fields.toNativeMap(arena);
      return _ezDbCreate(pathPtr, mapPtr);
    });
  }

  /// Creates an index tag on the specified database table
  int createIndex(int handle, String tagName, String fieldsStr, {bool isUnique = false}) {
    return using((arena) {
      final tagPtr = tagName.toNativeUtf8(allocator: arena);
      final fieldsPtr = fieldsStr.toNativeUtf8(allocator: arena);
      return _ezDbCreateIndex(handle, tagPtr, fieldsPtr, isUnique);
    });
  }

  /// Schema Evolution: Alters table structure and migrates data
  int alter(int handle, String path, Pointer<EzFieldMap> newMap, Pointer<EzMigrateReport> report) {
    return using((arena) {
      final pathPtr = path.toNativeUtf8(allocator: arena);
      return _ezDbAlter(handle, pathPtr, newMap, report);
    });
  }

  /// Recovery: Reconstructs database headers and indexes from existing files
  int reconstruct(int handle, String path, Pointer<EzMigrateReport> report) {
    return using((arena) {
      final pathPtr = path.toNativeUtf8(allocator: arena);
      return _ezDbReconstruct(handle, pathPtr, report);
    });
  }

  /// Opens database dataset and returns WorkArea handle
  int use(String path, Pointer<EzMigrateReport> report) {
    return using((arena) {
      final pathPtr = path.toNativeUtf8(allocator: arena);
      return _ezDbUse(pathPtr, report);
    });
  }

  /// Closes database handle
  int close(int handle) => _ezDbClose(handle);

  /// Closes all active database handles
  int closeAll() => _ezDbCloseAll();

  /// Sets auto-vacuum threshold parameters
  void setVacuum(int handle, double threshold, int minDeleted) {
    _ezDbSetVacumm(handle, threshold, minDeleted);
  }

  // --- Group B: Navigation and State ---

  int goTop(int handle) => _ezDbGoTop(handle);
  int goBottom(int handle) => _ezDbGoBottom(handle);
  int skip(int handle, int count) => _ezDbSkip(handle, count);
  int goTo(int handle, int recNo) => _ezDbGoTo(handle, recNo);

  bool isEof(int handle) => _ezDbEof(handle);
  bool isBof(int handle) => _ezDbBof(handle);
  bool isFound(int handle) => _ezDbFound(handle);

  int getRecNo(int handle) => _ezDbRecNo(handle);
  int getLastRec(int handle) => _ezDbLastRec(handle);
  int getRecSiz(int handle) => _ezDbRecSiz(handle);

  int getRecordSize(int handle) => _getRecordSize(handle);
  int getRecordCount(int handle) => _getRecordCount(handle);
  int getCurrentRec(int handle) => _getCurrentRec(handle);

  // --- Group C: Data Manipulation and Search ---

  /// Synchronous array-based seek by Index Tag Name
  bool seekByName(int handle, String tagName, List<String> keys) {
    return using((arena) {
      final tagPtr = tagName.toNativeUtf8(allocator: arena);
      final ptrArray = arena<Pointer<Void>>(keys.length);
      for (var i = 0; i < keys.length; i++) {
        ptrArray[i] = keys[i].toNativeUtf8(allocator: arena).cast<Void>();
      }
      return _ezDbSeekByTagNameArray(handle, tagPtr, ptrArray) == 0;
    });
  }

  /// Synchronous array-based seek by Index Tag ID
  bool seekById(int handle, int tagId, List<String> keys) {
    return using((arena) {
      final ptrArray = arena<Pointer<Void>>(keys.length);
      for (var i = 0; i < keys.length; i++) {
        ptrArray[i] = keys[i].toNativeUtf8(allocator: arena).cast<Void>();
      }
      return _ezDbSeekByTagIdArray(handle, tagId, ptrArray) == 0;
    });
  }

  /// Locates field value in unindexed or indexed dataset
  int locate(int handle, String fieldName, String targetValue, {bool partialMatch = false}) {
    return using((arena) {
      final namePtr = fieldName.toNativeUtf8(allocator: arena);
      final valPtr = targetValue.toNativeUtf8(allocator: arena);
      return _ezDbLocate(handle, namePtr, valPtr.cast<Void>(), partialMatch);
    });
  }

  /// Appends delimited text record directly (1:1 mapped to C ez_dbappend)
  int append(int handle, String data, {int recCount = 1, String delimiter = '|'}) {
    return using((arena) {
      final dataPtr = data.toNativeUtf8(allocator: arena);
      final delPtr = delimiter.toNativeUtf8(allocator: arena);
      return _ezDbAppend(handle, dataPtr.cast<Void>(), recCount, delPtr);
    });
  }

  /// Replaces current row with delimited text record (1:1 mapped to C ez_dbrowreplace)
  int rowReplace(int handle, String data, {String delimiter = '|'}) {
    return using((arena) {
      final dataPtr = data.toNativeUtf8(allocator: arena);
      final delPtr = delimiter.toNativeUtf8(allocator: arena);
      return _ezDbRowReplace(handle, dataPtr.cast<Void>(), delPtr);
    });
  }

  /// Inserts delimited text record at current position (1:1 mapped to C ez_dbinsert)
  int insert(int handle, String data, {int recCount = 1, String delimiter = '|'}) {
    return using((arena) {
      final dataPtr = data.toNativeUtf8(allocator: arena);
      final delPtr = delimiter.toNativeUtf8(allocator: arena);
      return _ezDbInsert(handle, dataPtr.cast<Void>(), recCount, delPtr);
    });
  }

  /// Field-level update: Updates a specific field value by field name (1:1 mapped to C ez_dbreplace)
  int replace(int handle, String fieldName, String value) {
    return using((arena) {
      final namePtr = fieldName.toNativeUtf8(allocator: arena);
      final valPtr = value.toNativeUtf8(allocator: arena);
      return _ezDbReplace(handle, namePtr, valPtr.cast<Void>());
    });
  }

  /// Low-level record fetch into native buffer
  int getRecord(int handle, Pointer<Void> buffer, int bufferSize, {bool includeDeleted = false}) {
    return _ezGetRecord(handle, buffer, bufferSize, includeDeleted);
  }

  /// Reads physical record and maps directly to a custom Dart Model Class
  T? readModel<T>(int handle, T Function(EzRecordReader reader) mapper, {bool includeDeleted = false}) {
    final reader = readRecord(handle, includeDeleted: includeDeleted);
    if (reader == null) return null;
    return mapper(reader);
  }

  /// Reads current physical record directly as a pure Dart RecordReader
  EzRecordReader? readRecord(int handle, {bool includeDeleted = false}) {
    final recSize = getRecordSize(handle);
    if (recSize == 0) return null;

    return using((arena) {
      final nativeBuf = arena<Uint8>(recSize);
      final status = _ezGetRecord(handle, nativeBuf.cast<Void>(), recSize, includeDeleted);
      if (status != 0) return null;

      final bytes = Uint8List.fromList(nativeBuf.asTypedList(recSize));
      return EzRecordReader(bytes);
    });
  }

  bool isDeleted(int handle) => _ezDbDeleted(handle);
  int deleteRecord(int handle) => _ezDbDelete(handle);

  /// Purges soft-deleted records from the database file
  int pack(int handle, String path) {
    return using((arena) {
      final pathPtr = path.toNativeUtf8(allocator: arena);
      return _ezDbPack(handle, pathPtr);
    });
  }

  int commit(int handle) => _ezDbCommit(handle);

  // --- Group D: Utility and Security Defense ---

  double getProgress() => _ezCoreGetProgress();

  int verifySchema(Pointer<Void> wa, int expectedHash) {
    return _ezDbVerifySchema(wa, expectedHash);
  }

  // --- Group E: Event Observation and State Monitoring ---

  void setStateObserver(Pointer<NativeFunction<EzStateObserverNative>> cb) {
    _ezSetStateObserver(cb);
  }

  void dumpWorkarea(int handle) {
    _ezDbDebugDumpWorkarea(handle);
  }

  int purgeDuplicates(int handle, int tagId, int keepRowId) {
    return _ezDbPurgeDuplicates(handle, tagId, keepRowId);
  }

  int extractDuplicates(int handle, int tagId) {
    return _ezDbExtractDuplicates(handle, tagId);
  }

  void dumpRecord(int handle, Pointer<Void> recordPayload) {
    _ezDbDumpRecord(handle, recordPayload);
  }
}
