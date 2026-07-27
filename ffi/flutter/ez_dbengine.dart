// ignore_for_all: unused_field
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
  /// Automatically calculates sequential byte offsets for physical record alignment.
  Pointer<EzFieldMap> toNativeMap(Arena arena) {
    final mapArray = arena<EzFieldMap>(length + 1);
    int currentOffset = 0;

    for (var i = 0; i < length; i++) {
      final f = this[i];
      final nameBytes = f.name.codeUnits;

      for (var j = 0; j < 16; j++) {
        mapArray[i].name[j] = (j < nameBytes.length && j < 15) ? nameBytes[j] : 0;
      }

      mapArray[i].type = f.type.codeUnitAt(0);
      mapArray[i].len = f.len;
      mapArray[i].dec = f.dec;
      mapArray[i].offset = currentOffset;
      currentOffset += f.len;
    }

    return mapArray;
  }
}

// =====================================================================
// 🚀 [2. Physical Struct Alignment: Aligned with ez_def.h / ez_engine.h]
// =====================================================================

@Packed(1)
sealed class EzFieldMap extends Struct {
  @Array(16)
  external Array<Uint8> name;
  @Uint8()
  external int type;
  @Uint8()
  external int len;
  @Uint8()
  external int dec;
  @Uint16()
  external int offset;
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

@Packed(1)
sealed class EzResultSet extends Struct {
  external Pointer<Void> dataPtr;
  @Uint32()
  external int actualCount;
  @Uint32()
  external int totalBytes;
  @Uint32()
  external int reserved;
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

  /// Reads plain ASCII text string by offset and length (extracts & trims)
  String stringAt(int offset, int length) {
    if (offset + length > _data.length) return '';
    final sub = _data.sublist(offset, offset + length);
    return String.fromCharCodes(sub).trimRight();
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
// 🚀 [4. Primary Engine Wrapper Class]
// =====================================================================

/// EzDB Engine Core Interface
///
/// **QUICK START & RECOMMENDED USAGE GUIDE:**
///
/// ```dart
/// // 1. Declare database schema using C-like EzField syntax:
/// final fields = [
///   EzField("date",         'C', 10),
///   EzField("code",         'C', 12),
///   EzField("trade_volume", 'N', 10),
///   EzField("trade_amount", 'N', 12, 2),
/// ];
///
/// // 2. Create and open database:
/// final db = EzDB();
/// db.create('daily_table.ebf', fields);
/// final handle = db.use('daily_table.ebf', nullptr);
///
/// // 3. Build index tags on table:
/// db.createIndex(handle, 'TAG_CODE', 'code', isUnique: false);
/// db.createIndex(handle, 'TAG_COMP', 'date,code', isUnique: true);
///
/// // 4. Search records using tag name or tag ID:
/// bool foundByName = db.seekByName(handle, 'TAG_CODE', ['2330']);
/// bool foundById   = db.seekById(handle, 1, ['2026-07-26', '2330']);
///
/// // 5. Encapsulate byte offsets into a Dart Data Model:
/// class DailyRecord {
///   final String date;
///   final String code;
///   final int volume;
///   final double amount;
///
///   DailyRecord.fromRecord(EzRecordReader record)
///       : date   = record.stringAt(0, 10),
///         code   = record.stringAt(10, 12),
///         volume = record.intAt(22, 10),
///         amount = record.doubleAt(32, 12);
/// }
///
/// // 6. Fetch typed models directly in Flutter UI/Logic:
/// final DailyRecord? record = db.readModel(handle, DailyRecord.fromRecord);
/// if (record != null) {
///   print('Date: ${record.date}, Volume:${record.volume}');
/// }
/// ```

class EzDB {
  late DynamicLibrary _lib;

  // --- Group A: Initialization, WorkArea, and Storage Management ---
  late int Function(int) _ezIoInit;
  late int Function(Pointer<EzFieldMap>) _ezCreateStorage;
  late int Function(Pointer<Utf8>, Pointer<EzFieldMap>) _ezDbCreate;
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

  // --- Group D: Batch Data Delivery ---
  late int Function(int, Pointer<EzResultSet>, Pointer<Void>) _ezDbGetBatchAlloc;
  late void Function(Pointer<EzResultSet>) _ezFreeResult;

  // --- Group E: Utility and Security Defense ---
  late double Function() _ezCoreGetProgress;
  late int Function(Pointer<Void>, int) _ezDbVerifySchema;

  // --- Group F: Cross-Platform I/O and Tools ---
  late int Function(Pointer<Void>, int, Pointer<Void>, int) _platformReadRaw;
  late int Function(Pointer<Void>, int, Pointer<Void>, int) _platformWriteRaw;
  late int Function(Pointer<Void>, Pointer<Void>, int) _ezUtilComputeHash;
  late void Function(Pointer<Uint8>, int) _ezUtilPadBlank;
  late int Function(Pointer<Utf8>, Pointer<Utf8>) _ezUtilFileReplace;
  late int Function(int, Pointer<Utf8>, int) _ezDbMountIndex;
  late int Function(int, Pointer<Void>, Pointer<Uint32>, int, bool) _ezDbGetRecordVector;
  late int Function(Pointer<Utf8>) _ezHandshakeVerify;
  late int Function(Pointer<Utf8>) _ezHandshakeGenerate;
  late int Function(int, Pointer<Utf8>, Pointer<Utf8>, bool) _ezDbCreateIndex;

  // --- Group G: Event Observation and State Monitoring ---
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
    _ezIoInit = _lib.lookupFunction<Int32 Function(Int32), int Function(int)>('ez_io_init');
    _ezCreateStorage =
        _lib.lookupFunction<Int32 Function(Pointer<EzFieldMap>), int Function(Pointer<EzFieldMap>)>('ez_createstorage');
    _ezDbCreate =
        _lib.lookupFunction<Int32 Function(Pointer<Utf8>, Pointer<EzFieldMap>), int Function(Pointer<Utf8>, Pointer<EzFieldMap>)>(
            'ez_dbcreate');
    _ezDbAlter = _lib.lookupFunction<Int32 Function(Uint64, Pointer<Utf8>, Pointer<EzFieldMap>, Pointer<EzMigrateReport>),
        int Function(int, Pointer<Utf8>, Pointer<EzFieldMap>, Pointer<EzMigrateReport>)>('ez_dbalter');
    _ezDbReconstruct = _lib.lookupFunction<Int32 Function(Uint64, Pointer<Utf8>, Pointer<EzMigrateReport>),
        int Function(int, Pointer<Utf8>, Pointer<EzMigrateReport>)>('ez_db_reconstruct');
    _ezDbUse = _lib.lookupFunction<Uint64 Function(Pointer<Utf8>, Pointer<EzMigrateReport>),
        int Function(Pointer<Utf8>, Pointer<EzMigrateReport>)>('ez_dbuse');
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
    _ezDbSeekByTagNameArray = _lib.lookupFunction<Int32 Function(Uint64, Pointer<Utf8>, Pointer<Pointer<Void>>),
        int Function(int, Pointer<Utf8>, Pointer<Pointer<Void>>)>('ez_dbseek_by_tag_array');
    _ezDbSeekByTagIdArray =
        _lib.lookupFunction<Int32 Function(Uint64, Uint32, Pointer<Pointer<Void>>), int Function(int, int, Pointer<Pointer<Void>>)>(
            'ez_dbseek_by_tag_id_array');
    _ezDbLocate = _lib.lookupFunction<Int32 Function(Uint64, Pointer<Utf8>, Pointer<Void>, Bool),
        int Function(int, Pointer<Utf8>, Pointer<Void>, bool)>('ez_dblocate');
    _ezDbAppend = _lib.lookupFunction<Int32 Function(Uint64, Pointer<Void>, Uint32, Pointer<Utf8>),
        int Function(int, Pointer<Void>, int, Pointer<Utf8>)>('ez_dbappend');
    _ezDbRowReplace =
        _lib.lookupFunction<Int32 Function(Uint64, Pointer<Void>, Pointer<Utf8>), int Function(int, Pointer<Void>, Pointer<Utf8>)>(
            'ez_dbrowreplace');
    _ezDbInsert = _lib.lookupFunction<Int32 Function(Uint64, Pointer<Void>, Uint32, Pointer<Utf8>),
        int Function(int, Pointer<Void>, int, Pointer<Utf8>)>('ez_dbinsert');
    _ezDbReplace =
        _lib.lookupFunction<Int32 Function(Uint64, Pointer<Utf8>, Pointer<Void>), int Function(int, Pointer<Utf8>, Pointer<Void>)>(
            'ez_dbreplace');
    _ezGetRecord =
        _lib.lookupFunction<Int32 Function(Uint64, Pointer<Void>, Uint32, Bool), int Function(int, Pointer<Void>, int, bool)>(
            'ez_get_record');
    _ezDbDeleted = _lib.lookupFunction<Bool Function(Uint64), bool Function(int)>('ez_dbdeleted');
    _ezDbDelete = _lib.lookupFunction<Int32 Function(Uint64), int Function(int)>('ez_dbdelete');
    _ezDbPack = _lib.lookupFunction<Int32 Function(Uint64, Pointer<Utf8>), int Function(int, Pointer<Utf8>)>('ez_dbpack');
    _ezDbCommit = _lib.lookupFunction<Int32 Function(Uint64), int Function(int)>('ez_dbcommit');

    // Group D
    _ezDbGetBatchAlloc = _lib.lookupFunction<Int32 Function(Uint64, Pointer<EzResultSet>, Pointer<Void>),
        int Function(int, Pointer<EzResultSet>, Pointer<Void>)>('ez_dbget_batch_alloc');
    _ezFreeResult = _lib.lookupFunction<Void Function(Pointer<EzResultSet>), void Function(Pointer<EzResultSet>)>('ez_free_result');

    // Group E
    _ezCoreGetProgress = _lib.lookupFunction<Double Function(), double Function()>('ez_core_get_progress');
    _ezDbVerifySchema =
        _lib.lookupFunction<Int32 Function(Pointer<Void>, Uint32), int Function(Pointer<Void>, int)>('ez_db_verify_schema');

    // Group F
    _platformReadRaw = _lib.lookupFunction<Int32 Function(Pointer<Void>, Uint64, Pointer<Void>, Uint32),
        int Function(Pointer<Void>, int, Pointer<Void>, int)>('_platform_read_raw');
    _platformWriteRaw = _lib.lookupFunction<Int32 Function(Pointer<Void>, Uint64, Pointer<Void>, Uint32),
        int Function(Pointer<Void>, int, Pointer<Void>, int)>('_platform_write_raw');
    _ezUtilComputeHash =
        _lib.lookupFunction<Uint64 Function(Pointer<Void>, Pointer<Void>, Uint32), int Function(Pointer<Void>, Pointer<Void>, int)>(
            'ez_util_compute_hash');
    _ezUtilPadBlank =
        _lib.lookupFunction<Void Function(Pointer<Uint8>, Uint32), void Function(Pointer<Uint8>, int)>('ez_util_pad_blank');
    _ezUtilFileReplace =
        _lib.lookupFunction<Int32 Function(Pointer<Utf8>, Pointer<Utf8>), int Function(Pointer<Utf8>, Pointer<Utf8>)>(
            'ez_util_file_replace');
    _ezDbMountIndex = _lib
        .lookupFunction<Int32 Function(Uint64, Pointer<Utf8>, Uint32), int Function(int, Pointer<Utf8>, int)>('ez_db_mount_index');
    _ezDbGetRecordVector = _lib.lookupFunction<Int32 Function(Uint64, Pointer<Void>, Pointer<Uint32>, Uint32, Bool),
        int Function(int, Pointer<Void>, Pointer<Uint32>, int, bool)>('ez_db_get_record_vector');
    _ezHandshakeVerify = _lib.lookupFunction<Int32 Function(Pointer<Utf8>), int Function(Pointer<Utf8>)>('ez_handshake_verify');
    _ezHandshakeGenerate = _lib.lookupFunction<Int32 Function(Pointer<Utf8>), int Function(Pointer<Utf8>)>('ez_handshake_generate');
    _ezDbCreateIndex = _lib.lookupFunction<Int32 Function(Uint64, Pointer<Utf8>, Pointer<Utf8>, Bool),
        int Function(int, Pointer<Utf8>, Pointer<Utf8>, bool)>('ez_dbcreate_index');

    // Group G
    _ezSetStateObserver = _lib.lookupFunction<Void Function(Pointer<NativeFunction<EzStateObserverNative>>),
        void Function(Pointer<NativeFunction<EzStateObserverNative>>)>('ez_set_state_observer');
    _ezDbDebugDumpWorkarea = _lib.lookupFunction<Void Function(Uint64), void Function(int)>('ez_db_debug_dump_workarea');
    _ezDbPurgeDuplicates =
        _lib.lookupFunction<Int32 Function(Uint64, Uint32, Uint64), int Function(int, int, int)>('ez_dbpurge_duplicates');
    _ezDbExtractDuplicates = _lib.lookupFunction<Int32 Function(Uint64, Uint32), int Function(int, int)>('ez_dbextract_duplicates');
    _ezDbDumpRecord =
        _lib.lookupFunction<Void Function(Uint64, Pointer<Void>), void Function(int, Pointer<Void>)>('ez_db_dump_record');
  }

  // =====================================================================
  // 🚀 [5. High-Level Public APIs]
  // =====================================================================

  /// Creates a database using EzField list directly with automatic offsets calculation
  int create(String path, List<EzField> fields) {
    return using((arena) {
      final pathPtr = path.toNativeUtf8(allocator: arena);
      final mapPtr = fields.toNativeMap(arena);
      return _ezDbCreate(pathPtr, mapPtr);
    });
  }

  /// Reads physical record and maps directly to a custom Dart Model Class.
  ///
  /// Example:
  /// ```dart
  /// final DailyRecord? model = db.readModel(handle, DailyRecord.fromRecord);
  /// ```
  T? readModel<T>(int handle, T Function(EzRecordReader reader) mapper, {bool includeDeleted = false}) {
    final reader = readRecord(handle, includeDeleted: includeDeleted);
    if (reader == null) return null;
    return mapper(reader);
  }

  /// Reads current physical record directly as a pure Dart RecordReader.
  /// Native pointer is automatically allocated and freed inside Arena.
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

  /// Opens database dataset and returns WorkArea handle
  int use(String path, Pointer<EzMigrateReport> report) {
    return using((arena) {
      final pathPtr = path.toNativeUtf8(allocator: arena);
      return _ezDbUse(pathPtr, report);
    });
  }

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

  /// Appends plain text record with delimiter
  int appendText(int handle, String data, {String delimiter = '|'}) {
    return using((arena) {
      final dataPtr = data.toNativeUtf8(allocator: arena);
      final delPtr = delimiter.toNativeUtf8(allocator: arena);
      return _ezDbAppend(handle, dataPtr.cast<Void>(), 1, delPtr);
    });
  }

  /// Appends raw binary payload directly from Dart Uint8List
  int appendBytes(int handle, Uint8List bytes, {int recCount = 1}) {
    return using((arena) {
      final nativeBuf = arena<Uint8>(bytes.length);
      nativeBuf.asTypedList(bytes.length).setAll(0, bytes);
      return _ezDbAppend(handle, nativeBuf.cast<Void>(), recCount, nullptr);
    });
  }

  // Basic Engine Navigation Helpers
  int getRecordSize(int handle) => _getRecordSize(handle);
  int getRecordCount(int handle) => _getRecordCount(handle);
  int getCurrentRec(int handle) => _getCurrentRec(handle);
  int getRecNo(int handle) => _ezDbRecNo(handle);
  bool isEof(int handle) => _ezDbEof(handle);

  int goTop(int handle) => _ezDbGoTop(handle);
  int goBottom(int handle) => _ezDbGoBottom(handle);
  int skip(int handle, int count) => _ezDbSkip(handle, count);
  int goTo(int handle, int recNo) => _ezDbGoTo(handle, recNo);

  int commit(int handle) => _ezDbCommit(handle);
  int close(int handle) => _ezDbClose(handle);
  int closeAll() => _ezDbCloseAll();
}
