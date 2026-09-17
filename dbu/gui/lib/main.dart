/*
 * Copyrights (c) 2026 ezLink.io All rights reserved.
 * @ Author : CHI-HSIUNG YANG
 * @ File   : main.dart
 */

import 'dart:async';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter/foundation.dart';
import 'package:window_manager/window_manager.dart';
import 'services/db_service.dart';
import 'toolbox/ez_output.dart';
import 'toolbox/language.dart';
import 'toolbox/toolbox.dart';
import './rotues.dart';

final ToolBox toolbox = ToolBox.instance;
final Language language = Language.instance;
final DbService dbService = DbService.instance;

bool _reentry = false;

void main(List<String> args) {
  runZonedGuarded(() async {
    WidgetsFlutterBinding.ensureInitialized();

    final bool isDesktop = defaultTargetPlatform == TargetPlatform.windows ||
        defaultTargetPlatform == TargetPlatform.linux ||
        defaultTargetPlatform == TargetPlatform.macOS;

    // 1. Desktop 視窗管理器初始化
    if (isDesktop) {
      await windowManager.ensureInitialized();
      WindowOptions windowOptions = const WindowOptions(
        size: Size(1280, 800),
        center: true,
        backgroundColor: Colors.transparent,
        skipTaskbar: false,
        titleBarStyle: TitleBarStyle.hidden,
      );

      windowManager.waitUntilReadyToShow(windowOptions, () async {
        await windowManager.setResizable(true);
        await windowManager.show();
        await windowManager.focus();
      });
    }

    if (_reentry) {
      ezOutput("[訊息] 重進入忽略");
      return;
    }

    const SystemUiOverlayStyle systemUiOverlayStyle = SystemUiOverlayStyle(
      statusBarColor: Colors.transparent,
    );
    SystemChrome.setSystemUIOverlayStyle(systemUiOverlayStyle);

    _reentry = true;

    // 2. 行動端系統樣式與方向配置（桌面端不限制旋轉）
    if (!isDesktop) {
      await ToolBox.redoSystemStyle();
      // 支援方向：保留旋轉能力，由後續各 Page 自行決定直橫向或自適應
      await SystemChrome.setPreferredOrientations(<DeviceOrientation>[
        DeviceOrientation.portraitUp,
        DeviceOrientation.portraitDown,
        DeviceOrientation.landscapeLeft,
        DeviceOrientation.landscapeRight,
      ]);
    }

    // 3. 原生平台目錄配置
    toolbox.getPlatformSupport(false);
    await toolbox.setDocDir();

    // 4. 網路連線診斷
    if (await toolbox.getInternetConnect()) {
      ezOutput("[訊息] 已連線至網際網路");
    } else {
      ezOutput("[訊息] 尚未連線至網路");
    }

    // 5. 行動端語系偵測
    if (defaultTargetPlatform == TargetPlatform.android ||
        defaultTargetPlatform == TargetPlatform.iOS) {
      await toolbox.getLocalInfo();
    }
    language.setLanguage(toolbox.languageFile);
    await language.loadData();

    String strToday = toolbox.getToday();
    ezOutput('[訊息] 本日 = $strToday');

    String? initialFilePath;
    if (args.isNotEmpty && args.first.toLowerCase().endsWith('.ebf')) {
      initialFilePath = args.first;
    }

    runApp(
      Routes(
        key: const Key('ez_db_routes_root'),
        strInitialFilePath: initialFilePath,
      ),
    );
  }, (Object error, StackTrace stackTrace) {
    ezOutput('[錯誤] 發生例外中斷');
    ezOutput('>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>');
    ezOutput('錯誤代碼 : $error');
    ezOutput('錯誤來源 : $stackTrace');
  });
}