/* =================================================================================
 * 📁 FILE: build_relation_view.dart
 * ---------------------------------------------------------------------------------
 * Copyrights (c) 2026 ezLink.io All rights reserved.
 * @ Author : CHI-HSIUNG YANG
 * ---------------------------------------------------------------------------------
 * 4-STAGE RELATION WIZARD UX VISUAL WORKFLOW:
 * ---------------------------------------------------------------------------------
 *  +-------------------------------------------------------------------------------------------------------------+
 *  | LEFT PANEL (340px Config Wizard)                 | RIGHT PANEL (Topology & Live DataGrid Preview)           |
 *  +--------------------------------------------------+----------------------------------------------------------+
 *  | [Stage 1: View Identity & Join Mode Selection]   | 🔗 RELATION TOPOLOGY MAP                                 |
 *  |   - Specify View Name (e.g., CustomerOrdersView) |   [customer.ebf] (Master)                                |
 *  |   - Select Driving Master Table (Index 0)        |         │ (TAG_MASTER_KEY == TAG_CHILD_KEY)              |
 *  |   - Select Linked Child Table (Index 1)          |         ▼                                                |
 *  |   - Choose Join Mode: LEFT JOIN vs INNER JOIN    |   [orders.ebf]   (Child) [LEFT JOIN]                     |
 *  |                                                  | ──────────────────────────────────────────────────────── |
 *  | [Stage 2: Strict 1:1 Tag Geometry Mapping]       | 📊 LIVE STRUCTURED DATAGRID PREVIEW                      |
 *  |   - Select Master EDX Index Tag                  | +-------+-------------+--------------+-----------------+ |
 *  |   - Select Target Child EDX Index Tag            | | REC#  | CUST_ID     | CUST_NAME    | ORDER_NO        | |
 *  |   - Perform 1:1 Geometry Alignment Audit         | +-------+-------------+--------------+-----------------+ |
 *  |                                                  | | 1     | C000000001  | ACME Corp    | ORD-2026-0001   | |
 *  | [Stage 3: Field Projection Checklist]            | | 2     | C000000002  | Globex Inc   |               * | |
 *  |   - Check/Uncheck individual Master/Child fields | +-------+-------------+--------------+-----------------+ |
 *  |                                                  | (* Blank Padding rendered on missing child record)       |
 *  | [Stage 4: Execution & Persistence Actions]       |                                                          |
 *  |   - [Build View] Spawn active in-memory handle   |                                                          |
 *  |   - [Save .ERL] Export layout descriptor to file |                                                          |
 *  +--------------------------------------------------+----------------------------------------------------------+ 
 *  ---------------------------------------------------------------------------------
 *  Workbench Panel for Building, Saving, Loading, and Previewing Relation Views (.ERL). 
 *  Fully localized with m_language.getValue() integration. 
 * =================================================================================
 */

import 'dart:math' as math;
import 'dart:ui';
import 'package:file_picker/file_picker.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import '../../services/db_service.dart';
import '../../services/ez_dbengine.dart';
import '../../theme/app_theme.dart';
import '../../toolbox/ez_notification.dart';
import '../../toolbox/ez_output.dart';
import '../../toolbox/language.dart';
import '../main_page.dart';

/// Model for field projection check items
class RlFieldProjectionItem {
  final int ebfIndex;
  final String ebfFileName;
  final String fieldName;
  final String fieldType;
  final int fieldLen;
  bool isSelected;
  String aliasName;

  RlFieldProjectionItem({
    required this.ebfIndex,
    required this.ebfFileName,
    required this.fieldName,
    required this.fieldType,
    required this.fieldLen,
    this.isSelected = true,
    required this.aliasName,
  });
}

class BuildRelationView extends StatefulWidget {
  final List<EbfTabContext> openedTabs;
  final EbfTabContext tab; // Bound exclusively to this tab instance
  final VoidCallback? onCollapse;

  const BuildRelationView({
    super.key,
    required this.openedTabs,
    required this.tab,
    this.onCollapse,
  });

  @override
  State<BuildRelationView> createState() => _BuildRelationViewState();
}

class _BuildRelationViewState extends State<BuildRelationView> {
  final DbService m_dbService = DbService.instance;
  final Language m_language = Language.instance;

  late final TextEditingController m_controllerViewName;
  int m_iJoinMode = 0; // 0: LEFT JOIN, 1: INNER JOIN

  EbfTabContext? m_selectedMasterTab;
  EbfTabContext? m_selectedSlaveTab;

  String? m_selectedMasterTagName;
  String? m_selectedSlaveTagName;

  final List<RlFieldProjectionItem> m_listProjections = <RlFieldProjectionItem>[];

  // Active Relation View execution states
  int m_hActiveRelation = 0;
  List<EzRecordReader> m_listRelationRecords = <EzRecordReader>[];
  bool m_bIsViewActive = false;

  // Data Preview Grid Selection Light-Bar Row Cursor & Focus Node
  int m_iSelectedRelationRowIndex = 0;
  final FocusNode m_gridFocusNode = FocusNode();

  final ScrollController m_scrollH = ScrollController();
  final ScrollController m_scrollV = ScrollController();

  @override
  void initState() {
    super.initState();
    m_controllerViewName = TextEditingController(text: 'RL_VIEW_01');

    // Default Master Tab directly to this toolchain's owned tab
    m_selectedMasterTab = widget.tab;

    // 🎯 Fix: Do not auto-select slave tab to prevent auto-populating fields from other opened tabs
    m_selectedSlaveTab = null;

    _rebuildFieldProjections();
  }

  @override
  void dispose() {
    m_controllerViewName.dispose();
    m_scrollH.dispose();
    m_scrollV.dispose();
    m_gridFocusNode.dispose();
    _destroyActiveRelationView();
    super.dispose();
  }

  void _destroyActiveRelationView() {
    if (m_hActiveRelation != 0) {
      m_dbService.rlDestroyView(m_hActiveRelation);
      m_hActiveRelation = 0;
      m_bIsViewActive = false;
    }
  }

  /// Clears DataGrid records and resets relation state
  void _clearRelationData() {
    _destroyActiveRelationView();
    setState(() {
      m_listRelationRecords.clear();
      m_iSelectedRelationRowIndex = 0;
      m_bIsViewActive = false;
    });
    ezOutput('[Relation Studio] Cleared DataGrid records and reset relation state.');
  }

  /// Rebuilds selectable field projection list from master & slave EBFs
  void _rebuildFieldProjections() {
    setState(() {
      m_listProjections.clear();

      if (m_selectedMasterTab != null && m_selectedMasterTab!.iHandle != 0) {
        final List<EzField> masterFields = m_dbService.getFdt(iHandle: m_selectedMasterTab!.iHandle);
        for (final f in masterFields) {
          m_listProjections.add(
            RlFieldProjectionItem(
              ebfIndex: 0,
              ebfFileName: m_selectedMasterTab!.strFileName,
              fieldName: f.name,
              fieldType: f.type,
              fieldLen: f.len,
              isSelected: true,
              aliasName: f.name,
            ),
          );
        }
      }

      if (m_selectedSlaveTab != null && m_selectedSlaveTab!.iHandle != 0) {
        final List<EzField> slaveFields = m_dbService.getFdt(iHandle: m_selectedSlaveTab!.iHandle);
        final String slavePrefix = m_selectedSlaveTab!.strFileName.split('.').first;
        for (final f in slaveFields) {
          m_listProjections.add(
            RlFieldProjectionItem(
              ebfIndex: 1,
              ebfFileName: m_selectedSlaveTab!.strFileName,
              fieldName: f.name,
              fieldType: f.type,
              fieldLen: f.len,
              isSelected: true,
              aliasName: '${slavePrefix}_${f.name}',
            ),
          );
        }
      }
    });
  }

  /// Generates standardized .ERL naming rule: ebfname_masteredxname+_+slaveedxname.erl
  String _generateStandardErlFileName() {
    final String masterName = m_selectedMasterTab?.strFileName.replaceAll(RegExp(r'\.ebf$', caseSensitive: false), '') ?? 'master';
    final String masterEdx = m_selectedMasterTagName?.trim() ?? 'NONE';
    final String slaveEdx = m_selectedSlaveTagName?.trim() ?? 'NONE';

    return '${masterName}_$masterEdx+_+$slaveEdx.erl';
  }

  /// Builds RlViewDesc data structure
  RlViewDesc? _buildViewDescriptor() {
    if (m_selectedMasterTab == null || m_selectedMasterTab!.iHandle == 0) return null;

    final String viewName = m_controllerViewName.text.trim().isEmpty ? 'RL_VIEW' : m_controllerViewName.text.trim();
    final List<int> ebfHandles = <int>[m_selectedMasterTab!.iHandle];
    if (m_selectedSlaveTab != null && m_selectedSlaveTab!.iHandle != 0) {
      ebfHandles.add(m_selectedSlaveTab!.iHandle);
    }

    final List<RlNode> selectedNodes = m_listProjections
        .where((item) => item.isSelected)
        .map((item) => RlNode(
              ebfIndex: item.ebfIndex,
              fieldName: item.fieldName,
              aliasName: item.aliasName.isEmpty ? item.fieldName : item.aliasName,
            ))
        .toList();

    final List<RlLink> links = <RlLink>[];
    if (m_selectedSlaveTab != null && m_selectedSlaveTagName != null) {
      links.add(
        RlLink(
          parentEbfIndex: 0,
          childEbfIndex: 1,
          parentFkOffsets: <int>[0],
          parentFkLens: <int>[10],
          childTagName: m_selectedSlaveTagName!,
        ),
      );
    }

    return RlViewDesc(
      relationName: viewName,
      joinMode: m_iJoinMode,
      ebfHandles: ebfHandles,
      nodes: selectedNodes,
      links: links,
    );
  }

  /// 1. Action: Build Relation View
  void _executeBuildView() {
    final RlViewDesc? desc = _buildViewDescriptor();
    if (desc == null) return;

    _destroyActiveRelationView();
    final int hRel = m_dbService.rlBuildView(desc);

    if (hRel != 0) {
      setState(() {
        m_hActiveRelation = hRel;
        m_bIsViewActive = false;
      });

      EzNotification.showTopPanel(
        context,
        title: m_language.getValue('REL_NOTIF_BUILD_SUCCESS_TITLE'),
        message:
            '${m_language.getValue('REL_NOTIF_BUILD_SUCCESS_MSG')} [${desc.relationName}] (#0x${hRel.toRadixString(16).toUpperCase()})',
        icon: Icons.check_circle_outline_rounded,
        accentColor: Colors.amber.shade800,
      );
    } else {
      EzNotification.showTopPanel(
        context,
        title: m_language.getValue('REL_NOTIF_BUILD_FAIL_TITLE'),
        message: m_language.getValue('REL_NOTIF_BUILD_FAIL_MSG'),
        icon: Icons.error_outline_rounded,
        accentColor: Colors.red,
      );
    }
  }

  /// 2. Action: Save .ERL File
  Future<void> _executeSaveErlFile() async {
    final RlViewDesc? desc = _buildViewDescriptor();
    if (desc == null) return;

    final String defaultFileName = _generateStandardErlFileName();
    final String? strSavePath = await FilePicker.platform.saveFile(
      dialogTitle: m_language.getValue('REL_DIALOG_SAVE_TITLE'),
      fileName: defaultFileName,
      type: FileType.custom,
      allowedExtensions: <String>['erl'],
    );

    if (!mounted) return;

    if (strSavePath != null) {
      final int iStatus = m_dbService.rlSaveViewFile(desc, strSavePath);
      if (iStatus == 0) {
        EzNotification.showTopPanel(
          context,
          title: m_language.getValue('REL_NOTIF_SAVE_SUCCESS_TITLE'),
          message: '${m_language.getValue('REL_NOTIF_SAVE_SUCCESS_MSG')} $strSavePath',
          icon: Icons.save_rounded,
          accentColor: Colors.amber.shade800,
        );
      }
    }
  }

  /// 3. Action: Load .ERL File
  Future<void> _executeLoadErlFile() async {
    final FilePickerResult? result = await FilePicker.platform.pickFiles(
      type: FileType.custom,
      allowedExtensions: <String>['erl'],
    );

    if (!mounted) return;

    if (result != null && result.files.isNotEmpty && result.files.single.path != null) {
      final String strPath = result.files.single.path!;
      final List<int> handles = widget.openedTabs.map((t) => t.iHandle).where((h) => h != 0).toList();

      if (handles.isEmpty) {
        EzNotification.showTopPanel(
          context,
          title: m_language.getValue('REL_NOTIF_LOAD_FAIL_TITLE'),
          message: m_language.getValue('REL_NOTIF_LOAD_FAIL_MSG'),
          icon: Icons.warning_amber_rounded,
          accentColor: Colors.orange,
        );
        return;
      }

      _destroyActiveRelationView();
      final int hRel = m_dbService.rlLoadViewFile(strPath, handles);

      if (hRel != 0) {
        setState(() {
          m_hActiveRelation = hRel;
          m_bIsViewActive = false;
        });

        EzNotification.showTopPanel(
          context,
          title: m_language.getValue('REL_NOTIF_LOAD_SUCCESS_TITLE'),
          message: '${m_language.getValue('REL_NOTIF_LOAD_SUCCESS_MSG')} $strPath',
          icon: Icons.folder_open_rounded,
          accentColor: Colors.amber.shade800,
        );
      } else {
        EzNotification.showTopPanel(
          context,
          title: m_language.getValue('REL_NOTIF_COMPAT_FAIL_TITLE'),
          message: m_language.getValue('REL_NOTIF_COMPAT_FAIL_MSG'),
          icon: Icons.gpp_bad_rounded,
          accentColor: Colors.redAccent,
        );
      }
    }
  }

  /// 4. Action: Activate View & Preview Records
  void _executeActivateView() {
    if (m_hActiveRelation == 0) {
      _executeBuildView();
    }

    if (m_hActiveRelation == 0) return;

    final List<RlFieldProjectionItem> selectedItems = m_listProjections.where((i) => i.isSelected).toList();
    int recordSize = 0;
    for (final item in selectedItems) {
      recordSize += item.fieldLen;
    }
    if (recordSize == 0) recordSize = 128;

    final List<EzRecordReader> readers = m_dbService.rlGetRecordVector(
      m_hActiveRelation,
      recordSize,
      count: 200,
    );

    setState(() {
      m_listRelationRecords = readers;
      m_iSelectedRelationRowIndex = 0;
      m_bIsViewActive = true;
    });

    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (m_gridFocusNode.canRequestFocus) {
        m_gridFocusNode.requestFocus();
      }
    });

    ezOutput('[Relation Studio] Activated View with ${readers.length} stitched records.');
  }

  /// Auto-scroll vertical viewport to keep active light-bar row visible
  void _ensureRowVisible(int index) {
    if (!m_scrollV.hasClients) return;
    const double itemExtent = 32.0;
    final double targetOffset = index * itemExtent;
    final double currentOffset = m_scrollV.offset;
    final double viewportHeight = m_scrollV.position.viewportDimension;

    if (targetOffset < currentOffset) {
      m_scrollV.jumpTo(targetOffset);
    } else if (targetOffset + itemExtent > currentOffset + viewportHeight) {
      m_scrollV.jumpTo(targetOffset + itemExtent - viewportHeight);
    }
  }

  /// Helper widget for rendering Master / Child table selection dropdowns
  Widget _buildTableDropdown({
    required String strLabelText,
    required EbfTabContext? selectedTab,
    required ValueChanged<EbfTabContext?> onChanged,
  }) {
    return DropdownButtonFormField<EbfTabContext>(
      initialValue: selectedTab,
      isDense: true,
      decoration: InputDecoration(
        labelText: strLabelText,
        isDense: true,
      ),
      items: widget.openedTabs
          .map((tab) => DropdownMenuItem<EbfTabContext>(
                value: tab,
                child: Text(
                  tab.strFileName,
                  style: const TextStyle(fontSize: 11.0),
                ),
              ))
          .toList(),
      onChanged: onChanged,
    );
  }

  /// Unified Dark-Amber Craftsman Button Style Supplier
  ButtonStyle _getDarkAmberButtonStyle(BuildContext context, CraftsmanColors craftsmanColors, {bool bHighlightBorder = false}) {
    final Color amberColor = craftsmanColors.m_colorWarmAmber ?? Colors.amber.shade700;
    final ThemeData theme = Theme.of(context);

    return ElevatedButton.styleFrom(
      backgroundColor: theme.cardColor,
      foregroundColor: amberColor,
      elevation: 0.0,
      visualDensity: VisualDensity.compact,
      side: BorderSide(
        color: amberColor,
        width: bHighlightBorder ? 1.5 : 1.0,
      ),
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(4.0),
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final ThemeData theme = Theme.of(context);
    final CraftsmanColors craftsmanColors = context.craftsmanColors;
    final Color amberColor = craftsmanColors.m_colorWarmAmber ?? Colors.amber.shade700;

    return Row(
      children: <Widget>[
        // Left Configuration Panel
        Container(
          width: 440.0,
          color: theme.cardColor,
          padding: const EdgeInsets.all(12.0),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: <Widget>[
              // Header
              Row(
                mainAxisAlignment: MainAxisAlignment.spaceBetween,
                children: <Widget>[
                  Text(m_language.getValue('REL_PANEL_TITLE'), style: context.uiBoldStyle.copyWith(fontSize: 13.0)),
                  if (widget.onCollapse != null)
                    IconButton(
                      icon: const Icon(Icons.arrow_drop_down_rounded, size: 26.0),
                      onPressed: widget.onCollapse,
                      padding: EdgeInsets.zero,
                      constraints: const BoxConstraints(),
                    ),
                ],
              ),
              const SizedBox(height: 8.0),

              // View Name Input
              TextField(
                controller: m_controllerViewName,
                style: context.uiStyle,
                decoration: InputDecoration(
                  labelText: m_language.getValue('REL_VIEW_NAME_LABEL'),
                  isDense: true,
                  border: const OutlineInputBorder(),
                ),
              ),
              const SizedBox(height: 8.0),

              // Section 1: Tables & Join Mode
              Text(m_language.getValue('REL_SECTION_TABLES_JOIN'),
                  style: context.uiBoldStyle.copyWith(fontSize: 11.0, color: amberColor)),
              const SizedBox(height: 4.0),
              Row(
                children: <Widget>[
                  Expanded(
                    child: _buildTableDropdown(
                      strLabelText: m_language.getValue('REL_MASTER_EBF_LABEL'),
                      selectedTab: m_selectedMasterTab,
                      onChanged: (val) {
                        setState(() {
                          m_selectedMasterTab = val;
                          _rebuildFieldProjections();
                        });
                      },
                    ),
                  ),
                  const SizedBox(width: 8.0),
                  Expanded(
                    child: _buildTableDropdown(
                      strLabelText: m_language.getValue('REL_CHILD_EBF_LABEL'),
                      selectedTab: m_selectedSlaveTab,
                      onChanged: (val) {
                        setState(() {
                          m_selectedSlaveTab = val;
                          _rebuildFieldProjections();
                        });
                      },
                    ),
                  ),
                ],
              ),
              const SizedBox(height: 6.0),

              // SegmentedButton
              SizedBox(
                width: double.infinity,
                child: SegmentedButton<int>(
                  style: ButtonStyle(
                    backgroundColor: WidgetStateProperty.resolveWith<Color?>((states) {
                      if (states.contains(WidgetState.selected)) {
                        return amberColor.withValues(alpha: 0.2);
                      }
                      return theme.cardColor;
                    }),
                    foregroundColor: WidgetStateProperty.resolveWith<Color?>((states) {
                      if (states.contains(WidgetState.selected)) {
                        return amberColor;
                      }
                      return theme.colorScheme.onSurface.withValues(alpha: 0.6);
                    }),
                    side: WidgetStateProperty.all(
                      BorderSide(color: amberColor, width: 1.0),
                    ),
                  ),
                  segments: const <ButtonSegment<int>>[
                    ButtonSegment<int>(
                        value: 0, label: Text('LEFT JOIN', style: TextStyle(fontSize: 10.0, fontWeight: FontWeight.bold))),
                    ButtonSegment<int>(
                        value: 1, label: Text('INNER JOIN', style: TextStyle(fontSize: 10.0, fontWeight: FontWeight.bold))),
                  ],
                  selected: <int>{m_iJoinMode},
                  onSelectionChanged: (Set<int> newSelection) {
                    setState(() {
                      m_iJoinMode = newSelection.first;
                    });
                  },
                ),
              ),
              const SizedBox(height: 8.0),

              // Section 2: EDX Key Pairing
              Text(m_language.getValue('REL_SECTION_EDX_KEYS'),
                  style: context.uiBoldStyle.copyWith(fontSize: 11.0, color: amberColor)),
              const SizedBox(height: 4.0),
              Row(
                children: <Widget>[
                  Expanded(
                    child: DropdownButtonFormField<String>(
                      initialValue: m_selectedMasterTagName,
                      isDense: true,
                      decoration: InputDecoration(labelText: m_language.getValue('REL_MASTER_EDX_LABEL'), isDense: true),
                      items: (m_selectedMasterTab?.listEdxKeys ?? <String>[])
                          .map((k) =>
                              DropdownMenuItem(value: k.split(' ').first, child: Text(k, style: const TextStyle(fontSize: 10.0))))
                          .toList(),
                      onChanged: (v) => setState(() => m_selectedMasterTagName = v),
                    ),
                  ),
                  const SizedBox(width: 8.0),
                  Expanded(
                    child: DropdownButtonFormField<String>(
                      initialValue: m_selectedSlaveTagName,
                      isDense: true,
                      decoration: InputDecoration(labelText: m_language.getValue('REL_CHILD_EDX_LABEL'), isDense: true),
                      items: (m_selectedSlaveTab?.listEdxKeys ?? <String>[])
                          .map((k) =>
                              DropdownMenuItem(value: k.split(' ').first, child: Text(k, style: const TextStyle(fontSize: 10.0))))
                          .toList(),
                      onChanged: (v) => setState(() => m_selectedSlaveTagName = v),
                    ),
                  ),
                ],
              ),
              const SizedBox(height: 8.0),

              // Section 3: Field Projections Checklist
              Row(
                mainAxisAlignment: MainAxisAlignment.spaceBetween,
                children: <Widget>[
                  Text(m_language.getValue('REL_SECTION_PROJECTIONS'),
                      style: context.uiBoldStyle.copyWith(fontSize: 11.0, color: amberColor)),
                  Row(
                    children: <Widget>[
                      InkWell(
                        onTap: () => setState(() {
                          for (final i in m_listProjections) {
                            i.isSelected = true;
                          }
                        }),
                        child: Text(m_language.getValue('BTN_SELECT_ALL'), style: TextStyle(fontSize: 10.0, color: amberColor)),
                      ),
                      const SizedBox(width: 8.0),
                      InkWell(
                        onTap: () => setState(() {
                          for (final i in m_listProjections) {
                            i.isSelected = false;
                          }
                        }),
                        child: Text(m_language.getValue('BTN_DESELECT_ALL'),
                            style: const TextStyle(fontSize: 10.0, color: Colors.grey)),
                      ),
                    ],
                  ),
                ],
              ),
              const SizedBox(height: 4.0),

              Expanded(
                child: Container(
                  decoration: BoxDecoration(
                    border: Border.all(color: craftsmanColors.m_colorBorder ?? theme.dividerColor),
                    borderRadius: BorderRadius.circular(4.0),
                  ),
                  child: ListView.builder(
                    itemCount: m_listProjections.length,
                    itemBuilder: (context, index) {
                      final item = m_listProjections[index];
                      return Material(
                        color: Colors.transparent,
                        child: Container(
                          padding: const EdgeInsets.symmetric(horizontal: 6.0, vertical: 4.0),
                          decoration: BoxDecoration(
                            border: Border(bottom: BorderSide(color: theme.dividerColor.withValues(alpha: 0.2))),
                          ),
                          child: Row(
                            children: <Widget>[
                              Checkbox(
                                value: item.isSelected,
                                activeColor: amberColor,
                                visualDensity: VisualDensity.compact,
                                onChanged: (v) => setState(() => item.isSelected = v ?? false),
                              ),
                              Expanded(
                                child: Column(
                                  crossAxisAlignment: CrossAxisAlignment.start,
                                  children: <Widget>[
                                    Text(
                                      '${item.fieldName} (${item.fieldType}, ${item.fieldLen}B)',
                                      style: context.monoStyle.copyWith(fontSize: 11.0, fontWeight: FontWeight.bold),
                                    ),
                                    Text(
                                      item.ebfFileName,
                                      style: context.monoCaptionStyle.copyWith(fontSize: 9.0, color: amberColor),
                                    ),
                                  ],
                                ),
                              ),
                            ],
                          ),
                        ),
                      );
                    },
                  ),
                ),
              ),

              const SizedBox(height: 8.0),

              // Bottom 4-Action Button Toolbar Matrix
              Column(
                children: <Widget>[
                  Row(
                    children: <Widget>[
                      Expanded(
                        child: ElevatedButton.icon(
                          style: _getDarkAmberButtonStyle(context, craftsmanColors),
                          onPressed: _executeBuildView,
                          icon: Icon(Icons.hub_rounded, size: 14.0, color: amberColor),
                          label: Text(m_language.getValue('REL_BTN_BUILD'),
                              style: TextStyle(fontSize: 11.0, color: amberColor, fontWeight: FontWeight.bold)),
                        ),
                      ),
                      const SizedBox(width: 6.0),
                      Expanded(
                        child: ElevatedButton.icon(
                          style: _getDarkAmberButtonStyle(context, craftsmanColors),
                          onPressed: _executeSaveErlFile,
                          icon: Icon(Icons.save_rounded, size: 14.0, color: amberColor),
                          label: Text(m_language.getValue('REL_BTN_SAVE'),
                              style: TextStyle(fontSize: 11.0, color: amberColor, fontWeight: FontWeight.bold)),
                        ),
                      ),
                    ],
                  ),
                  const SizedBox(height: 4.0),
                  Row(
                    children: <Widget>[
                      Expanded(
                        child: ElevatedButton.icon(
                          style: _getDarkAmberButtonStyle(context, craftsmanColors),
                          onPressed: _executeLoadErlFile,
                          icon: Icon(Icons.folder_open_rounded, size: 14.0, color: amberColor),
                          label: Text(m_language.getValue('REL_BTN_LOAD'),
                              style: TextStyle(fontSize: 11.0, color: amberColor, fontWeight: FontWeight.bold)),
                        ),
                      ),
                      const SizedBox(width: 6.0),
                      Expanded(
                        child: ElevatedButton.icon(
                          style: _getDarkAmberButtonStyle(context, craftsmanColors, bHighlightBorder: true),
                          onPressed: _executeActivateView,
                          icon: Icon(Icons.play_arrow_rounded, size: 14.0, color: amberColor),
                          label: Text(m_language.getValue('REL_BTN_ACTIVATE'),
                              style: TextStyle(fontSize: 11.0, color: amberColor, fontWeight: FontWeight.bold)),
                        ),
                      ),
                    ],
                  ),
                ],
              ),
            ],
          ),
        ),

        // Right Preview Panel: Stitched Read-Only DataGrid
        Expanded(
          child: Container(
            color: theme.scaffoldBackgroundColor,
            child: !m_bIsViewActive
                ? Center(
                    child: Column(
                      mainAxisAlignment: MainAxisAlignment.center,
                      children: <Widget>[
                        Icon(Icons.hub_outlined, size: 64.0, color: theme.dividerColor),
                        const SizedBox(height: 12.0),
                        Text(
                          m_language.getValue('REL_PREVIEW_HINT'),
                          style: context.uiStyle.copyWith(color: theme.colorScheme.onSurface.withValues(alpha: 0.5)),
                        ),
                      ],
                    ),
                  )
                : Column(
                    children: <Widget>[
                      Container(
                        height: 36.0,
                        padding: const EdgeInsets.symmetric(horizontal: 12.0),
                        color: theme.cardColor,
                        child: Row(
                          mainAxisAlignment: MainAxisAlignment.spaceBetween,
                          crossAxisAlignment: CrossAxisAlignment.center,
                          children: <Widget>[
                            Text(
                              '${m_language.getValue('REL_PREVIEW_TITLE')} (${m_listRelationRecords.length} REC)',
                              style: context.monoBoldStyle.copyWith(color: amberColor, fontSize: 11.0),
                            ),
                            OutlinedButton.icon(
                              style: OutlinedButton.styleFrom(
                                foregroundColor: Colors.redAccent,
                                side: const BorderSide(color: Colors.redAccent, width: 1.0),
                                padding: const EdgeInsets.symmetric(horizontal: 8.0, vertical: 4.0),
                                minimumSize: Size.zero,
                                tapTargetSize: MaterialTapTargetSize.shrinkWrap,
                                visualDensity: VisualDensity.compact,
                              ),
                              onPressed: _clearRelationData,
                              icon: const Icon(Icons.cleaning_services_rounded, size: 12.0, color: Colors.redAccent),
                              label: Text(
                                m_language.getValue('REL_BTN_CLEAR'),
                                style: const TextStyle(fontSize: 10.0, color: Colors.redAccent, fontWeight: FontWeight.bold),
                              ),
                            ),
                          ],
                        ),
                      ),
                      const Divider(height: 1.0, thickness: 1.0),

                      // DataGrid Container
                      Expanded(
                        child: Focus(
                          focusNode: m_gridFocusNode,
                          onKeyEvent: (FocusNode node, KeyEvent event) {
                            if (event is KeyDownEvent || event is KeyRepeatEvent) {
                              if (event.logicalKey == LogicalKeyboardKey.arrowDown) {
                                if (m_iSelectedRelationRowIndex < m_listRelationRecords.length - 1) {
                                  setState(() {
                                    m_iSelectedRelationRowIndex++;
                                  });
                                  _ensureRowVisible(m_iSelectedRelationRowIndex);
                                }
                                return KeyEventResult.handled;
                              } else if (event.logicalKey == LogicalKeyboardKey.arrowUp) {
                                if (m_iSelectedRelationRowIndex > 0) {
                                  setState(() {
                                    m_iSelectedRelationRowIndex--;
                                  });
                                  _ensureRowVisible(m_iSelectedRelationRowIndex);
                                }
                                return KeyEventResult.handled;
                              } else if (event.logicalKey == LogicalKeyboardKey.arrowRight) {
                                if (m_scrollH.hasClients) {
                                  final double target = (m_scrollH.offset + 140.0).clamp(0.0, m_scrollH.position.maxScrollExtent);
                                  m_scrollH.animateTo(target, duration: const Duration(milliseconds: 100), curve: Curves.easeOut);
                                }
                                return KeyEventResult.handled;
                              } else if (event.logicalKey == LogicalKeyboardKey.arrowLeft) {
                                if (m_scrollH.hasClients) {
                                  final double target = (m_scrollH.offset - 140.0).clamp(0.0, m_scrollH.position.maxScrollExtent);
                                  m_scrollH.animateTo(target, duration: const Duration(milliseconds: 100), curve: Curves.easeOut);
                                }
                                return KeyEventResult.handled;
                              }
                            }
                            return KeyEventResult.ignored;
                          },
                          child: _buildRelationDataGrid(theme, craftsmanColors),
                        ),
                      ),
                    ],
                  ),
          ),
        ),
      ],
    );
  }

  /// Read-Only Stitched Relation DataGrid Renderer
  Widget _buildRelationDataGrid(ThemeData theme, CraftsmanColors craftsmanColors) {
    final List<RlFieldProjectionItem> selectedFields = m_listProjections.where((i) => i.isSelected).toList();
    final Color amberColor = craftsmanColors.m_colorWarmAmber ?? Colors.amber.shade700;

    return LayoutBuilder(
      builder: (BuildContext context, BoxConstraints constraints) {
        final double calculatedContentWidth = selectedFields.length * 140.0 + 60.0;
        final double finalWidth = math.max(calculatedContentWidth, constraints.maxWidth);

        return ScrollConfiguration(
          behavior: ScrollConfiguration.of(context).copyWith(
            dragDevices: <PointerDeviceKind>{
              PointerDeviceKind.touch,
              PointerDeviceKind.mouse,
              PointerDeviceKind.trackpad,
              PointerDeviceKind.stylus,
            },
          ),
          child: Scrollbar(
            controller: m_scrollH,
            thumbVisibility: true,
            trackVisibility: true,
            thickness: 10.0,
            child: SingleChildScrollView(
              controller: m_scrollH,
              scrollDirection: Axis.horizontal,
              child: SizedBox(
                width: finalWidth,
                child: Column(
                  children: <Widget>[
                    // Header Row
                    Container(
                      height: 36.0,
                      color: theme.cardColor,
                      child: Row(
                        children: <Widget>[
                          Container(
                            width: 50.0,
                            alignment: Alignment.center,
                            child: Text('#', style: context.monoBoldStyle.copyWith(color: amberColor)),
                          ),
                          ...selectedFields.map(
                            (f) => Container(
                              width: 140.0,
                              padding: const EdgeInsets.symmetric(horizontal: 8.0),
                              alignment: Alignment.centerLeft,
                              decoration: BoxDecoration(border: Border(right: BorderSide(color: theme.dividerColor, width: 0.5))),
                              child: Text(f.aliasName, style: context.monoBoldStyle.copyWith(color: amberColor)),
                            ),
                          ),
                        ],
                      ),
                    ),
                    const Divider(height: 1.0, thickness: 1.0),

                    // Data Rows
                    Expanded(
                      child: Scrollbar(
                        controller: m_scrollV,
                        thumbVisibility: true,
                        trackVisibility: true,
                        thickness: 10.0,
                        child: ListView.builder(
                          controller: m_scrollV,
                          itemExtent: 32.0,
                          itemCount: m_listRelationRecords.length,
                          itemBuilder: (context, index) {
                            final EzRecordReader reader = m_listRelationRecords[index];
                            final bool bIsSelected = (index == m_iSelectedRelationRowIndex);
                            int currentOffset = 0;

                            final Color rowBgColor = bIsSelected
                                ? amberColor.withValues(alpha: 0.22)
                                : (index.isEven ? theme.cardColor : theme.scaffoldBackgroundColor);

                            return InkWell(
                              onTap: () {
                                setState(() {
                                  m_iSelectedRelationRowIndex = index;
                                });
                                if (m_gridFocusNode.canRequestFocus) {
                                  m_gridFocusNode.requestFocus();
                                }
                              },
                              child: Container(
                                height: 32.0,
                                decoration: BoxDecoration(
                                  color: rowBgColor,
                                  border: bIsSelected
                                      ? Border.all(color: amberColor, width: 1.0)
                                      : Border(bottom: BorderSide(color: theme.dividerColor.withValues(alpha: 0.2))),
                                ),
                                child: Row(
                                  children: <Widget>[
                                    Container(
                                      width: 50.0,
                                      alignment: Alignment.center,
                                      child: Text(
                                        '${index + 1}',
                                        style: context.monoCaptionStyle.copyWith(
                                          fontWeight: bIsSelected ? FontWeight.bold : FontWeight.normal,
                                          color: bIsSelected ? amberColor : null,
                                        ),
                                      ),
                                    ),
                                    ...selectedFields.map((field) {
                                      final String val = reader.stringAt(currentOffset, field.fieldLen);
                                      currentOffset += field.fieldLen;

                                      return Container(
                                        width: 140.0,
                                        padding: const EdgeInsets.symmetric(horizontal: 8.0),
                                        alignment: Alignment.centerLeft,
                                        decoration: BoxDecoration(
                                            border: Border(right: BorderSide(color: theme.dividerColor.withValues(alpha: 0.2)))),
                                        child: Text(
                                          val,
                                          maxLines: 1,
                                          overflow: TextOverflow.ellipsis,
                                          style: context.monoStyle.copyWith(
                                            fontSize: 11.0,
                                            fontWeight: bIsSelected ? FontWeight.bold : FontWeight.normal,
                                          ),
                                        ),
                                      );
                                    }),
                                  ],
                                ),
                              ),
                            );
                          },
                        ),
                      ),
                    ),
                  ],
                ),
              ),
            ),
          ),
        );
      },
    );
  }
}
