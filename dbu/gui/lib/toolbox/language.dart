/*
 * Copyrights (c) 2026 ezLink.io All rights reserved.
 * This source code may not be redistributed without the copyright owner's
 * written consent.
 *
 * @ Author : CHI-HSIUNG YANG
 * @ File   : language.dart
 */

library toolbox;

import 'dart:convert';
import 'package:flutter/services.dart';
import 'ez_output.dart';

class Language {
  static final Language _language = Language._internal();
  Language._internal();

  static Language get instance => _language;

  Map<String, dynamic>? data;
  String _code = 'zh_TW';

  /// Set target language code (e.g., 'zh_TW', 'en_US')
  void setLanguage(String code) {
    _code = (code.length != 5) ? "en_US" : code;
    ezOutput('[訊息] 目前的語系設定 : $_code');
  }

  String getLanguage() {
    return _code;
  }

  bool support() {
    if (null == data) return false;
    return (data!.isNotEmpty);
  }

  /// Check whether specified language file exists in rootBundle
  Future<bool> existsLanguage(String path) async {
    try {
      String dataResult = await rootBundle.loadString(path);
      return dataResult.isNotEmpty;
    } catch (_) {
      return false;
    }
  }

  /// Load localized JSON dictionary file from assets/language/
  Future<bool> loadData() async {
    if (null != data) {
      ezOutput('[訊息] 有殘存語系資料, 先清除');
      data!.clear();
      data = null;
    }

    // Path aligned with assets/language/<code.json>
    String strFile = 'assets/language/$_code.json';
    ezOutput('[訊息] 語系訊息字串檔案 => $strFile');

    if (!await existsLanguage(strFile)) {
      ezOutput('[訊息] 語系檔案不存在, 使用英語語系 => ($strFile)');
      strFile = 'assets/language/en_US.json';
    }

    try {
      String dataResult = await rootBundle.loadString(strFile);
      data = json.decode(dataResult);
      ezOutput('[訊息] 語系資料載入完成, 筆數 => ${data?.length}');
      return (data != null && data!.isNotEmpty);
    } catch (e) {
      ezOutput('[錯誤] 解析語系 JSON 發生例外 => $e');
      return false;
    }
  }

  /// Retrieve localized string value by key
  String getValue(String key) {
    if (null == data) {
      ezOutput('[訊息] 語系字串沒有被載入!! 無法取得字串.');
      return key;
    }
    if (!data!.containsKey(key)) {
      ezOutput('[訊息] 語系字串表沒有這個資料!! => $key');
      return key;
    }
    return data![key].toString();
  }
}
