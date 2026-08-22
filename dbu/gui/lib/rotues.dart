/*
 * Copyrights (c) 2026 ezLink.io All rights reserved.
 * This source code may not be redistributed without the copyright owner's
 * written consent.
 *
 * @ Author : CHI-HSIUNG YANG
 * @ File   : routes.dart
 */

import 'package:flutter/material.dart';
import 'theme/app_theme.dart';
import 'toolbox/language.dart';
import 'toolbox/toolbox.dart';
import 'views/main_page.dart';
import 'views/splash_screen.dart';

final ToolBox toolbox = ToolBox.instance;
final Language language = Language.instance;

/// Global Application Route Table Registration
final Map<String, WidgetBuilder> _routes = <String, WidgetBuilder>{
  SplashScreen.routeName: (BuildContext context) => const SplashScreen(key: Key('ez_db_splash_screen')),
  MainPage.routeName: (BuildContext context) => const MainPage(key: Key('ez_db_main_page')),
};

/// Root Routes Widget for ezDBUtility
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

      // Centralized Craftsman Precision Dual-Theme System
      theme: AppTheme.lightTheme, // ☀️ lightTheme
      darkTheme: AppTheme.darkTheme, // 🌙 darkTheme
      themeMode: ThemeMode.system, // ⚡ auto switchoing theme (also ThemeMode.dark / ThemeMode.light)

      // Named Route Strategy (Using initialRoute instead of home)
      initialRoute: SplashScreen.routeName,
      routes: _routes,
    );
  }
}
