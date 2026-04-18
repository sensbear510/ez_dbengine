// ignore_for_all: unused_field
import 'dart:ffi';
import 'dart:io';
import 'package:ffi/ffi.dart';

// --- [1. 物理結構體對位：對齊 ez_def.h] ---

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

// --- [2. 引擎類別封裝] ---

class EzDB {
  late DynamicLibrary _lib;

  // 函式指標定義
  late int Function(Pointer<Utf8>, Pointer<EzFieldMap>) _ezDbCreate;
  late int Function(Pointer<Utf8>, Pointer<EzMigrateReport>) _ezDbUse;
  late int Function(int) _ezDbClose;
  late int Function() _ezDbCloseAll;
  late int Function(int) _ezDbSelect;

  // 導航與狀態
  late void Function(int) _ezDbGoTop;
  late void Function(int) _ezDbGoBottom;
  late void Function(int, int) _ezDbSkip;
  late void Function(int, int) _ezDbGoTo;
  late bool Function(int) _ezDbEof;
  late int Function(int) _ezDbRecNo;
  late int Function(int) _ezDbLastRec;

  // 原子化搜尋與寫入
  late int Function(int, int, Pointer<Pointer<Void>>) _ezDbSeekArray;
  late int Function(int, Pointer<Utf8>, int, Pointer<Utf8>) _ezDbAppend;
  late int Function(int) _ezDbCommit;

  EzDB() {
    _lib = Platform.isWindows ? DynamicLibrary.open('ez_dbengine.dll') : DynamicLibrary.open('libez_dbengine.so');

    _initFunctions();
  }

  void _initFunctions() {
    _ezDbCreate =
        _lib.lookupFunction<Int32 Function(Pointer<Utf8>, Pointer<EzFieldMap>), int Function(Pointer<Utf8>, Pointer<EzFieldMap>)>(
            'ez_dbcreate');
    _ezDbUse = _lib.lookupFunction<Uint64 Function(Pointer<Utf8>, Pointer<EzMigrateReport>),
        int Function(Pointer<Utf8>, Pointer<EzMigrateReport>)>('ez_dbuse');
    _ezDbClose = _lib.lookupFunction<Int32 Function(Uint64), int Function(int)>('ez_dbclose');
    _ezDbCloseAll = _lib.lookupFunction<Int32 Function(), int Function()>('ez_dbclose_all');
    _ezDbSelect = _lib.lookupFunction<Int32 Function(Uint64), int Function(int)>('ez_dbselect');

    _ezDbGoTop = _lib.lookupFunction<Void Function(Uint64), void Function(int)>('ez_dbgotop');
    _ezDbGoBottom = _lib.lookupFunction<Void Function(Uint64), void Function(int)>('ez_dbgobottom');
    _ezDbSkip = _lib.lookupFunction<Void Function(Uint64, Int32), void Function(int, int)>('ez_dbskip');
    _ezDbGoTo = _lib.lookupFunction<Void Function(Uint64, Uint64), void Function(int, int)>('ez_dbgoto');

    _ezDbEof = _lib.lookupFunction<Bool Function(Uint64), bool Function(int)>('ez_db_eof');
    _ezDbRecNo = _lib.lookupFunction<Int64 Function(Uint64), int Function(int)>('ez_db_recno');
    _ezDbLastRec = _lib.lookupFunction<Int64 Function(Uint64), int Function(int)>('ez_db_lastrec');

    _ezDbSeekArray =
        _lib.lookupFunction<Int32 Function(Uint64, Uint32, Pointer<Pointer<Void>>), int Function(int, int, Pointer<Pointer<Void>>)>(
            'ez_dbseek_by_tag_id_array');
    _ezDbAppend = _lib.lookupFunction<Int32 Function(Uint64, Pointer<Utf8>, Int32, Pointer<Utf8>),
        int Function(int, Pointer<Utf8>, int, Pointer<Utf8>)>('ez_dbappend');
    _ezDbCommit = _lib.lookupFunction<Int32 Function(Uint64), int Function(int)>('ez_dbcommit');
  }

  // --- [3. 高層正直介面] ---

  /// 開啟資料庫，回傳 64-bit DNA 指紋 h
  int use(String path, Pointer<EzMigrateReport> report) {
    final pathPtr = path.toNativeUtf8();
    try {
      return _ezDbUse(pathPtr, report);
    } finally {
      calloc.free(pathPtr);
    }
  }

  /// 🌟 原子化陣列搜尋：無需 setOrder，自動校準
  bool seek(int h, int tagId, List<String> keys) {
    final ptrArray = calloc<Pointer<Void>>(keys.length);
    final List<Pointer<Utf8>> utf8Pointers = [];
    try {
      for (var i = 0; i < keys.length; i++) {
        final p = keys[i].toNativeUtf8();
        utf8Pointers.add(p);
        ptrArray[i] = p.cast<Void>();
      }
      return _ezDbSeekArray(h, tagId, ptrArray) == 0;
    } finally {
      for (var p in utf8Pointers) calloc.free(p);
      calloc.free(ptrArray);
    }
  }

  /// 新增紀錄
  int append(int h, String data, {String delimiter = '|'}) {
    final dataPtr = data.toNativeUtf8();
    final delPtr = delimiter.toNativeUtf8();
    try {
      return _ezDbAppend(h, dataPtr, 1, delPtr);
    } finally {
      calloc.free(dataPtr);
      calloc.free(delPtr);
    }
  }

  int getRecNo(int h) => _ezDbRecNo(h);
  void goTop(int h) => _ezDbGoTop(h);
  void commit(int h) => _ezDbCommit(h);
  int close(int h) => _ezDbClose(h);
}
