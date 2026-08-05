/*
 * Copyrights (c) 2026 ezLink.io All rights reserved.
 * This source code may not be redistributed without the copyright owner's
 * written consent.
 *
 * @ Author : CHI-HSIUNG YANG
 * @ File   : main_page.dart
 */

import 'dart:ffi';
import 'dart:io';
import 'dart:ui' as ui;
import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:desktop_drop/desktop_drop.dart';

import '../services/ez_dbengine.dart';
import '../services/db_service.dart';
import '../theme/app_theme.dart';
import '../toolbox/ez_notification.dart';
import '../toolbox/ez_output.dart';
import '../toolbox/language.dart';
import '../toolbox/toolbox.dart';
import 'widgets/create_db_dialog.dart';
import 'widgets/about_dialog_panel.dart';
import 'widgets/build_relation_view.dart';

/// Model class encapsulating context state for an opened EBF file tab
class EbfTabContext {
  final String strId;
  final String strFileName;
  final String strFilePath;
  final int iHandle;
  int iActiveSlotIndex;
  final List<String> listEdxKeys;

  EbfTabContext({
    required this.strId,
    required this.strFileName,
    required this.strFilePath,
    required this.iHandle,
    this.iActiveSlotIndex = 0,
    this.listEdxKeys = const <String>[],
  });
}

/// Master Workplace Page for ezDBUtility with Craftsman Precision Visual Polish
class MainPage extends StatefulWidget {
  static const String routeName = '/main';
  final String? strInitialFilePath;
  const MainPage({
    super.key,
    this.strInitialFilePath,
  });

  @override
  State<MainPage> createState() => _MainPageState();
}

class _MainPageState extends State<MainPage> {
  // App lifecycle listener to catch OS window close ('X') events
  late final AppLifecycleListener m_lifecycleListener;
  // Status column and search pattern state variables
  String m_strCurrentSearchMode = 'Locate'; // Preset 'Locate' or 'Seek [1]'
  int m_iCurrentRecNo = 0;
  int m_iTotalRecs = 0;
  int m_iDeletedCount = 0;
  bool m_bIsDirty = false;

  // Core services and states
  final DbService m_dbService = DbService.instance;
  final ToolBox m_toolBox = ToolBox.instance;
  final Language m_language = Language.instance;

  // File explorer tree sidebar states
  bool m_bShowSidebar = false;
  bool m_bIsDragging = false;
  String m_strCurrentDirectory = Directory.current.path;
  List<FileSystemEntity> m_listExplorerFiles = <FileSystemEntity>[];

  // Multi-tab (WorkArea) management states
  String m_strActiveEbfPath = '';
  final List<EbfTabContext> m_listTabs = <EbfTabContext>[];
  String? m_strActiveTabId;

  int m_iActiveSlotIndex = 0; // Current active EDX index slot (0~7)
  int m_iSelectedRowIndex = 0; // Currently selected DataGrid row index (0-based)

  // Controllers & FocusNodes
  final TextEditingController m_controllerSeekInput = TextEditingController();
  final FocusNode m_focusNodeSeekInput = FocusNode();
  final ScrollController m_scrollControllerHorizontalHeader = ScrollController();
  final ScrollController m_scrollControllerHorizontalBody = ScrollController();
  final ScrollController m_scrollControllerVertical = ScrollController();

  // Inline cell editor controller cache map[ColumnName -> Controller]
  final Map<String, TextEditingController> m_mapCellControllers = {};

  /// Helper getter to retrieve the currently active tab context
  EbfTabContext? get m_activeTab {
    if (m_strActiveTabId == null || m_listTabs.isEmpty) return null;
    return m_listTabs.firstWhere(
      (EbfTabContext tab) => tab.strId == m_strActiveTabId,
      orElse: () => m_listTabs.first,
    );
  }

  @override
  void initState() {
    super.initState();
    // Register OS window close signal handler
    m_lifecycleListener = AppLifecycleListener(
      onExitRequested: _handleAppExit,
    );
    _refreshExplorerDirectory();

    if (widget.strInitialFilePath != null && widget.strInitialFilePath!.isNotEmpty) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        _openEbfFile(widget.strInitialFilePath!);
      });
    }
    ezOutput('[INFO] MainPage Workstation initialized with Craftsman Precision UI.');
  }

  @override
  void dispose() {
    m_lifecycleListener.dispose();
    for (final EbfTabContext tab in m_listTabs) {
      try {
        m_dbService.close(iHandle: tab.iHandle);
      } catch (e) {
        ezOutput('[ERROR] Failed releasing handle ${tab.iHandle}: $e');
      }
    }
    m_controllerSeekInput.dispose();
    m_focusNodeSeekInput.dispose();
    m_scrollControllerHorizontalHeader.dispose();
    m_scrollControllerHorizontalBody.dispose();
    m_scrollControllerVertical.dispose();
    _clearCellControllers();
    super.dispose();
  }

  /// Centralized exit handler triggered by OS window 'X', Alt+F4, or Menu Exit
  Future<ui.AppExitResponse> _handleAppExit() async {
    ezOutput('[INFO] App exit requested. Gracefully closing all WorkArea handles.');
    _closeAllTabs();
    return ui.AppExitResponse.exit;
  }

  void _clearCellControllers() {
    for (final controller in m_mapCellControllers.values) {
      controller.dispose();
    }
    m_mapCellControllers.clear();
  }

  // =========================================================================
  // 🌲 File Explorer Sidebar Logic
  // =========================================================================

  void _refreshExplorerDirectory() {
    try {
      final Directory dir = Directory(m_strCurrentDirectory);
      if (dir.existsSync()) {
        final List<FileSystemEntity> rawEntities = dir.listSync();

        final List<FileSystemEntity> filteredEntities = rawEntities.where((FileSystemEntity entity) {
          final String strName = entity.path.split(RegExp(r'[/\\]')).last;
          if (strName.startsWith('.')) return false;
          if (entity is Directory) return true;
          return strName.toLowerCase().endsWith('.ebf') || strName.toLowerCase().endsWith('.erl');
        }).toList();

        filteredEntities.sort((FileSystemEntity a, FileSystemEntity b) {
          final bool aIsDir = a is Directory;
          final bool bIsDir = b is Directory;
          if (aIsDir && !bIsDir) return -1;
          if (!aIsDir && bIsDir) return 1;
          return a.path.toLowerCase().compareTo(b.path.toLowerCase());
        });

        setState(() {
          m_listExplorerFiles = filteredEntities;
        });
      }
    } catch (e) {
      ezOutput('[ERROR] Failed listing directory contents: $e');
    }
  }

  void _navigateDirectoryUp() {
    final Directory parentDir = Directory(m_strCurrentDirectory).parent;
    if (parentDir.existsSync() && parentDir.path != m_strCurrentDirectory) {
      setState(() {
        m_strCurrentDirectory = parentDir.path;
      });
      _refreshExplorerDirectory();
    }
  }

  // =========================================================================
  // 📑 Multi-WorkArea Tab & Save / Flush Commands
  // =========================================================================

  Future<void> _openEbfFile(String strFilePath) async {
    try {
      final int iHandle = m_dbService.use(strFilePath, nullptr);

      if (iHandle <= 0) {
        ezOutput('[ERROR] Failed to open database via use(), error handle = $iHandle');
        return;
      }

      final int iExistingIndex = m_listTabs.indexWhere((EbfTabContext tab) => tab.iHandle == iHandle);
      final String strFileName = strFilePath.split(RegExp(r'[/\\]')).last;

      setState(() {
        m_strActiveEbfPath = strFilePath;

        if (iExistingIndex != -1) {
          m_strActiveTabId = m_listTabs[iExistingIndex].strId;
        } else {
          final EbfTabContext newTab = EbfTabContext(
            strId: 'tab_${iHandle}_${DateTime.now().millisecondsSinceEpoch}',
            strFileName: strFileName.isNotEmpty ? strFileName : 'Untitled.ebf',
            strFilePath: strFilePath,
            iHandle: iHandle,
          );

          m_listTabs.add(newTab);
          m_strActiveTabId = newTab.strId;
        }

        _clearDataBuffer();
        _clearCellControllers();
        m_iSelectedRowIndex = 0;
        _updateStatusBarMetrics();
      });

      EzNotification.showTopPanel(
        context,
        title: m_language.getValue('NOTIF_EBF_LOADED_TITLE'),
        message: '${m_language.getValue('NOTIF_EBF_LOADED_MSG')} #$iHandle ($strFileName)',
        icon: Icons.check_circle_outline_rounded,
        accentColor: context.craftsmanColors.m_colorInSync,
      );
    } catch (e) {
      ezOutput('[EXCEPTION] Error opening EBF file via use(): $e');
    }
  }

  void _closeTab(String strTabId) {
    setState(() {
      final int iIndex = m_listTabs.indexWhere((EbfTabContext tab) => tab.strId == strTabId);
      if (iIndex != -1) {
        final EbfTabContext removedTab = m_listTabs.removeAt(iIndex);

        try {
          m_dbService.close(iHandle: removedTab.iHandle);
        } catch (e) {
          ezOutput('[ERROR] Exception while executing close: $e');
        }

        if (m_listTabs.isNotEmpty) {
          m_strActiveTabId = m_listTabs[iIndex > 0 ? iIndex - 1 : 0].strId;
        } else {
          m_strActiveTabId = null;
          m_strActiveEbfPath = '';
        }

        _clearDataBuffer();
        _clearCellControllers();
        m_iSelectedRowIndex = 0;
        _updateStatusBarMetrics();
      }
    });
  }

  /// Save current active tab dataset
  void _saveCurrentActiveTab() {
    if (m_activeTab == null) return;
    _commitRowChanges(m_iSelectedRowIndex);
    m_dbService.commit(iHandle: m_activeTab!.iHandle);

    setState(() {
      m_bIsDirty = false;
    });

    EzNotification.showTopPanel(
      context,
      title: m_language.getValue('NOTIF_SAVE_SUCCESS_TITLE'),
      message: '${m_language.getValue('NOTIF_SAVE_SUCCESS_MSG')} ${m_activeTab!.strFileName}',
      icon: Icons.save_rounded,
    );
  }

  /// Save all opened active tab datasets
  void _saveAllTabs() {
    if (m_listTabs.isEmpty) return;

    _commitRowChanges(m_iSelectedRowIndex);
    for (final tab in m_listTabs) {
      m_dbService.commit(iHandle: tab.iHandle);
    }

    setState(() {
      m_bIsDirty = false;
    });

    EzNotification.showTopPanel(
      context,
      title: m_language.getValue('NOTIF_SAVE_ALL_SUCCESS_TITLE'),
      message: m_language.getValue('NOTIF_SAVE_ALL_SUCCESS_MSG'),
      icon: Icons.done_all_rounded,
    );
  }

  /// Menu handler: Navigates to Relation Studio and triggers save
  void _saveRelation() {
    setState(() {
      m_strActiveTabId = 'RELATION_STUDIO_TAB';
    });
  }

  /// Menu handler: Switches to Relation Studio for loading .ERL files
  void _loadRelation() {
    setState(() {
      m_strActiveTabId = 'RELATION_STUDIO_TAB';
    });
    EzNotification.showTopPanel(
      context,
      title: m_language.getValue('NOTIF_LOAD_ERL_TITLE'),
      message: m_language.getValue('REL_PREVIEW_HINT'),
      icon: Icons.folder_open_rounded,
    );
  }

  void _packActiveDatabase() {
    if (m_activeTab == null) return;
    _clearDataBuffer();
    _clearCellControllers();

    EzNotification.showTopPanel(
      context,
      title: m_language.getValue('NOTIF_PACK_TITLE'),
      message: '${m_language.getValue('NOTIF_PACK_MSG')} #${m_activeTab!.iHandle}...',
      icon: Icons.cleaning_services_rounded,
    );
  }

  void _closeAllTabs() {
    for (final EbfTabContext tab in List<EbfTabContext>.from(m_listTabs)) {
      _closeTab(tab.strId);
    }
  }

  Future<void> _openCreateDbDialog() async {
    final bool? bCreated = await CreateDbDialog.show(context);
    if (bCreated == true) {
      _refreshExplorerDirectory();
    }
  }

  // =========================================================================
  // ⚡ Index Slot & Search Mode Handlers (Locate vs Seek [1~8])
  // =========================================================================

  void _switchEdxSlot(int iSlotNum) {
    if (iSlotNum < 1 || iSlotNum > 8) return;
    final int iSlotIndex = iSlotNum - 1;

    setState(() {
      if (m_activeTab != null) {
        m_activeTab!.iActiveSlotIndex = iSlotIndex;
      }
      m_iActiveSlotIndex = iSlotIndex;
      m_strCurrentSearchMode = 'Seek [$iSlotNum]';
    });
  }

  void _activateLocateMode() {
    setState(() {
      m_strCurrentSearchMode = 'Locate';
    });
    m_focusNodeSeekInput.requestFocus();
  }

  void _executeSeek({bool bSeekNext = true}) {
    final String strSeekKey = m_controllerSeekInput.text.trim();
    if (strSeekKey.isEmpty) return;

    final int iSlot = (m_activeTab?.iActiveSlotIndex ?? m_iActiveSlotIndex) + 1;

    if (m_strCurrentSearchMode == 'Locate') {
      ezOutput('[Locate] ez_dbLocate: $strSeekKey (Next: $bSeekNext)');
    } else {
      ezOutput('[Seek] Seek (Slot #$iSlot): $strSeekKey');
    }
    _updateStatusBarMetrics();
  }

  void _navigateRowSelection({required bool bMoveDown}) {
    final int iTotalRecords = m_dbService.getRecordCount(iHandle: m_activeTab?.iHandle);
    if (iTotalRecords <= 0) return;

    setState(() {
      if (bMoveDown) {
        if (m_iSelectedRowIndex < iTotalRecords - 1) {
          m_iSelectedRowIndex++;
        }
      } else {
        if (m_iSelectedRowIndex > 0) {
          m_iSelectedRowIndex--;
        }
      }
      m_iCurrentRecNo = m_iSelectedRowIndex + 1;
    });
  }

  void _copySelectedRowToClipboard() {
    if (!m_dbService.m_bIsOpen && m_activeTab == null) return;

    final int iRecNo = m_iSelectedRowIndex + 1;
    final int? iHandle = m_activeTab?.iHandle;

    m_dbService.goTo(iRecNo, iHandle: iHandle);
    final EzRecordReader? reader = m_dbService.readRecord();
    final List<EzField> lstFdt = m_dbService.getFdt(iHandle: iHandle);

    if (reader == null) return;

    final List<String> lstValues = <String>[];
    for (final EzField field in lstFdt) {
      lstValues.add(reader.stringAt(field.offset, field.len));
    }

    final String strTsvRecord = lstValues.join('\t');
    Clipboard.setData(ClipboardData(text: strTsvRecord));

    EzNotification.showTopPanel(
      context,
      title: m_language.getValue('NOTIF_CLIPBOARD_TITLE'),
      message: '${m_language.getValue('NOTIF_CLIPBOARD_MSG')} #$iRecNo',
      icon: Icons.content_copy_rounded,
    );
  }

  void _toggleDeleteSelectedRow(int iRowIndex) {
    final int iRecNo = iRowIndex + 1;
    final int? iHandle = m_activeTab?.iHandle;
    m_dbService.goTo(iRecNo);
    m_dbService.deleteRecord(iHandle: iHandle);
    _clearDataBuffer();
    _updateStatusBarMetrics();

    setState(() {
      m_bIsDirty = true;
    });
  }

  void _commitRowChanges(int iRowIndex) {
    if (m_activeTab == null) return;
    final int iRecNo = iRowIndex + 1;
    final int iHandle = m_activeTab!.iHandle;

    m_dbService.goTo(iRecNo, iHandle: iHandle);

    m_mapCellControllers.forEach((strFieldName, controller) {
      m_dbService.replace(strFieldName, controller.text, iHandle: iHandle);
    });

    _clearDataBuffer();
    setState(() {
      m_bIsDirty = true;
    });

    EzNotification.showTopPanel(
      context,
      title: m_language.getValue('NOTIF_ROW_COMMITTED_TITLE'),
      message: '${m_language.getValue('NOTIF_ROW_COMMITTED_MSG')} #$iRecNo',
      icon: Icons.check_circle_outline_rounded,
    );
  }

  void _updateStatusBarMetrics() {
    final int? iHandle = m_activeTab?.iHandle;
    setState(() {
      m_iTotalRecs = m_dbService.getRecordCount(iHandle: iHandle);
      m_iCurrentRecNo = (m_iTotalRecs > 0) ? (m_iSelectedRowIndex + 1) : 0;
      m_iDeletedCount = m_dbService.getDeleteCount(iHandle: iHandle);
    });
  }

  // =========================================================================
  // 🖥️ Primary Workspace UI Build Process
  // =========================================================================

  @override
  Widget build(BuildContext context) {
    final ThemeData theme = Theme.of(context);
    final CraftsmanColors craftsmanColors = context.craftsmanColors;
    final double dScreenWidth = MediaQuery.of(context).size.width;
    final bool bUseDesktopMode = kIsWeb || dScreenWidth >= 600.0;

    final Map<ShortcutActivator, VoidCallback> mapHotkeys = <ShortcutActivator, VoidCallback>{
      const SingleActivator(LogicalKeyboardKey.f4, alt: true): () {
        _closeAllTabs();
        exit(0);
      },
      const SingleActivator(LogicalKeyboardKey.keyN, control: true): _openCreateDbDialog,
      const SingleActivator(LogicalKeyboardKey.keyO, control: true): () => setState(() => m_bShowSidebar = true),
      const SingleActivator(LogicalKeyboardKey.keyS, control: true): _saveCurrentActiveTab,
      const SingleActivator(LogicalKeyboardKey.keyS, control: true, alt: true): _saveAllTabs,
      const SingleActivator(LogicalKeyboardKey.f4, control: true): () {
        if (m_strActiveTabId != null) _closeTab(m_strActiveTabId!);
      },
      const SingleActivator(LogicalKeyboardKey.keyF, control: true): _activateLocateMode,
      const SingleActivator(LogicalKeyboardKey.f3): () => _executeSeek(bSeekNext: true),
      const SingleActivator(LogicalKeyboardKey.f3, shift: true): () => _executeSeek(bSeekNext: false),
      const SingleActivator(LogicalKeyboardKey.arrowDown): () => _navigateRowSelection(bMoveDown: true),
      const SingleActivator(LogicalKeyboardKey.arrowUp): () => _navigateRowSelection(bMoveDown: false),
      const SingleActivator(LogicalKeyboardKey.keyC, control: true): _copySelectedRowToClipboard,
      const SingleActivator(LogicalKeyboardKey.delete): () => _toggleDeleteSelectedRow(m_iSelectedRowIndex),
      const SingleActivator(LogicalKeyboardKey.digit1, alt: true): () => _switchEdxSlot(1),
      const SingleActivator(LogicalKeyboardKey.digit2, alt: true): () => _switchEdxSlot(2),
      const SingleActivator(LogicalKeyboardKey.digit3, alt: true): () => _switchEdxSlot(3),
      const SingleActivator(LogicalKeyboardKey.digit4, alt: true): () => _switchEdxSlot(4),
      const SingleActivator(LogicalKeyboardKey.digit5, alt: true): () => _switchEdxSlot(5),
      const SingleActivator(LogicalKeyboardKey.digit6, alt: true): () => _switchEdxSlot(6),
      const SingleActivator(LogicalKeyboardKey.digit7, alt: true): () => _switchEdxSlot(7),
      const SingleActivator(LogicalKeyboardKey.digit8, alt: true): () => _switchEdxSlot(8),
    };

    return CallbackShortcuts(
      bindings: mapHotkeys,
      child: Focus(
        autofocus: true,
        child: Title(
          title: m_language.getValue('TITLE'),
          color: theme.primaryColor,
          child: DropTarget(
            onDragEntered: (_) => setState(() => m_bIsDragging = true),
            onDragExited: (_) => setState(() => m_bIsDragging = false),
            onDragDone: (detail) {
              setState(() => m_bIsDragging = false);
              for (final file in detail.files) {
                if (file.path.toLowerCase().endsWith('.ebf')) {
                  _openEbfFile(file.path);
                  break;
                }
              }
            },
            child: Stack(
              children: <Widget>[
                Scaffold(
                  key: const Key('ez_db_main_scaffold'),
                  backgroundColor: theme.scaffoldBackgroundColor,
                  resizeToAvoidBottomInset: false,
                  body: SafeArea(
                    child: Column(
                      children: <Widget>[
                        _buildTopMenuBar(context, theme, craftsmanColors),
                        Expanded(
                          child: Row(
                            children: <Widget>[
                              AnimatedContainer(
                                duration: const Duration(milliseconds: 250),
                                curve: Curves.easeInOut,
                                width: m_bShowSidebar ? 240.0 : 0.0,
                                child: ClipRect(
                                  child: OverflowBox(
                                    minWidth: 240.0,
                                    maxWidth: 240.0,
                                    alignment: Alignment.centerLeft,
                                    child: _buildSidebarFileExplorer(context, theme, craftsmanColors),
                                  ),
                                ),
                              ),
                              AnimatedContainer(
                                duration: const Duration(milliseconds: 250),
                                width: m_bShowSidebar ? 1.0 : 0.0,
                                color: craftsmanColors.m_colorBorder ?? theme.dividerColor,
                              ),
                              Expanded(
                                child: Column(
                                  children: <Widget>[
                                    _buildWorkAreaTabBar(context, theme, craftsmanColors),

                                    // implement AnimatedSwitcher with slide fade in/out effect
                                    Expanded(
                                      child: AnimatedSwitcher(
                                        duration: const Duration(milliseconds: 280),
                                        switchInCurve: Curves.easeOutCubic,
                                        switchOutCurve: Curves.easeInCubic,
                                        transitionBuilder: (Widget child, Animation<double> animation) {
                                          return FadeTransition(
                                            opacity: animation,
                                            child: SlideTransition(
                                              position: Tween<Offset>(
                                                begin: const Offset(0.0, 0.03), // up slide to down
                                                end: Offset.zero,
                                              ).animate(animation),
                                              child: child,
                                            ),
                                          );
                                        },
                                        child: (m_strActiveTabId == 'RELATION_STUDIO_TAB')
                                            ? BuildRelationView(
                                                key: const ValueKey('RELATION_STUDIO_VIEW_PANEL'),
                                                openedTabs: m_listTabs,
                                                onClose: () {
                                                  setState(() {
                                                    m_strActiveTabId = m_listTabs.isNotEmpty ? m_listTabs.last.strId : null;
                                                  });
                                                },
                                              )
                                            : Column(
                                                key: ValueKey('DATAGRID_WORKPLACE_${m_strActiveTabId ?? "EMPTY"}'),
                                                children: <Widget>[
                                                  _buildHeaderShell(context, theme, craftsmanColors),
                                                  Divider(
                                                      height: 1.0,
                                                      thickness: 1.0,
                                                      color: craftsmanColors.m_colorBorder ?? theme.dividerColor),
                                                  _buildSmartSeekBar(context, theme, craftsmanColors),
                                                  Divider(
                                                      height: 1.0,
                                                      thickness: 1.0,
                                                      color: craftsmanColors.m_colorBorder ?? theme.dividerColor),
                                                  Expanded(
                                                    child:
                                                        _buildDataGridWorkplace(context, theme, craftsmanColors, bUseDesktopMode),
                                                  ),
                                                ],
                                              ),
                                      ),
                                    ),
                                  ],
                                ),
                              ),
                            ],
                          ),
                        ),
                      ],
                    ),
                  ),
                  bottomNavigationBar: bUseDesktopMode
                      ? _buildStatusBar(
                          activeTab: m_activeTab,
                          strSearchMode: m_strCurrentSearchMode,
                          iCurrentRecNo: m_iCurrentRecNo,
                          iTotalRecs: m_iTotalRecs,
                          iDeletedCount: m_iDeletedCount,
                          bIsDirty: m_bIsDirty,
                          theme: theme,
                        )
                      : _buildMobileBottomDock(context, theme, craftsmanColors),
                ),
                if (m_bIsDragging)
                  Positioned.fill(
                    child: Container(
                      color: theme.colorScheme.primary.withValues(alpha: 0.15),
                      child: Center(
                        child: Container(
                          padding: const EdgeInsets.symmetric(horizontal: 28.0, vertical: 18.0),
                          decoration: BoxDecoration(
                            color: theme.cardColor,
                            borderRadius: BorderRadius.circular(8.0),
                            border: Border.all(
                              color: craftsmanColors.m_colorWarmAmber ?? theme.colorScheme.primary,
                              width: 2.0,
                            ),
                          ),
                          child: Row(
                            mainAxisSize: MainAxisSize.min,
                            children: <Widget>[
                              Icon(Icons.file_download_outlined,
                                  size: 28.0, color: craftsmanColors.m_colorWarmAmber ?? theme.colorScheme.primary),
                              const SizedBox(width: 12.0),
                              Text(
                                m_language.getValue('DROP_EBF_HINT'),
                                style: context.uiBoldStyle.copyWith(fontSize: 14.0),
                              ),
                            ],
                          ),
                        ),
                      ),
                    ),
                  ),
              ],
            ),
          ),
        ),
      ),
    );
  }

  // =========================================================================
  // 📋 Dynamic MenuBar Builder
  // =========================================================================

  Widget _buildTopMenuBar(BuildContext context, ThemeData theme, CraftsmanColors craftsmanColors) {
    return Container(
      height: 36.0,
      color: craftsmanColors.m_colorHeaderBg ?? theme.cardColor,
      child: Row(
        children: <Widget>[
          IconButton(
            icon: Icon(
              m_bShowSidebar ? Icons.view_sidebar_rounded : Icons.view_sidebar_outlined,
              size: 16.0,
              color: theme.colorScheme.primary,
            ),
            tooltip: m_language.getValue('TOOLTIP_TOGGLE_EXPLORER'),
            onPressed: () => setState(() => m_bShowSidebar = !m_bShowSidebar),
          ),
          Expanded(
            child: MenuBar(
              style: MenuStyle(
                backgroundColor: WidgetStateProperty.all(craftsmanColors.m_colorHeaderBg ?? theme.cardColor),
                elevation: WidgetStateProperty.all(0),
              ),
              children: <Widget>[
                // 1. File Menu
                SubmenuButton(
                  menuChildren: <Widget>[
                    MenuItemButton(
                      shortcut: const SingleActivator(LogicalKeyboardKey.keyN, control: true),
                      onPressed: _openCreateDbDialog,
                      child: Text(m_language.getValue('MENU_NEW_TABLE'), style: context.uiStyle),
                    ),
                    MenuItemButton(
                      shortcut: const SingleActivator(LogicalKeyboardKey.keyO, control: true),
                      onPressed: () => setState(() => m_bShowSidebar = true),
                      child: Text(m_language.getValue('MENU_OPEN_EXPLORER'), style: context.uiStyle),
                    ),
                    MenuItemButton(
                      shortcut: const SingleActivator(LogicalKeyboardKey.keyS, control: true),
                      onPressed: _saveCurrentActiveTab,
                      child: Text(m_language.getValue('MENU_SAVE'), style: context.uiStyle),
                    ),
                    MenuItemButton(
                      shortcut: const SingleActivator(LogicalKeyboardKey.keyS, control: true, shift: true),
                      onPressed: () {},
                      child: Text(m_language.getValue('MENU_SAVE_AS'), style: context.uiStyle),
                    ),
                    MenuItemButton(
                      shortcut: const SingleActivator(LogicalKeyboardKey.keyS, control: true, alt: true),
                      onPressed: _saveAllTabs,
                      child: Text(m_language.getValue('MENU_SAVE_ALL'), style: context.uiStyle),
                    ),
                    MenuItemButton(
                      shortcut: const SingleActivator(LogicalKeyboardKey.f4, control: true),
                      onPressed: () {
                        if (m_strActiveTabId != null) _closeTab(m_strActiveTabId!);
                      },
                      child: Text(m_language.getValue('MENU_CLOSE_TAB'), style: context.uiStyle),
                    ),
                    const Divider(),
                    MenuItemButton(
                      onPressed: _saveRelation,
                      child: Text(m_language.getValue('MENU_SAVE_RELATION'), style: context.uiStyle),
                    ),
                    MenuItemButton(
                      onPressed: _loadRelation,
                      child: Text(m_language.getValue('MENU_LOAD_RELATION'), style: context.uiStyle),
                    ),
                    const Divider(),
                    MenuItemButton(onPressed: () {}, child: Text(m_language.getValue('MENU_LOAD'), style: context.uiStyle)),
                    MenuItemButton(onPressed: () {}, child: Text(m_language.getValue('MENU_EXPORT'), style: context.uiStyle)),
                    const Divider(),
                    MenuItemButton(
                      onPressed: () {
                        _closeAllTabs();
                        exit(0);
                      },
                      child: Text(m_language.getValue('MENU_EXIT'), style: context.uiStyle),
                    ),
                  ],
                  child: Text(m_language.getValue('MENU_FILE'), style: context.uiStyle),
                ),

                // 2. Edit Menu
                SubmenuButton(
                  menuChildren: <Widget>[
                    MenuItemButton(
                      shortcut: const SingleActivator(LogicalKeyboardKey.keyF, control: true),
                      onPressed: _activateLocateMode,
                      child: Text(m_language.getValue('MENU_FIND_KEYWORD'), style: context.uiStyle),
                    ),
                    MenuItemButton(
                      shortcut: const SingleActivator(LogicalKeyboardKey.keyG, control: true),
                      onPressed: () {},
                      child: Text(m_language.getValue('MENU_GO_TO'), style: context.uiStyle),
                    ),
                    MenuItemButton(
                      shortcut: const SingleActivator(LogicalKeyboardKey.f3, shift: true),
                      onPressed: () => _executeSeek(bSeekNext: false),
                      child: Text(m_language.getValue('MENU_SEEK_PREV'), style: context.uiStyle),
                    ),
                    MenuItemButton(
                      shortcut: const SingleActivator(LogicalKeyboardKey.f3),
                      onPressed: () => _executeSeek(bSeekNext: true),
                      child: Text(m_language.getValue('MENU_SEEK_NEXT'), style: context.uiStyle),
                    ),
                    SubmenuButton(
                      menuChildren: List.generate(8, (i) {
                        final slot = i + 1;
                        return MenuItemButton(
                          onPressed: () => _switchEdxSlot(slot),
                          child: Text('Slot [$slot] (Alt+$slot)', style: context.uiStyle),
                        );
                      }),
                      child: Text(m_language.getValue('MENU_USE_INDEX'), style: context.uiStyle),
                    ),
                    MenuItemButton(
                      shortcut: const SingleActivator(LogicalKeyboardKey.delete),
                      onPressed: () => _toggleDeleteSelectedRow(m_iSelectedRowIndex),
                      child: Text(m_language.getValue('MENU_DELETE_TOGGLE'), style: context.uiStyle),
                    ),
                  ],
                  child: Text(m_language.getValue('MENU_EDIT'), style: context.uiStyle),
                ),

                // 3. Tools Menu
                SubmenuButton(
                  menuChildren: <Widget>[
                    MenuItemButton(onPressed: () {}, child: Text(m_language.getValue('MENU_CLEAR_DATA'), style: context.uiStyle)),
                    MenuItemButton(onPressed: () {}, child: Text(m_language.getValue('MENU_BACKUP'), style: context.uiStyle)),
                    MenuItemButton(onPressed: () {}, child: Text(m_language.getValue('MENU_RESTORE'), style: context.uiStyle)),
                    MenuItemButton(
                        onPressed: _packActiveDatabase, child: Text(m_language.getValue('MENU_PACK_DB'), style: context.uiStyle)),
                    const Divider(),
                    MenuItemButton(onPressed: () {}, child: Text(m_language.getValue('MENU_PLUGIN'), style: context.uiStyle)),
                    const Divider(),
                    MenuItemButton(
                      onPressed: () => AboutDialogPanel.show(context),
                      child: Text(m_language.getValue('MENU_ABOUT'), style: context.uiStyle),
                    ),
                  ],
                  child: Text(m_language.getValue('MENU_TOOLS'), style: context.uiStyle),
                ),
              ],
            ),
          ),
        ],
      ),
    );
  }

  // =========================================================================
  // 📊 Classic DBU Status Bar Component
  // =========================================================================

  Widget _buildStatusBar({
    required EbfTabContext? activeTab,
    required String strSearchMode,
    required int iCurrentRecNo,
    required int iTotalRecs,
    required int iDeletedCount,
    required bool bIsDirty,
    required ThemeData theme,
  }) {
    if (activeTab == null) {
      return Container(
        height: 24.0,
        color: theme.colorScheme.surfaceContainerHighest,
        padding: const EdgeInsets.symmetric(horizontal: 12.0),
        alignment: Alignment.centerLeft,
        child: Text(m_language.getValue('STATUS_READY'), style: context.monoStyle),
      );
    }

    return Container(
      height: 24.0,
      color: theme.colorScheme.surfaceContainerHighest,
      padding: const EdgeInsets.symmetric(horizontal: 8.0),
      child: Row(
        children: <Widget>[
          _buildStatusItem(Icons.insert_drive_file_outlined, activeTab.strFileName),
          _buildDivider(),
          _buildStatusItem(Icons.format_list_numbered, 'REC: $iCurrentRecNo / $iTotalRecs'),
          _buildDivider(),
          _buildStatusItem(
            Icons.search,
            'MODE: $strSearchMode',
            color: strSearchMode.startsWith('Seek') ? Colors.amber.shade900 : Colors.green.shade800,
            isBold: true,
          ),
          _buildDivider(),
          _buildStatusItem(Icons.delete_outline, 'DEL: $iDeletedCount'),
          const Spacer(),
          if (bIsDirty) ...<Widget>[
            Container(
              padding: const EdgeInsets.symmetric(horizontal: 6.0, vertical: 1.0),
              decoration: BoxDecoration(color: Colors.amber.shade700, borderRadius: BorderRadius.circular(2.0)),
              child: Text(m_language.getValue('STATUS_MODIFIED'),
                  style: context.uiBoldStyle.copyWith(color: Colors.white, fontSize: 10.0)),
            ),
            const SizedBox(width: 8.0),
          ],
          Text('R/W', style: context.monoBoldStyle),
        ],
      ),
    );
  }

  Widget _buildStatusItem(IconData icon, String text, {Color? color, bool isBold = false}) {
    return Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        Icon(icon, size: 13.0, color: color ?? Colors.grey.shade700),
        const SizedBox(width: 4.0),
        Text(
          text,
          style: isBold ? context.monoBoldStyle.copyWith(color: color) : context.monoStyle.copyWith(color: color),
        ),
      ],
    );
  }

  Widget _buildDivider() {
    return VerticalDivider(width: 16.0, indent: 4.0, endIndent: 4.0, color: Colors.grey.shade400);
  }

  // =========================================================================
  // 🌲 Sidebar File Explorer Component
  // =========================================================================

  Widget _buildSidebarFileExplorer(BuildContext context, ThemeData theme, CraftsmanColors craftsmanColors) {
    return Container(
      width: 240.0,
      color: craftsmanColors.m_colorSidebarBg ?? theme.scaffoldBackgroundColor,
      child: Column(
        children: <Widget>[
          Container(
            height: 36.0,
            padding: const EdgeInsets.symmetric(horizontal: 8.0),
            color: craftsmanColors.m_colorHeaderBg ?? theme.cardColor,
            child: Row(
              children: <Widget>[
                Icon(Icons.account_tree_outlined, size: 16.0, color: theme.colorScheme.primary),
                const SizedBox(width: 6.0),
                Expanded(
                  child: Text(m_language.getValue('EXPLORER_TITLE'), style: context.uiBoldStyle.copyWith(fontSize: 11.0)),
                ),
                IconButton(
                  icon: Icon(Icons.arrow_upward_rounded, size: 14.0, color: theme.colorScheme.onSurface.withValues(alpha: 0.6)),
                  tooltip: m_language.getValue('TOOLTIP_PARENT_DIR'),
                  onPressed: _navigateDirectoryUp,
                ),
                IconButton(
                  icon: Icon(Icons.refresh_rounded, size: 14.0, color: theme.colorScheme.onSurface.withValues(alpha: 0.6)),
                  tooltip: m_language.getValue('TOOLTIP_REFRESH'),
                  onPressed: _refreshExplorerDirectory,
                ),
              ],
            ),
          ),
          Container(
            padding: const EdgeInsets.symmetric(horizontal: 8.0, vertical: 4.0),
            color: theme.scaffoldBackgroundColor,
            alignment: Alignment.centerLeft,
            child: Text(
              m_strCurrentDirectory,
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: context.monoCaptionStyle,
            ),
          ),
          Divider(height: 1.0, color: craftsmanColors.m_colorBorder ?? theme.dividerColor),
          Expanded(
            child: ListView.builder(
              itemCount: m_listExplorerFiles.length,
              itemBuilder: (BuildContext context, int index) {
                final FileSystemEntity entity = m_listExplorerFiles[index];
                final String name = entity.path.split(RegExp(r'[/\\]')).last;
                final bool isDir = entity is Directory;
                final bool isEbf = name.toLowerCase().endsWith('.ebf');
                final bool isErl = name.toLowerCase().endsWith('.erl');

                return InkWell(
                  onTap: () {
                    if (isDir) {
                      setState(() => m_strCurrentDirectory = entity.path);
                      _refreshExplorerDirectory();
                    } else if (isEbf) {
                      _openEbfFile(entity.path);
                    } else if (isErl) {
                      _loadRelation();
                    }
                  },
                  child: Container(
                    padding: const EdgeInsets.symmetric(horizontal: 10.0, vertical: 6.0),
                    child: Row(
                      children: <Widget>[
                        Icon(isDir ? Icons.folder_rounded : (isErl ? Icons.hub_rounded : Icons.table_chart_rounded),
                            size: 16.0, color: isErl ? Colors.amber.shade800 : theme.colorScheme.primary),
                        const SizedBox(width: 8.0),
                        Expanded(
                          child: Text(
                            name,
                            maxLines: 1,
                            overflow: TextOverflow.ellipsis,
                            style: (isEbf || isErl)
                                ? context.uiBoldStyle.copyWith(fontSize: 11.0)
                                : context.uiStyle.copyWith(fontSize: 11.0),
                          ),
                        ),
                      ],
                    ),
                  ),
                );
              },
            ),
          ),
        ],
      ),
    );
  }

  // =========================================================================
  // 📑 Multi-Tab Ribbon Component with Pinned Relation Studio Tab
  // =========================================================================

  Widget _buildWorkAreaTabBar(BuildContext context, ThemeData theme, CraftsmanColors craftsmanColors) {
    final bool bIsRelationActive = (m_strActiveTabId == 'RELATION_STUDIO_TAB');

    return Container(
      height: 32.0,
      color: theme.scaffoldBackgroundColor,
      child: Row(
        children: <Widget>[
          // 1. Dynamic Active EBF File Tabs List
          Expanded(
            child: ListView.builder(
              scrollDirection: Axis.horizontal,
              itemCount: m_listTabs.length,
              itemBuilder: (BuildContext context, int iIndex) {
                final EbfTabContext tab = m_listTabs[iIndex];
                final bool bIsSelected = tab.strId == m_strActiveTabId;

                return InkWell(
                  onTap: () {
                    setState(() {
                      m_strActiveTabId = tab.strId;
                      _updateStatusBarMetrics();
                    });
                  },
                  child: Container(
                    padding: const EdgeInsets.symmetric(horizontal: 12.0),
                    decoration: BoxDecoration(
                      color: bIsSelected ? (craftsmanColors.m_colorCardBg ?? theme.cardColor) : theme.scaffoldBackgroundColor,
                      border: Border(
                        top: BorderSide(color: bIsSelected ? theme.colorScheme.primary : Colors.transparent, width: 2.0),
                        right: BorderSide(color: craftsmanColors.m_colorBorder ?? theme.dividerColor, width: 1.0),
                      ),
                    ),
                    child: Row(
                      mainAxisSize: MainAxisSize.min,
                      children: <Widget>[
                        Icon(Icons.table_chart_outlined,
                            size: 14.0,
                            color: bIsSelected ? theme.colorScheme.primary : theme.colorScheme.onSurface.withValues(alpha: 0.5)),
                        const SizedBox(width: 6.0),
                        Text(
                          tab.strFileName,
                          style: bIsSelected
                              ? context.uiBoldStyle.copyWith(fontSize: 11.0)
                              : context.uiStyle.copyWith(fontSize: 11.0, color: theme.colorScheme.onSurface.withValues(alpha: 0.5)),
                        ),
                        const SizedBox(width: 8.0),
                        GestureDetector(
                          onTap: () => _closeTab(tab.strId),
                          child: Icon(Icons.close_rounded, size: 12.0, color: theme.colorScheme.onSurface.withValues(alpha: 0.5)),
                        ),
                      ],
                    ),
                  ),
                );
              },
            ),
          ),

          // 2. 📌 Closeable Relation Studio Tab on Far Right
          InkWell(
            onTap: () {
              setState(() {
                if (bIsRelationActive) {
                  m_strActiveTabId = m_listTabs.isNotEmpty ? m_listTabs.last.strId : null;
                } else {
                  m_strActiveTabId = 'RELATION_STUDIO_TAB';
                }
              });
            },
            child: Container(
              padding: const EdgeInsets.symmetric(horizontal: 14.0),
              decoration: BoxDecoration(
                color: bIsRelationActive
                    ? (craftsmanColors.m_colorWarmAmber?.withValues(alpha: 0.15) ?? theme.cardColor)
                    : theme.scaffoldBackgroundColor,
                border: Border(
                  top: BorderSide(
                      color:
                          bIsRelationActive ? (craftsmanColors.m_colorWarmAmber ?? theme.colorScheme.primary) : Colors.transparent,
                      width: 2.0),
                  left: BorderSide(color: craftsmanColors.m_colorBorder ?? theme.dividerColor, width: 1.0),
                  right: BorderSide(color: craftsmanColors.m_colorBorder ?? theme.dividerColor, width: 1.0),
                ),
              ),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: <Widget>[
                  Icon(Icons.hub_rounded,
                      size: 14.0,
                      color: bIsRelationActive
                          ? (craftsmanColors.m_colorWarmAmber ?? theme.colorScheme.primary)
                          : theme.colorScheme.onSurface.withValues(alpha: 0.6)),
                  const SizedBox(width: 6.0),
                  Text(
                    m_language.getValue('TAB_RELATION_BUILDER'),
                    style: context.uiBoldStyle.copyWith(
                      fontSize: 11.0,
                      color: bIsRelationActive
                          ? (craftsmanColors.m_colorWarmAmber ?? theme.colorScheme.primary)
                          : theme.colorScheme.onSurface.withValues(alpha: 0.7),
                    ),
                  ),
                  if (bIsRelationActive) ...<Widget>[
                    const SizedBox(width: 8.0),
                    GestureDetector(
                      onTap: () {
                        setState(() {
                          m_strActiveTabId = m_listTabs.isNotEmpty ? m_listTabs.last.strId : null;
                        });
                      },
                      child: Icon(Icons.arrow_right_rounded, size: 12.0, color: theme.colorScheme.onSurface.withValues(alpha: 0.6)),
                    ),
                  ],
                ],
              ),
            ),
          ),
        ],
      ),
    );
  }

  // =========================================================================
  // 📌 Header Shell & EDX 8-Slot Focus Carousel Ribbon
  // =========================================================================

  Widget _buildHeaderShell(BuildContext context, ThemeData theme, CraftsmanColors craftsmanColors) {
    final List<String> lstEdxKeys = m_activeTab?.listEdxKeys ?? <String>[];

    return Container(
      height: 88.0,
      padding: const EdgeInsets.symmetric(vertical: 6.0, horizontal: 12.0),
      color: craftsmanColors.m_colorCardBg ?? theme.cardColor,
      child: Row(
        children: <Widget>[
          _buildEbfAnchorCard(context, theme, craftsmanColors),
          VerticalDivider(width: 16.0, thickness: 1.0, color: craftsmanColors.m_colorBorder ?? theme.dividerColor),
          Expanded(
            child: lstEdxKeys.isEmpty
                ? Center(
                    child: Text(
                      m_language.getValue('NO_EDX_INDEX'),
                      style: context.monoCaptionStyle,
                    ),
                  )
                : SingleChildScrollView(
                    scrollDirection: Axis.horizontal,
                    physics: const BouncingScrollPhysics(),
                    child: Row(
                      children: List<Widget>.generate(lstEdxKeys.length, (int iIndex) {
                        return Padding(
                          padding: const EdgeInsets.only(right: 8.0),
                          child: SizedBox(
                            width: 135.0,
                            child: _buildEdxSlotCard(context, iIndex, lstEdxKeys[iIndex], theme, craftsmanColors),
                          ),
                        );
                      }),
                    ),
                  ),
          ),
        ],
      ),
    );
  }

  Widget _buildEbfAnchorCard(BuildContext context, ThemeData theme, CraftsmanColors craftsmanColors) {
    final String strFileName = m_activeTab?.strFileName ??
        (m_strActiveEbfPath.isNotEmpty ? m_strActiveEbfPath.split(RegExp(r'[/\\]')).last : m_language.getValue('NO_TABLE_LOADED'));

    return Container(
      width: 150.0,
      padding: const EdgeInsets.all(8.0),
      decoration: BoxDecoration(
        color: theme.cardColor,
        borderRadius: BorderRadius.circular(6.0),
        border: Border.all(color: craftsmanColors.m_colorBorder ?? theme.dividerColor, width: 1.0),
      ),
      child: Row(
        children: <Widget>[
          Icon(Icons.folder_open_rounded, color: theme.colorScheme.primary, size: 20.0),
          const SizedBox(width: 8.0),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              mainAxisAlignment: MainAxisAlignment.center,
              children: <Widget>[
                Text(m_language.getValue('EBF_ANCHOR'),
                    style: context.uiBoldStyle.copyWith(fontSize: 10.0, color: theme.colorScheme.onSurface.withValues(alpha: 0.5))),
                Text(strFileName,
                    maxLines: 1, overflow: TextOverflow.ellipsis, style: context.uiBoldStyle.copyWith(fontSize: 11.0)),
              ],
            ),
          ),
        ],
      ),
    );
  }

  Widget _buildEdxSlotCard(BuildContext context, int iIndex, String strKeyExpr, ThemeData theme, CraftsmanColors craftsmanColors) {
    final int iCurrentActive = m_activeTab?.iActiveSlotIndex ?? m_iActiveSlotIndex;
    final bool bIsActiveSlot = (iIndex == iCurrentActive);
    final bool bHasYellowFocus = bIsActiveSlot && m_strCurrentSearchMode.startsWith('Seek');

    return InkWell(
      onTap: () => _switchEdxSlot(iIndex + 1),
      borderRadius: BorderRadius.circular(6.0),
      child: Container(
        padding: const EdgeInsets.all(8.0),
        decoration: BoxDecoration(
          color: bHasYellowFocus
              ? Colors.amber.withValues(alpha: 0.15)
              : (bIsActiveSlot
                  ? (craftsmanColors.m_colorCardActiveBg ?? theme.cardColor)
                  : (craftsmanColors.m_colorCardBg ?? theme.scaffoldBackgroundColor)),
          borderRadius: BorderRadius.circular(6.0),
          border: Border.all(
            color: bHasYellowFocus
                ? Colors.amber.shade700
                : (bIsActiveSlot ? theme.colorScheme.primary : (craftsmanColors.m_colorBorder ?? theme.dividerColor)),
            width: bHasYellowFocus ? 2.0 : (bIsActiveSlot ? 1.5 : 1.0),
          ),
        ),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          mainAxisAlignment: MainAxisAlignment.center,
          children: <Widget>[
            Row(
              mainAxisAlignment: MainAxisAlignment.spaceBetween,
              children: <Widget>[
                Text(
                  'Alt+F${iIndex + 1}',
                  style: context.uiBoldStyle.copyWith(
                      fontSize: 11.0,
                      color: bHasYellowFocus
                          ? Colors.amber.shade900
                          : (bIsActiveSlot ? theme.colorScheme.primary : theme.colorScheme.onSurface.withValues(alpha: 0.5))),
                ),
                Icon(Icons.vpn_key_rounded,
                    size: 12.0,
                    color: bHasYellowFocus
                        ? Colors.amber.shade900
                        : (bIsActiveSlot ? theme.colorScheme.primary : theme.colorScheme.onSurface.withValues(alpha: 0.3))),
              ],
            ),
            const SizedBox(height: 4.0),
            Text(
              strKeyExpr,
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: context.monoCaptionStyle,
            ),
          ],
        ),
      ),
    );
  }

  // =========================================================================
  // 🔍 Smart Seek / Locate Bar Component
  // =========================================================================

  Widget _buildSmartSeekBar(BuildContext context, ThemeData theme, CraftsmanColors craftsmanColors) {
    final int iActiveSlot = (m_activeTab?.iActiveSlotIndex ?? m_iActiveSlotIndex) + 1;
    final bool bIsLocate = m_strCurrentSearchMode == 'Locate';

    return Container(
      key: const Key('ez_db_smart_seek_bar'),
      height: 48.0,
      color: theme.cardColor,
      padding: const EdgeInsets.symmetric(horizontal: 12.0, vertical: 6.0),
      child: Row(
        children: <Widget>[
          Icon(Icons.search,
              size: 18.0, color: bIsLocate ? Colors.green : (craftsmanColors.m_colorWarmAmber ?? theme.colorScheme.primary)),
          const SizedBox(width: 8.0),
          Text(
            bIsLocate ? 'Locate:' : '${m_language.getValue('SEEK_SLOT_LABEL')} [$iActiveSlot]:',
            style: context.uiBoldStyle.copyWith(
                fontSize: 12.0,
                color: bIsLocate ? Colors.green.shade800 : (craftsmanColors.m_colorWarmAmber ?? theme.colorScheme.primary)),
          ),
          const SizedBox(width: 12.0),
          Expanded(
            child: TextField(
              key: const Key('ez_db_seek_input_field'),
              controller: m_controllerSeekInput,
              focusNode: m_focusNodeSeekInput,
              style: context.uiStyle,
              onSubmitted: (_) => _executeSeek(),
              decoration: InputDecoration(
                hintText: m_language.getValue('SEEK_HINT_INPUT'),
                hintStyle: context.uiStyle.copyWith(fontSize: 11.0, color: theme.colorScheme.onSurface.withValues(alpha: 0.35)),
                contentPadding: const EdgeInsets.symmetric(horizontal: 10.0, vertical: 8.0),
                filled: true,
                fillColor: theme.scaffoldBackgroundColor,
                border: OutlineInputBorder(borderRadius: BorderRadius.circular(4.0), borderSide: BorderSide.none),
              ),
            ),
          ),
          const SizedBox(width: 10.0),
          ElevatedButton.icon(
            key: const Key('ez_db_seek_action_button'),
            style: ElevatedButton.styleFrom(
              backgroundColor:
                  bIsLocate ? Colors.green.shade700 : (craftsmanColors.m_colorCraftsmanBrown ?? theme.colorScheme.primary),
              foregroundColor: Colors.white,
              padding: const EdgeInsets.symmetric(horizontal: 16.0),
              shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(4.0)),
            ),
            onPressed: () => _executeSeek(),
            icon: const Icon(Icons.arrow_forward, size: 14.0),
            label: Text(
              bIsLocate ? 'Locate (F3)' : m_language.getValue('BTN_SEEK_F3'),
              style: context.uiBoldStyle.copyWith(fontSize: 11.0, color: Colors.white),
            ),
          ),
        ],
      ),
    );
  }

  // =========================================================================
  // 📊 Part B: Dynamic DataGrid Workplace Architecture
  // =========================================================================

  Widget _buildDataGridWorkplace(BuildContext context, ThemeData theme, CraftsmanColors craftsmanColors, bool bUseDesktopMode) {
    if (!m_dbService.m_bIsOpen && m_activeTab == null) {
      return Center(
        child: Column(
          mainAxisAlignment: MainAxisAlignment.center,
          children: <Widget>[
            Icon(Icons.subtitles_off, size: 48.0, color: theme.dividerColor),
            const SizedBox(height: 12.0),
            Text(m_language.getValue('NO_DATASET_LOADED'),
                style: context.uiStyle.copyWith(fontSize: 14.0, color: theme.colorScheme.onSurface.withValues(alpha: 0.5))),
          ],
        ),
      );
    }

    final int? iHandle = m_activeTab?.iHandle;
    final List<EzField> lstFdt = m_dbService.getFdt(iHandle: iHandle);
    final List<String> lstHeaders = lstFdt.map((EzField f) => f.name).toList();
    final int iTotalRecords = m_dbService.getRecordCount(iHandle: iHandle);
    final double dScrollableWidth = lstHeaders.length * 150.0;

    return RepaintBoundary(
      child: Column(
        children: <Widget>[
          _buildGridHeaderRow(lstHeaders, dScrollableWidth, theme, craftsmanColors, bUseDesktopMode),
          Divider(height: 1.0, thickness: 1.0, color: craftsmanColors.m_colorBorder ?? theme.dividerColor),
          Expanded(
            child: ValueListenableBuilder<int>(
              valueListenable: m_notifierBufferUpdate,
              builder: (BuildContext context, int iUpdateSignal, Widget? child) {
                return Scrollbar(
                  controller: m_scrollControllerVertical,
                  child: ListView.builder(
                    controller: m_scrollControllerVertical,
                    itemExtent: 36.0,
                    // ignore: deprecated_member_use
                    cacheExtent: 600.0, // Pre-render buffer for smooth DataGrid scrolling
                    itemCount: iTotalRecords,
                    itemBuilder: (BuildContext context, int iRowIndex) {
                      return _buildResponsiveDataRow(
                          context, iRowIndex, lstHeaders, dScrollableWidth, theme, craftsmanColors, bUseDesktopMode);
                    },
                  ),
                );
              },
            ),
          ),
        ],
      ),
    );
  }

  Widget _buildGridHeaderRow(
      List<String> lstHeaders, double dScrollableWidth, ThemeData theme, CraftsmanColors craftsmanColors, bool bUseDesktopMode) {
    return SizedBox(
      height: 36.0,
      child: Row(
        children: <Widget>[
          Container(
            color: theme.cardColor,
            child: Row(
              children: <Widget>[
                if (bUseDesktopMode)
                  Container(
                    width: 64.0,
                    alignment: Alignment.center,
                    decoration: BoxDecoration(border: Border(right: BorderSide(color: theme.dividerColor, width: 0.5))),
                    child: Text(m_language.getValue('GRID_ACTIONS'),
                        style: context.monoBoldStyle.copyWith(color: theme.colorScheme.primary)),
                  ),
                Container(
                  width: 48.0,
                  alignment: Alignment.center,
                  decoration: BoxDecoration(border: Border(right: BorderSide(color: theme.dividerColor, width: 0.5))),
                  child: Text('#', style: context.monoBoldStyle.copyWith(color: theme.colorScheme.primary)),
                ),
                Container(
                  width: 24.0,
                  alignment: Alignment.center,
                  decoration: BoxDecoration(border: Border(right: BorderSide(color: theme.dividerColor, width: 1.0))),
                  child: Text('*',
                      style: context.monoBoldStyle.copyWith(color: craftsmanColors.m_colorZapRed ?? Colors.red, fontSize: 12.0)),
                ),
              ],
            ),
          ),
          Expanded(
            child: SingleChildScrollView(
              controller: m_scrollControllerHorizontalHeader,
              scrollDirection: Axis.horizontal,
              physics: const NeverScrollableScrollPhysics(),
              child: SizedBox(
                width: dScrollableWidth,
                child: Row(
                  children: lstHeaders.map((strColName) {
                    return Container(
                      width: 150.0,
                      padding: const EdgeInsets.symmetric(horizontal: 8.0),
                      alignment: Alignment.centerLeft,
                      decoration: BoxDecoration(
                          border:
                              Border(right: BorderSide(color: craftsmanColors.m_colorBorder ?? theme.dividerColor, width: 0.5))),
                      child: Text(strColName, style: context.monoBoldStyle.copyWith(color: theme.colorScheme.primary)),
                    );
                  }).toList(),
                ),
              ),
            ),
          ),
        ],
      ),
    );
  }

  Widget _buildResponsiveDataRow(BuildContext context, int iRowIndex, List<String> lstHeaders, double dScrollableWidth,
      ThemeData theme, CraftsmanColors craftsmanColors, bool bUseDesktopMode) {
    _ensureRowBufferedOptimized(iRowIndex);

    final Map<String, dynamic>? mapRow = m_mapRowCache[iRowIndex];
    final bool bIsLoaded = mapRow != null;
    final int iRecNo = iRowIndex + 1;
    final bool bIsZap = bIsLoaded ? (mapRow['bIsZap'] as bool) : false;
    final List<String> lstValues = bIsLoaded ? (mapRow['values'] as List<String>) : <String>[];
    final bool bIsSelected = (iRowIndex == m_iSelectedRowIndex);

    final Widget widgetActionButtons = Row(
      mainAxisSize: MainAxisSize.min,
      children: <Widget>[
        IconButton(
          icon: const Icon(Icons.check_circle, color: Colors.green, size: 18.0),
          tooltip: m_language.getValue('TOOLTIP_COMMIT_ROW'),
          onPressed: () => _commitRowChanges(iRowIndex),
          padding: EdgeInsets.zero,
          constraints: const BoxConstraints(),
        ),
        const SizedBox(width: 6.0),
        IconButton(
          icon: Icon(bIsZap ? Icons.restore : Icons.delete_forever, color: Colors.redAccent, size: 18.0),
          tooltip: bIsZap ? m_language.getValue('TOOLTIP_RESTORE_ROW') : m_language.getValue('TOOLTIP_DELETE_ROW'),
          onPressed: () => _toggleDeleteSelectedRow(iRowIndex),
          padding: EdgeInsets.zero,
          constraints: const BoxConstraints(),
        ),
      ],
    );

    final Widget widgetFrozenPane = Container(
      color: bIsSelected
          ? theme.colorScheme.primary.withValues(alpha: 0.12)
          : (iRowIndex.isEven ? theme.cardColor : theme.scaffoldBackgroundColor),
      child: Row(
        children: <Widget>[
          if (bUseDesktopMode)
            Container(
              width: 64.0,
              alignment: Alignment.center,
              decoration:
                  BoxDecoration(border: Border(right: BorderSide(color: theme.dividerColor.withValues(alpha: 0.5), width: 0.5))),
              child: widgetActionButtons,
            ),
          Container(
            width: 48.0,
            alignment: Alignment.center,
            decoration:
                BoxDecoration(border: Border(right: BorderSide(color: theme.dividerColor.withValues(alpha: 0.5), width: 0.5))),
            child: Text('$iRecNo', style: context.monoStyle.copyWith(color: theme.colorScheme.onSurface.withValues(alpha: 0.6))),
          ),
          Container(
            width: 24.0,
            alignment: Alignment.center,
            decoration: BoxDecoration(border: Border(right: BorderSide(color: theme.dividerColor, width: 1.5))),
            child: Text(bIsZap ? '*' : '', style: context.monoBoldStyle.copyWith(color: Colors.red, fontSize: 12.0)),
          ),
        ],
      ),
    );

    final Widget widgetScrollableData = Expanded(
      child: NotificationListener<ScrollNotification>(
        onNotification: (ScrollNotification notification) {
          if (notification is ScrollUpdateNotification) {
            m_scrollControllerHorizontalHeader.jumpTo(m_scrollControllerHorizontalBody.offset);
          }
          return true;
        },
        child: SingleChildScrollView(
          controller: m_scrollControllerHorizontalBody,
          scrollDirection: Axis.horizontal,
          child: SizedBox(
            width: dScrollableWidth,
            child: Row(
              children: List<Widget>.generate(lstHeaders.length, (int iColIdx) {
                final String strColName = lstHeaders[iColIdx];
                final String strCellValue = (bIsLoaded && iColIdx < lstValues.length) ? lstValues[iColIdx] : '';

                return _buildInlineCellInput(
                  iRowIndex: iRowIndex,
                  strFieldName: strColName,
                  strInitialValue: strCellValue,
                  bIsSelected: bIsSelected,
                  bIsZap: bIsZap,
                  theme: theme,
                );
              }),
            ),
          ),
        ),
      ),
    );

    final Widget widgetFullRow = InkWell(
      onTap: () {
        setState(() {
          m_iSelectedRowIndex = iRowIndex;
          m_iCurrentRecNo = iRecNo;
        });
      },
      child: Container(
        height: 36.0,
        decoration: BoxDecoration(border: Border(bottom: BorderSide(color: theme.dividerColor.withValues(alpha: 0.2)))),
        child: Row(
          children: <Widget>[
            widgetFrozenPane,
            widgetScrollableData,
          ],
        ),
      ),
    );

    if (!bUseDesktopMode) {
      return Dismissible(
        key: ValueKey('row_$iRowIndex'),
        direction: DismissDirection.endToStart,
        confirmDismiss: (_) async => false,
        background: Container(
          color: Colors.amber.shade100,
          alignment: Alignment.centerRight,
          padding: const EdgeInsets.symmetric(horizontal: 16.0),
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: <Widget>[
              Text('${m_language.getValue('GRID_ACTIONS')}:', style: context.uiBoldStyle),
              const SizedBox(width: 8.0),
              widgetActionButtons,
            ],
          ),
        ),
        child: widgetFullRow,
      );
    }

    return widgetFullRow;
  }

  Widget _buildInlineCellInput({
    required int iRowIndex,
    required String strFieldName,
    required String strInitialValue,
    required bool bIsSelected,
    required bool bIsZap,
    required ThemeData theme,
  }) {
    final String strKey = '${iRowIndex}_$strFieldName';
    final controller = m_mapCellControllers.putIfAbsent(
      strKey,
      () => TextEditingController(text: strInitialValue),
    );

    return Container(
      width: 150.0,
      height: 32.0,
      padding: const EdgeInsets.symmetric(horizontal: 4.0),
      alignment: Alignment.centerLeft,
      decoration: BoxDecoration(border: Border(right: BorderSide(color: theme.dividerColor.withValues(alpha: 0.3)))),
      child: TextField(
        controller: controller,
        enabled: !bIsZap,
        style: context.monoStyle.copyWith(
          color: bIsZap ? Colors.red : (bIsSelected ? theme.colorScheme.primary : theme.colorScheme.onSurface),
          decoration: bIsZap ? TextDecoration.lineThrough : TextDecoration.none,
        ),
        decoration: InputDecoration(
          isDense: true,
          contentPadding: const EdgeInsets.symmetric(horizontal: 6.0, vertical: 6.0),
          fillColor: bIsSelected ? theme.cardColor : Colors.transparent,
          filled: bIsSelected,
          border: OutlineInputBorder(
            borderRadius: BorderRadius.circular(2.0),
            borderSide: BorderSide(color: bIsSelected ? theme.colorScheme.primary.withValues(alpha: 0.4) : Colors.transparent),
          ),
        ),
        onChanged: (_) {
          if (!m_bIsDirty) {
            setState(() => m_bIsDirty = true);
          }
        },
        onSubmitted: (_) => _commitRowChanges(iRowIndex),
      ),
    );
  }

  // =========================================================================
  // ⚡ High-Performance Data Buffer Manager
  // =========================================================================

  static const int kChunkSize = 200;
  static const int kMaxCacheChunks = 10;

  final Map<int, Map<String, dynamic>> m_mapRowCache = <int, Map<String, dynamic>>{};
  final Set<int> m_setLoadingChunks = <int>{};
  final ValueNotifier<int> m_notifierBufferUpdate = ValueNotifier<int>(0);

  void _clearDataBuffer() {
    m_mapRowCache.clear();
    m_setLoadingChunks.clear();
    m_notifierBufferUpdate.value++;
  }

  void _ensureRowBufferedOptimized(int iRowIndex) {
    final int iChunkIndex = iRowIndex ~/ kChunkSize;
    if (m_mapRowCache.containsKey(iRowIndex) || m_setLoadingChunks.contains(iChunkIndex)) {
      return;
    }

    m_setLoadingChunks.add(iChunkIndex);

    Future<void>.microtask(() {
      final int? iHandle = m_activeTab?.iHandle;
      final int iTotalRecords = m_dbService.getRecordCount(iHandle: iHandle);

      if (iTotalRecords <= 0) {
        m_setLoadingChunks.remove(iChunkIndex);
        return;
      }

      final int iStartRec = (iChunkIndex * kChunkSize) + 1;
      final int iEndRec = (iStartRec + kChunkSize - 1).clamp(1, iTotalRecords);
      final int iCountToFetch = iEndRec - iStartRec + 1;

      final List<EzField> lstFdt = m_dbService.getFdt(iHandle: iHandle);
      m_dbService.goTo(iStartRec, iHandle: iHandle);

      final List<EzRecordReader> lstReaders = m_dbService.readRecordVector(
        iCount: iCountToFetch,
        iHandle: iHandle,
      );

      for (int iIdx = 0; iIdx < lstReaders.length; iIdx++) {
        final int iRecNo = iStartRec + iIdx;
        final int iRowIdx = iRecNo - 1;
        final EzRecordReader reader = lstReaders[iIdx];
        final bool bIsZap = m_dbService.isDeleted(iRecNo);

        final List<String> lstValues = lstFdt.map((field) {
          return reader.stringAt(field.offset, field.len);
        }).toList();

        m_mapRowCache[iRowIdx] = <String, dynamic>{
          'iRecNo': iRecNo,
          'bIsZap': bIsZap,
          'values': lstValues,
        };
      }

      if (m_mapRowCache.length > (kChunkSize * kMaxCacheChunks)) {
        final List<int> lstKeys = m_mapRowCache.keys.toList()..sort();
        final int iRemoveCount = lstKeys.length - (kChunkSize * kMaxCacheChunks);
        for (int i = 0; i < iRemoveCount; i++) {
          m_mapRowCache.remove(lstKeys[i]);
        }
      }

      m_setLoadingChunks.remove(iChunkIndex);
      m_notifierBufferUpdate.value++;
    });
  }

  // =========================================================================
  // 📱 Mobile Navigation Dock (< 600px)
  // =========================================================================

  Widget _buildMobileBottomDock(BuildContext context, ThemeData theme, CraftsmanColors craftsmanColors) {
    return BottomNavigationBar(
      key: const Key('ez_db_mobile_bottom_dock'),
      backgroundColor: craftsmanColors.m_colorHeaderBg ?? theme.cardColor,
      selectedItemColor: theme.colorScheme.primary,
      unselectedItemColor: theme.colorScheme.onSurface.withValues(alpha: 0.5),
      currentIndex: 0,
      type: BottomNavigationBarType.fixed,
      selectedLabelStyle: context.uiStyle.copyWith(fontSize: 10.0),
      unselectedLabelStyle: context.uiStyle.copyWith(fontSize: 10.0),
      items: <BottomNavigationBarItem>[
        BottomNavigationBarItem(icon: const Icon(Icons.folder), label: m_language.getValue('NVBAR_OPEN')),
        BottomNavigationBarItem(icon: const Icon(Icons.search), label: m_language.getValue('NVBAR_SEEK')),
        BottomNavigationBarItem(icon: const Icon(Icons.add_box), label: m_language.getValue('NVBAR_ADD')),
        BottomNavigationBarItem(icon: const Icon(Icons.settings), label: m_language.getValue('NVBAR_SETTINGS')),
      ],
    );
  }
}
