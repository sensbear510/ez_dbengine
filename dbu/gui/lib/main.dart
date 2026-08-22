/*
 * Copyrights (c) 2026 ezLink.io All rights reserved.
 * This source code may not be redistributed without the copyright owner's
 * written consent.
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 *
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
  // Wrap entire application startup in runZonedGuarded to enforce single Zone context
  runZonedGuarded(() async {
    // 1. Ensure Flutter binding initialization happens INSIDE the active Zone
    WidgetsFlutterBinding.ensureInitialized();
    await windowManager.ensureInitialized();
    WindowOptions windowOptions = const WindowOptions(
      size: Size(1280, 800), // Main window default size
      center: true,
      backgroundColor: Colors.transparent,
      skipTaskbar: false,
      titleBarStyle: TitleBarStyle.hidden, // Standard OS frame from the very beginning
    );

    windowManager.waitUntilReadyToShow(windowOptions, () async {
      await windowManager.setResizable(true); // Ensure window is resizable right away
      await windowManager.show();
      await windowManager.focus();
    });

    if (_reentry) {
      ezOutput("[訊息] 重進入忽略");
      return;
    }

    const SystemUiOverlayStyle systemUiOverlayStyle = SystemUiOverlayStyle(
      statusBarColor: Colors.transparent,
    );
    SystemChrome.setSystemUIOverlayStyle(systemUiOverlayStyle);

    _reentry = true;

    // 2. Lock screen orientation & redo system UI style
    await ToolBox.redoSystemStyle();
    await SystemChrome.setPreferredOrientations(<DeviceOrientation>[
      DeviceOrientation.portraitUp,
      DeviceOrientation.portraitDown,
    ]);

    // 3. Platform hardware & document directory setup
    toolbox.getPlatformSupport(false);
    await toolbox.setDocDir();

    // 4. Internet connectivity check
    if (await toolbox.getInternetConnect()) {
      ezOutput("[訊息] 已連線至網際網路");
    } else {
      ezOutput("[訊息] 尚未連線至網路");
    }

    // 5. System locale detection & language JSON loading
    if ((defaultTargetPlatform == TargetPlatform.android) || (defaultTargetPlatform == TargetPlatform.iOS)) {
      await toolbox.getLocalInfo();
    }
    language.setLanguage(toolbox.languageFile);
    await language.loadData();

    // 6. System date & active city diagnosis
    String strToday = toolbox.getToday();
    ezOutput('[訊息] 本日 = $strToday');

    String? initialFilePath;

    if (args.isNotEmpty && args.first.toLowerCase().endsWith('.ebf')) {
      initialFilePath = args.first;
    }

    // 7. Launch root widget tree
    runApp(
      Routes(
        key: const Key('ez_db_routes_root'),
        strInitialFilePath: initialFilePath, // Pass path into your Routes widget
      ),
    );
  }, (Object error, StackTrace stackTrace) {
    // Global error handler within the same Zone
    ezOutput('[錯誤] 發生例外中斷');
    ezOutput('>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>');
    ezOutput('錯誤代碼 : $error');
    ezOutput('錯誤來源 : $stackTrace');
  });
}
