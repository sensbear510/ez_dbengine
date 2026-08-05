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
 * =================================================================================
 */

import 'package:flutter/material.dart';
import '../../services/db_service.dart';
import '../../services/ez_dbengine.dart';
import '../../theme/app_theme.dart';
import '../../toolbox/ez_notification.dart';
import '../../toolbox/language.dart';
import '../main_page.dart';

/// Helper item holding projection field selection state
class ProjectionFieldItem {
  final int ebfIndex; // 0: Master, 1: Child
  final EzField field;
  bool isSelected;

  ProjectionFieldItem({
    required this.ebfIndex,
    required this.field,
    this.isSelected = true,
  });
}

/// Craftsman Visual Relation View Builder Component
class BuildRelationView extends StatefulWidget {
  final List<EbfTabContext> openedTabs;
  final VoidCallback? onClose;

  const BuildRelationView({
    super.key,
    required this.openedTabs,
    this.onClose,
  });

  @override
  State<BuildRelationView> createState() => _BuildRelationViewState();
}

class _BuildRelationViewState extends State<BuildRelationView> {
  final DbService m_dbService = DbService.instance;
  final Language m_language = Language.instance;

  final TextEditingController m_controllerViewName = TextEditingController();

  // Wizard Configuration States
  EbfTabContext? m_selectedMasterTab;
  EbfTabContext? m_selectedChildTab;
  int m_iJoinMode = 0; // 0: EZ_RL_JOIN_LEFT, 1: EZ_RL_JOIN_INNER

  String? m_selectedMasterTag;
  String? m_selectedChildTag;

  // Projection Field States
  final List<ProjectionFieldItem> m_listProjectionItems = <ProjectionFieldItem>[];

  int m_iCreatedViewHandle = 0;
  List<EzRecordReader> m_listPreviewRecords = <EzRecordReader>[];
  List<EzField> m_listActiveProjectedFields = <EzField>[];
  int m_iCalculatedRecordSize = 0;

  final ScrollController m_scrollHeader = ScrollController();
  final ScrollController m_scrollBody = ScrollController();

  @override
  void initState() {
    super.initState();
    if (widget.openedTabs.isNotEmpty) {
      m_selectedMasterTab = widget.openedTabs.first;
      if (widget.openedTabs.length > 1) {
        m_selectedChildTab = widget.openedTabs[1];
      }
    }
    _reloadProjectionFields();
  }

  @override
  void dispose() {
    m_controllerViewName.dispose();
    m_scrollHeader.dispose();
    m_scrollBody.dispose();
    super.dispose();
  }

  /// Reloads available projection fields from both Master and Child tables
  void _reloadProjectionFields() {
    m_listProjectionItems.clear();

    if (m_selectedMasterTab != null) {
      final List<EzField> masterFdt = m_dbService.getFdt(iHandle: m_selectedMasterTab!.iHandle);
      for (final EzField f in masterFdt) {
        m_listProjectionItems.add(ProjectionFieldItem(ebfIndex: 0, field: f, isSelected: true));
      }
    }

    if (m_selectedChildTab != null) {
      final List<EzField> childFdt = m_dbService.getFdt(iHandle: m_selectedChildTab!.iHandle);
      for (final EzField f in childFdt) {
        m_listProjectionItems.add(ProjectionFieldItem(ebfIndex: 1, field: f, isSelected: true));
      }
    }
  }

  /// Constructs declarative RlViewDesc descriptor from active wizard selections
  RlViewDesc? _constructViewDescriptor() {
    if (m_selectedMasterTab == null || m_selectedChildTab == null || m_selectedMasterTag == null || m_selectedChildTag == null) {
      EzNotification.showTopPanel(
        context,
        title: m_language.getValue('REL_NOTIF_INCOMPLETE_TITLE'),
        message: m_language.getValue('REL_NOTIF_INCOMPLETE_MSG'),
        icon: Icons.warning_amber_rounded,
        accentColor: Colors.orange,
      );
      return null;
    }

    final List<ProjectionFieldItem> selectedItems = m_listProjectionItems.where((item) => item.isSelected).toList();

    if (selectedItems.isEmpty) {
      EzNotification.showTopPanel(
        context,
        title: m_language.getValue('REL_NOTIF_INCOMPLETE_TITLE'),
        message: m_language.getValue('REL_NO_FIELDS_SELECTED'),
        icon: Icons.warning_amber_rounded,
        accentColor: Colors.orange,
      );
      return null;
    }

    /* Resolve view name: use custom name if provided, otherwise auto-generate */
    String strViewName = m_controllerViewName.text.trim();
    if (strViewName.isEmpty) {
      final String strMasterName = m_selectedMasterTab!.strFileName.replaceAll(RegExp(r'\.ebf$', caseSensitive: false), '');
      final String strChildName = m_selectedChildTab!.strFileName.replaceAll(RegExp(r'\.ebf$', caseSensitive: false), '');
      strViewName = '${strMasterName}_${strChildName}_View';
    }

    // Build projection nodes from user checklist
    final List<RlNode> lstNodes = <RlNode>[];
    for (final item in selectedItems) {
      lstNodes.add(RlNode(
        ebfIndex: item.ebfIndex,
        fieldName: item.field.name,
        aliasName: item.field.name,
      ));
    }

    // Anchor initial FK offset from Master schema
    final List<EzField> lstMasterFdt = m_dbService.getFdt(iHandle: m_selectedMasterTab!.iHandle);
    final EzField firstMasterField = lstMasterFdt.isNotEmpty ? lstMasterFdt.first : const EzField('KEY', 'C', 10);

    return RlViewDesc(
      relationName: strViewName,
      joinMode: m_iJoinMode,
      ebfHandles: <int>[
        m_selectedMasterTab!.iHandle,
        m_selectedChildTab!.iHandle,
      ],
      nodes: lstNodes,
      links: <RlLink>[
        RlLink(
          parentEbfIndex: 0,
          childEbfIndex: 1,
          parentFkOffsets: <int>[firstMasterField.offset],
          parentFkLens: <int>[firstMasterField.len],
          childTagName: m_selectedChildTag!,
        ),
      ],
    );
  }

  /// Executes FFI ez_rl_build_view and retrieves stitched payload vector
  void _executeBuildRelationView() {
    final RlViewDesc? desc = _constructViewDescriptor();
    if (desc == null) return;

    final List<ProjectionFieldItem> selectedItems = m_listProjectionItems.where((item) => item.isSelected).toList();

    int iTotalRecordWidth = 0;
    final List<EzField> lstProjectedFields = <EzField>[];
    for (final item in selectedItems) {
      lstProjectedFields.add(item.field);
      iTotalRecordWidth += item.field.len;
    }

    // Call FFI Group G API to audit geometry and spawn relation handle
    final int hRel = m_dbService.rlBuildView(desc);

    if (hRel == 0) {
      EzNotification.showTopPanel(
        context,
        title: m_language.getValue('REL_NOTIF_FAILED_TITLE'),
        message: m_language.getValue('REL_NOTIF_FAILED_MSG'),
        icon: Icons.error_outline_rounded,
        accentColor: Colors.red,
      );
      return;
    }

    // Fetch top 200 stitched record vector
    final List<EzRecordReader> lstReaders = m_dbService.rlGetRecordVector(
      hRel,
      iTotalRecordWidth,
      count: 200,
    );

    setState(() {
      m_iCreatedViewHandle = hRel;
      m_iCalculatedRecordSize = iTotalRecordWidth;
      m_listActiveProjectedFields = lstProjectedFields;
      m_listPreviewRecords = lstReaders;
    });

    EzNotification.showTopPanel(
      context,
      title: m_language.getValue('REL_NOTIF_SUCCESS_TITLE'),
      message: '${m_language.getValue('REL_NOTIF_SUCCESS_MSG')} #$hRel',
      icon: Icons.check_circle_outline_rounded,
      accentColor: Colors.green,
    );
  }

  /// Exports current relation view layout to .ERL file
  void _executeSaveErlFile() {
    final RlViewDesc? desc = _constructViewDescriptor();
    if (desc == null) return;

    final String strErlPath = '${desc.relationName}.erl';
    final int iStatus = m_dbService.rlSaveViewFile(desc, strErlPath);

    if (iStatus == 0) {
      EzNotification.showTopPanel(
        context,
        title: m_language.getValue('REL_NOTIF_SAVE_SUCCESS_TITLE'),
        message: '${m_language.getValue('REL_NOTIF_SAVE_SUCCESS_MSG')} $strErlPath',
        icon: Icons.save_rounded,
        accentColor: Colors.green,
      );
    } else {
      EzNotification.showTopPanel(
        context,
        title: m_language.getValue('REL_NOTIF_FAILED_TITLE'),
        message: 'Error code: $iStatus',
        icon: Icons.error_outline_rounded,
        accentColor: Colors.red,
      );
    }
  }

  @override
  Widget build(BuildContext context) {
    final ThemeData theme = Theme.of(context);
    final CraftsmanColors craftsmanColors = context.craftsmanColors;

    final List<String> listMasterTags = m_selectedMasterTab?.listEdxKeys ?? <String>[];
    final List<String> listChildTags = m_selectedChildTab?.listEdxKeys ?? <String>[];

    return Row(
      children: <Widget>[
        // 👈 Left Panel: 340px Relation Wizard Configuration
        Container(
          width: 340.0,
          color: theme.cardColor,
          padding: const EdgeInsets.all(12.0),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: <Widget>[
              Row(
                mainAxisAlignment: MainAxisAlignment.spaceBetween,
                children: <Widget>[
                  Text(m_language.getValue('REL_TITLE'), style: context.uiBoldStyle.copyWith(fontSize: 13.0)),
                  if (widget.onClose != null)
                    IconButton(
                      icon: const Icon(Icons.arrow_right_rounded, size: 16.0),
                      onPressed: widget.onClose,
                      tooltip: 'Close Studio',
                    ),
                ],
              ),
              const SizedBox(height: 6.0),
              TextField(
                controller: m_controllerViewName,
                style: context.uiStyle,
                decoration: InputDecoration(
                  labelText: m_language.getValue('REL_VIEW_NAME'),
                  hintText: 'CustomerOrdersView',
                  isDense: true,
                  border: const OutlineInputBorder(),
                ),
              ),
              const Divider(height: 16.0),

              // Stage 1: Table & Join Mode Selection
              Text(m_language.getValue('REL_STEP1_TITLE'), style: context.uiBoldStyle.copyWith(fontSize: 11.0)),
              const SizedBox(height: 6.0),
              _buildTableDropdown(m_language.getValue('REL_MASTER_TABLE'), m_selectedMasterTab, (EbfTabContext? tab) {
                setState(() {
                  m_selectedMasterTab = tab;
                  m_selectedMasterTag = null;
                  _reloadProjectionFields();
                });
              }),
              const SizedBox(height: 6.0),
              _buildTableDropdown(m_language.getValue('REL_CHILD_TABLE'), m_selectedChildTab, (EbfTabContext? tab) {
                setState(() {
                  m_selectedChildTab = tab;
                  m_selectedChildTag = null;
                  _reloadProjectionFields();
                });
              }),
              const SizedBox(height: 4.0),

              RadioGroup<int>(
                groupValue: m_iJoinMode,
                onChanged: (int? v) {
                  if (v != null) {
                    setState(() => m_iJoinMode = v);
                  }
                },
                child: Row(
                  children: <Widget>[
                    Row(
                      children: <Widget>[
                        const Radio<int>(value: 0),
                        Text(m_language.getValue('REL_JOIN_LEFT'), style: context.uiStyle.copyWith(fontSize: 10.0)),
                      ],
                    ),
                    const SizedBox(width: 8.0),
                    Row(
                      children: <Widget>[
                        const Radio<int>(value: 1),
                        Text(m_language.getValue('REL_JOIN_INNER'), style: context.uiStyle.copyWith(fontSize: 10.0)),
                      ],
                    ),
                  ],
                ),
              ),
              const Divider(height: 16.0),

              // Stage 2: Master EDX Tag & Child EDX Tag Alignment
              Text(m_language.getValue('REL_STEP2_TITLE'), style: context.uiBoldStyle.copyWith(fontSize: 11.0)),
              const SizedBox(height: 6.0),
              Row(
                children: <Widget>[
                  Expanded(
                    child: DropdownButtonFormField<String>(
                      isExpanded: true,
                      initialValue: m_selectedMasterTag,
                      decoration: InputDecoration(
                        labelText: m_language.getValue('REL_MASTER_TAG'),
                        isDense: true,
                        border: const OutlineInputBorder(),
                      ),
                      items: listMasterTags.isNotEmpty
                          ? listMasterTags.map((String tag) {
                              return DropdownMenuItem<String>(
                                value: tag,
                                child: Text(tag, style: context.uiStyle.copyWith(fontSize: 10.0)),
                              );
                            }).toList()
                          : <DropdownMenuItem<String>>[
                              DropdownMenuItem<String>(
                                value: null,
                                child: Text(m_language.getValue('REL_NO_TAGS'),
                                    style: context.uiStyle.copyWith(fontSize: 10.0, color: theme.disabledColor)),
                              ),
                            ],
                      onChanged: (String? tag) => setState(() => m_selectedMasterTag = tag),
                    ),
                  ),
                  const SizedBox(width: 6.0),
                  Expanded(
                    child: DropdownButtonFormField<String>(
                      isExpanded: true,
                      initialValue: m_selectedChildTag,
                      decoration: InputDecoration(
                        labelText: m_language.getValue('REL_CHILD_TAG'),
                        isDense: true,
                        border: const OutlineInputBorder(),
                      ),
                      items: listChildTags.isNotEmpty
                          ? listChildTags.map((String tag) {
                              return DropdownMenuItem<String>(
                                value: tag,
                                child: Text(tag, style: context.uiStyle.copyWith(fontSize: 10.0)),
                              );
                            }).toList()
                          : <DropdownMenuItem<String>>[
                              DropdownMenuItem<String>(
                                value: null,
                                child: Text(m_language.getValue('REL_NO_TAGS'),
                                    style: context.uiStyle.copyWith(fontSize: 10.0, color: theme.disabledColor)),
                              ),
                            ],
                      onChanged: (String? tag) => setState(() => m_selectedChildTag = tag),
                    ),
                  ),
                ],
              ),
              const Divider(height: 16.0),

              // Stage 3: Field Projection Selection Checklist
              Row(
                mainAxisAlignment: MainAxisAlignment.spaceBetween,
                children: <Widget>[
                  Text(m_language.getValue('REL_STEP3_TITLE'), style: context.uiBoldStyle.copyWith(fontSize: 11.0)),
                  Row(
                    children: <Widget>[
                      InkWell(
                        onTap: () {
                          setState(() {
                            for (var item in m_listProjectionItems) {
                              item.isSelected = true;
                            }
                          });
                        },
                        child: Text(m_language.getValue('REL_SELECT_ALL'),
                            style: context.uiStyle.copyWith(fontSize: 10.0, color: theme.colorScheme.primary)),
                      ),
                      const SizedBox(width: 8.0),
                      InkWell(
                        onTap: () {
                          setState(() {
                            for (var item in m_listProjectionItems) {
                              item.isSelected = false;
                            }
                          });
                        },
                        child: Text(m_language.getValue('REL_CLEAR_ALL'),
                            style: context.uiStyle.copyWith(fontSize: 10.0, color: theme.disabledColor)),
                      ),
                    ],
                  ),
                ],
              ),
              const SizedBox(height: 4.0),
              Expanded(
                child: Container(
                  decoration: BoxDecoration(
                    color: theme.scaffoldBackgroundColor,
                    borderRadius: BorderRadius.circular(4.0),
                    border: Border.all(color: craftsmanColors.m_colorBorder ?? theme.dividerColor),
                  ),
                  child: ListView.builder(
                    itemCount: m_listProjectionItems.length,
                    itemBuilder: (context, index) {
                      final item = m_listProjectionItems[index];
                      final String tableName = item.ebfIndex == 0
                          ? (m_selectedMasterTab?.strFileName ?? 'Master')
                          : (m_selectedChildTab?.strFileName ?? 'Child');

                      return CheckboxListTile(
                        dense: true,
                        visualDensity: VisualDensity.compact,
                        title: Text(
                          '${item.field.name} (${item.field.type}, ${item.field.len}B)',
                          style: context.monoStyle.copyWith(fontSize: 11.0),
                        ),
                        subtitle: Text(
                          '[$tableName]',
                          style: context.uiStyle.copyWith(
                            fontSize: 9.0,
                            color: item.ebfIndex == 0 ? theme.colorScheme.primary : Colors.amber.shade800,
                          ),
                        ),
                        value: item.isSelected,
                        onChanged: (bool? val) {
                          setState(() => item.isSelected = val ?? false);
                        },
                      );
                    },
                  ),
                ),
              ),

              const SizedBox(height: 8.0),

              // Stage 4: Dual Action Buttons (Build View & Save .ERL)
              Row(
                children: <Widget>[
                  Expanded(
                    child: SizedBox(
                      height: 38.0,
                      child: ElevatedButton.icon(
                        style: ElevatedButton.styleFrom(
                          backgroundColor: craftsmanColors.m_colorWarmAmber ?? theme.colorScheme.primary,
                          foregroundColor: Colors.white,
                        ),
                        onPressed: _executeBuildRelationView,
                        icon: const Icon(Icons.flash_on_rounded, size: 16.0),
                        label: Text(m_language.getValue('REL_BTN_BUILD'),
                            style: context.uiBoldStyle.copyWith(color: Colors.white, fontSize: 11.0)),
                      ),
                    ),
                  ),
                  const SizedBox(width: 8.0),
                  Expanded(
                    child: SizedBox(
                      height: 38.0,
                      child: OutlinedButton.icon(
                        style: OutlinedButton.styleFrom(
                          side: BorderSide(color: craftsmanColors.m_colorWarmAmber ?? theme.colorScheme.primary),
                        ),
                        onPressed: _executeSaveErlFile,
                        icon: Icon(Icons.save_rounded,
                            size: 16.0, color: craftsmanColors.m_colorWarmAmber ?? theme.colorScheme.primary),
                        label: Text(m_language.getValue('REL_BTN_SAVE'),
                            style: context.uiBoldStyle
                                .copyWith(color: craftsmanColors.m_colorWarmAmber ?? theme.colorScheme.primary, fontSize: 11.0)),
                      ),
                    ),
                  ),
                ],
              ),
            ],
          ),
        ),

        VerticalDivider(width: 1.0, color: craftsmanColors.m_colorBorder ?? theme.dividerColor),

        // 👉 Right Panel: Live Structured DataGrid Preview
        Expanded(
          child: Container(
            color: theme.scaffoldBackgroundColor,
            child: m_listPreviewRecords.isEmpty
                ? Center(
                    child: Column(
                      mainAxisAlignment: MainAxisAlignment.center,
                      children: <Widget>[
                        Icon(Icons.hub_outlined, size: 64.0, color: theme.dividerColor),
                        const SizedBox(height: 12.0),
                        Text(
                          m_language.getValue('REL_PREVIEW_HINT'),
                          style: context.uiStyle.copyWith(color: theme.disabledColor),
                        ),
                      ],
                    ),
                  )
                : Column(
                    children: <Widget>[
                      // Top Status Banner
                      Container(
                        height: 36.0,
                        padding: const EdgeInsets.symmetric(horizontal: 12.0),
                        color: theme.cardColor,
                        alignment: Alignment.centerLeft,
                        child: Text(
                          '${m_language.getValue('REL_PREVIEW_TITLE')} (Handle: #$m_iCreatedViewHandle, Size: ${m_iCalculatedRecordSize}B, Count: ${m_listPreviewRecords.length})',
                          style: context.monoBoldStyle.copyWith(color: theme.colorScheme.primary),
                        ),
                      ),
                      Divider(height: 1.0, color: craftsmanColors.m_colorBorder ?? theme.dividerColor),

                      // Structured DataGrid Header Row
                      Container(
                        height: 32.0,
                        color: theme.cardColor,
                        child: Row(
                          children: <Widget>[
                            Container(
                              width: 48.0,
                              alignment: Alignment.center,
                              decoration: BoxDecoration(border: Border(right: BorderSide(color: theme.dividerColor, width: 0.5))),
                              child: Text('#', style: context.monoBoldStyle.copyWith(color: theme.colorScheme.primary)),
                            ),
                            Expanded(
                              child: NotificationListener<ScrollNotification>(
                                onNotification: (ScrollNotification n) {
                                  if (n is ScrollUpdateNotification) {
                                    m_scrollHeader.jumpTo(m_scrollBody.offset);
                                  }
                                  return true;
                                },
                                child: SingleChildScrollView(
                                  controller: m_scrollHeader,
                                  scrollDirection: Axis.horizontal,
                                  physics: const NeverScrollableScrollPhysics(),
                                  child: Row(
                                    children: m_listActiveProjectedFields.map((field) {
                                      return Container(
                                        width: 140.0,
                                        padding: const EdgeInsets.symmetric(horizontal: 8.0),
                                        alignment: Alignment.centerLeft,
                                        decoration: BoxDecoration(
                                          border: Border(right: BorderSide(color: theme.dividerColor, width: 0.5)),
                                        ),
                                        child: Text(field.name,
                                            style: context.monoBoldStyle.copyWith(color: theme.colorScheme.primary)),
                                      );
                                    }).toList(),
                                  ),
                                ),
                              ),
                            ),
                          ],
                        ),
                      ),
                      Divider(height: 1.0, color: craftsmanColors.m_colorBorder ?? theme.dividerColor),

                      // Structured DataGrid Rows
                      Expanded(
                        child: ListView.builder(
                          itemCount: m_listPreviewRecords.length,
                          itemBuilder: (BuildContext context, int iIndex) {
                            final EzRecordReader reader = m_listPreviewRecords[iIndex];

                            return Container(
                              height: 32.0,
                              decoration: BoxDecoration(
                                border: Border(bottom: BorderSide(color: theme.dividerColor.withValues(alpha: 0.3))),
                              ),
                              child: Row(
                                children: <Widget>[
                                  Container(
                                    width: 48.0,
                                    alignment: Alignment.center,
                                    decoration: BoxDecoration(
                                        border: Border(
                                            right: BorderSide(color: theme.dividerColor.withValues(alpha: 0.5), width: 0.5))),
                                    child: Text('${iIndex + 1}',
                                        style:
                                            context.monoStyle.copyWith(color: theme.colorScheme.onSurface.withValues(alpha: 0.6))),
                                  ),
                                  Expanded(
                                    child: SingleChildScrollView(
                                      controller: iIndex == 0 ? m_scrollBody : null,
                                      scrollDirection: Axis.horizontal,
                                      child: Row(
                                        children: () {
                                          final List<Widget> cells = <Widget>[];
                                          int currentByteOffset = 0;

                                          for (final field in m_listActiveProjectedFields) {
                                            final String cellVal = reader.stringAt(currentByteOffset, field.len);
                                            currentByteOffset += field.len;

                                            cells.add(
                                              Container(
                                                width: 140.0,
                                                padding: const EdgeInsets.symmetric(horizontal: 8.0),
                                                alignment: Alignment.centerLeft,
                                                decoration: BoxDecoration(
                                                  border:
                                                      Border(right: BorderSide(color: theme.dividerColor.withValues(alpha: 0.3))),
                                                ),
                                                child: Text(
                                                  cellVal,
                                                  style: context.monoStyle,
                                                  maxLines: 1,
                                                  overflow: TextOverflow.ellipsis,
                                                ),
                                              ),
                                            );
                                          }
                                          return cells;
                                        }(),
                                      ),
                                    ),
                                  ),
                                ],
                              ),
                            );
                          },
                        ),
                      ),
                    ],
                  ),
          ),
        ),
      ],
    );
  }

  Widget _buildTableDropdown(String strLabel, EbfTabContext? selectedTab, ValueChanged<EbfTabContext?> onChanged) {
    return DropdownButtonFormField<EbfTabContext>(
      initialValue: selectedTab,
      decoration: InputDecoration(labelText: strLabel, isDense: true, border: const OutlineInputBorder()),
      items: widget.openedTabs.map((EbfTabContext tab) {
        return DropdownMenuItem<EbfTabContext>(
          value: tab,
          child: Text(tab.strFileName, style: context.uiStyle.copyWith(fontSize: 11.0)),
        );
      }).toList(),
      onChanged: onChanged,
    );
  }
}
