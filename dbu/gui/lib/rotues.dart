/*
 * Copyrights (c) 2026 ezLink.io All rights reserved.
 * @ Author : CHI-HSIUNG YANG
 * @ File   : routes.dart
 */

import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'theme/app_theme.dart';
import 'toolbox/language.dart';
import 'toolbox/toolbox.dart';

// 三大核心形態頁面
import 'views/desktop/desktop_main_page.dart';
import 'views/mobile/phone_main_page.dart';
import 'views/tablet/pad_main_page.dart';
import 'views/splash_screen.dart';

final ToolBox toolbox = ToolBox.instance;
final Language language = Language.instance;

/// 頂層分流進入點
class PlatformEntryPage extends StatelessWidget {
  final String? strInitialFilePath;
  const PlatformEntryPage({super.key, this.strInitialFilePath});

  @override
  Widget build(BuildContext context) {
    // 1. 原生桌面平台 (Windows / Linux / macOS)
    if (defaultTargetPlatform == TargetPlatform.windows ||
        defaultTargetPlatform == TargetPlatform.linux ||
        defaultTargetPlatform == TargetPlatform.macOS) {
      return DesktopMainPage(
        key: const Key('ez_db_desktop_main'),
        strInitialFilePath: strInitialFilePath,
      );
    }

    // 2. 行動與平板設備 (Android / iOS)
    // 以最短邊 600dp 作為 Phone 與 Pad 的分水嶺
    final double shortestSide = MediaQuery.of(context).size.shortestSide;
    final bool isPad = shortestSide >= 600;

    if (isPad) {
      return PadMainPage(
        key: const Key('ez_db_pad_main'),
        strInitialFilePath: strInitialFilePath,
      );
    }

    return PhoneMainPage(
      key: const Key('ez_db_phone_main'),
      strInitialFilePath: strInitialFilePath,
    );
  }
}

/// Global Route Table
final Map<String, WidgetBuilder> _routes = <String, WidgetBuilder>{
  SplashScreen.routeName: (BuildContext context) =>
      const SplashScreen(key: Key('ez_db_splash_screen')),
  '/workbench': (BuildContext context) =>
      const PlatformEntryPage(),
};

class Routes extends StatelessWidget {
  final String? strInitialFilePath;
  const Routes({
    super.key,
    this.strInitialFilePath,
  });

  @override
  Widget build(BuildContext context) {
    return MaterialApp(
      key: const Key('ez_db_app_material'),
      navigatorKey: toolbox.navigatorKey,
      title: language.getValue('TITLE'),
      debugShowCheckedModeBanner: false,

      // 全平台統一套用相同色彩與 Token
      theme: AppTheme.lightTheme,
      darkTheme: AppTheme.darkTheme,
      themeMode: ThemeMode.system,

      initialRoute: SplashScreen.routeName,
      routes: _routes,
    );
  }
}