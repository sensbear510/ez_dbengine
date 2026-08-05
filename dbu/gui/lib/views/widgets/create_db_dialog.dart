// ignore_for_file: non_constant_identifier_names

/*
 * Copyrights (c) 2026 ezLink.io All rights reserved.
 * This source code may not be redistributed without the copyright owner's
 * written consent.
 *
 * @ Author : CHI-HSIUNG YANG
 * @ File   : create_db_dialog.dart
 */

import 'dart:ffi';
import 'package:ffi/ffi.dart';
import 'package:flutter/material.dart';

import '../../../services/ez_dbengine.dart';
import '../../services/db_service.dart';
import '../../theme/app_theme.dart';
import '../../toolbox/ez_output.dart';
import '../../toolbox/language.dart';

/// Temporary editing model for single FDT Field Row
class FieldEditRow {
  final TextEditingController m_controllerName;
  String m_strType;
  final TextEditingController m_controllerLen;
  final TextEditingController m_controllerDec;

  FieldEditRow({
    required String strName,
    required String strType,
    required int iLen,
    int iDec = 0,
  })  : m_controllerName = TextEditingController(text: strName),
        m_strType = strType,
        m_controllerLen = TextEditingController(text: iLen.toString()),
        m_controllerDec = TextEditingController(text: iDec.toString());

  void dispose() {
    m_controllerName.dispose();
    m_controllerLen.dispose();
    m_controllerDec.dispose();
  }

  EzField toEzField() {
    final String strName = m_controllerName.text.trim().toUpperCase();
    final int iLen = int.tryParse(m_controllerLen.text.trim()) ?? 10;
    final int iDec = int.tryParse(m_controllerDec.text.trim()) ?? 0;
    return EzField(strName, m_strType, iLen, iDec);
  }
}

/// Temporary editing model for single EDX Index Tag Row
class IndexEditRow {
  final TextEditingController m_controllerTagName;
  final TextEditingController m_controllerFieldsStr;
  bool m_bIsUnique;

  IndexEditRow({
    required String strTagName,
    required String strFieldsStr,
    bool bIsUnique = false,
  })  : m_controllerTagName = TextEditingController(text: strTagName),
        m_controllerFieldsStr = TextEditingController(text: strFieldsStr),
        m_bIsUnique = bIsUnique;

  void dispose() {
    m_controllerTagName.dispose();
    m_controllerFieldsStr.dispose();
  }
}

/// Modal Dialog for Creating Database (.ebf) and EDX Indexes (.edx)
class CreateDbDialog extends StatefulWidget {
  const CreateDbDialog({super.key});

  static Future<bool?> show(BuildContext context) {
    return showDialog<bool>(
      context: context,
      barrierDismissible: false,
      builder: (BuildContext context) => const CreateDbDialog(),
    );
  }

  @override
  State<CreateDbDialog> createState() => _CreateDbDialogState();
}

class _CreateDbDialogState extends State<CreateDbDialog> with SingleTickerProviderStateMixin {
  final DbService m_dbService = DbService.instance;
  final Language m_language = Language.instance;

  late TabController m_tabController;
  final TextEditingController m_controllerDbPath = TextEditingController(text: 'new_dataset.ebf');

  final List<FieldEditRow> m_lstFieldRows = <FieldEditRow>[];
  final List<IndexEditRow> m_lstIndexRows = <IndexEditRow>[];

  // Supported FDT Field Types
  final List<Map<String, String>> m_lstTypes = const <Map<String, String>>[
    <String, String>{'code': 'C', 'label': 'C - String'},
    <String, String>{'code': 'N', 'label': 'N - Numeric'},
    <String, String>{'code': 'D', 'label': 'D - Date'},
    <String, String>{'code': 'L', 'label': 'L - Logical'},
    <String, String>{'code': 'T', 'label': 'T - Time'},
    <String, String>{'code': 'B', 'label': 'B - Binary/Blob'},
  ];

  @override
  void initState() {
    super.initState();
    m_tabController = TabController(length: 2, vsync: this);

    // Preset Default Fields
    _addFieldRow('CUST_ID', 'C', 10, 0);
    _addFieldRow('CUST_NAME', 'C', 30, 0);
    _addFieldRow('BALANCE', 'N', 12, 2);

    // Preset Default EDX Index Tag
    _addIndexRow('TAG_CUST_ID', 'CUST_ID', true);
  }

  @override
  void dispose() {
    m_tabController.dispose();
    m_controllerDbPath.dispose();
    for (final FieldEditRow row in m_lstFieldRows) {
      row.dispose();
    }
    for (final IndexEditRow row in m_lstIndexRows) {
      row.dispose();
    }
    super.dispose();
  }

  void _addFieldRow([String strName = '', String strType = 'C', int iLen = 10, int iDec = 0]) {
    setState(() {
      m_lstFieldRows.add(
        FieldEditRow(
          strName: strName.isEmpty ? 'FIELD_${m_lstFieldRows.length + 1}' : strName,
          strType: strType,
          iLen: iLen,
          iDec: iDec,
        ),
      );
    });
  }

  void _removeFieldRow(int iIndex) {
    if (m_lstFieldRows.length <= 1) {
      ezOutput('[警告] At least one field is required for Schema creation.');
      return;
    }
    setState(() {
      final FieldEditRow removed = m_lstFieldRows.removeAt(iIndex);
      removed.dispose();
    });
  }

  void _addIndexRow([String strTagName = '', String strFieldsStr = '', bool bIsUnique = false]) {
    if (m_lstIndexRows.length >= 8) {
      ezOutput('[警告] Maximum 8 EDX index slots reached.');
      return;
    }
    setState(() {
      m_lstIndexRows.add(
        IndexEditRow(
          strTagName: strTagName.isEmpty ? 'TAG_${m_lstIndexRows.length + 1}' : strTagName,
          strFieldsStr: strFieldsStr.isEmpty ? 'CUST_ID' : strFieldsStr,
          bIsUnique: bIsUnique,
        ),
      );
    });
  }

  void _removeIndexRow(int iIndex) {
    setState(() {
      final IndexEditRow removed = m_lstIndexRows.removeAt(iIndex);
      removed.dispose();
    });
  }

  int _calculateTotalRecordSize() {
    int iTotal = 0;
    for (final FieldEditRow row in m_lstFieldRows) {
      iTotal += int.tryParse(row.m_controllerLen.text.trim()) ?? 0;
    }
    return iTotal;
  }

  /// Execute Database Creation (.ebf) + EDX Index Tag Generation (.edx)
  Future<void> _submitCreateDatabase() async {
    final String strPath = m_controllerDbPath.text.trim();
    if (strPath.isEmpty) {
      ezOutput('[錯誤] Database file path cannot be empty.');
      return;
    }

    final List<EzField> lstEzFields = m_lstFieldRows.map((FieldEditRow r) => r.toEzField()).toList();

    // 1. Create Base Database File (.ebf)
    ezOutput('[訊息] Spawning base database [$strPath]...');
    final int iCreateStatus = m_dbService.m_ezDb.create(strPath, lstEzFields);
    if (iCreateStatus != 0) {
      ezOutput('[錯誤] Database creation failed with code: $iCreateStatus');
      return;
    }

    // 2. Open Database to Obtain WorkArea Handle for EDX Building
    using((Arena arena) {
      final Pointer<EzMigrateReport> pReport = arena<EzMigrateReport>();
      final int iHandle = m_dbService.m_ezDb.use(strPath, pReport);

      if (iHandle == 0) {
        ezOutput('[錯誤] Failed to mount WorkArea for index creation.');
        return;
      }

      // 3. Create EDX Index Tags
      for (final IndexEditRow indexRow in m_lstIndexRows) {
        final String strTagName = indexRow.m_controllerTagName.text.trim().toUpperCase();
        final String strFieldsStr = indexRow.m_controllerFieldsStr.text.trim().toUpperCase();
        final bool bIsUnique = indexRow.m_bIsUnique;

        if (strTagName.isNotEmpty && strFieldsStr.isNotEmpty) {
          ezOutput('[訊息] Building EDX Index [$strTagName] on fields: $strFieldsStr (Unique: $bIsUnique)');
          final int iIdxStatus = m_dbService.m_ezDb.createIndex(
            iHandle,
            strTagName,
            strFieldsStr,
            isUnique: bIsUnique,
          );

          if (iIdxStatus != 0) {
            ezOutput('[錯誤] Failed to build EDX Index [$strTagName], code: $iIdxStatus');
          }
        }
      }

      // 4. Close Temporary Handle (Let DbService officially manage active WorkArea)
      m_dbService.m_ezDb.close(iHandle);
      ezOutput('[成功] Database [$strPath] and EDX indexes created successfully!');
      if (mounted) Navigator.of(context).pop(true);
    });
  }

  @override
  Widget build(BuildContext context) {
    final ThemeData theme = Theme.of(context);
    final CraftsmanColors craftsmanColors = context.craftsmanColors;

    return Dialog(
      key: const Key('ez_db_create_dialog'),
      backgroundColor: theme.cardColor, // #1E1C1A
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(8.0),
        side: BorderSide(color: theme.colorScheme.primary, width: 1.5),
      ),
      child: Container(
        width: 760.0,
        height: 600.0,
        padding: const EdgeInsets.all(20.0),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: <Widget>[
            // 1. Header Bar
            Row(
              children: <Widget>[
                Icon(Icons.create_new_folder, color: theme.colorScheme.primary, size: 24.0),
                const SizedBox(width: 10.0),
                Text(
                  'CREATE NEW DATABASE & INDEX SCHEMA',
                  style: TextStyle(
                    color: theme.colorScheme.primary,
                    fontSize: 16.0,
                    fontWeight: FontWeight.bold,
                  ),
                ),
                const Spacer(),
                IconButton(
                  icon: const Icon(Icons.close, size: 20.0),
                  onPressed: () => Navigator.of(context).pop(false),
                ),
              ],
            ),
            const SizedBox(height: 12.0),

            // 2. Database File Path Input
            Row(
              children: <Widget>[
                const Text(
                  'Database File:',
                  style: TextStyle(color: Colors.white, fontSize: 13.0, fontWeight: FontWeight.bold),
                ),
                const SizedBox(width: 12.0),
                Expanded(
                  child: TextField(
                    controller: m_controllerDbPath,
                    style: const TextStyle(color: Colors.white, fontSize: 12.0),
                    decoration: InputDecoration(
                      hintText: 'e.g. customers.ebf',
                      contentPadding: const EdgeInsets.symmetric(horizontal: 10.0, vertical: 8.0),
                      filled: true,
                      fillColor: const Color(0xFF25221F),
                      border: OutlineInputBorder(
                        borderRadius: BorderRadius.circular(4.0),
                        borderSide: BorderSide.none,
                      ),
                    ),
                  ),
                ),
              ],
            ),
            const SizedBox(height: 12.0),

            // 3. Tab Bar (FDT Schema ↔ EDX Indexes)
            TabBar(
              controller: m_tabController,
              indicatorColor: theme.colorScheme.primary,
              labelColor: theme.colorScheme.primary,
              unselectedLabelColor: Colors.grey,
              tabs: const <Tab>[
                Tab(icon: Icon(Icons.table_chart, size: 16.0), text: '1. FDT Schema Fields'),
                Tab(icon: Icon(Icons.style, size: 16.0), text: '2. EDX Index Tags'),
              ],
            ),
            const SizedBox(height: 12.0),

            // 4. Tab Views Content
            Expanded(
              child: TabBarView(
                controller: m_tabController,
                children: <Widget>[
                  // Tab 1: FDT Schema Builder
                  _buildFdtSchemaTab(theme, craftsmanColors),

                  // Tab 2: EDX Index Builder
                  _buildEdxIndexTab(theme, craftsmanColors),
                ],
              ),
            ),
            const Divider(height: 20.0),

            // 5. Action Footer Buttons
            Row(
              mainAxisAlignment: MainAxisAlignment.end,
              children: <Widget>[
                OutlinedButton(
                  onPressed: () => Navigator.of(context).pop(false),
                  child: const Text('Cancel', style: TextStyle(color: Colors.grey)),
                ),
                const SizedBox(width: 12.0),
                ElevatedButton.icon(
                  style: ElevatedButton.styleFrom(
                    backgroundColor: theme.colorScheme.primary,
                    foregroundColor: Colors.black,
                    padding: const EdgeInsets.symmetric(horizontal: 20.0, vertical: 12.0),
                  ),
                  onPressed: _submitCreateDatabase,
                  icon: const Icon(Icons.check, size: 16.0),
                  label: const Text('GENERATE EBF & EDX', style: TextStyle(fontWeight: FontWeight.bold)),
                ),
              ],
            ),
          ],
        ),
      ),
    );
  }

  // =========================================================================
  // 📋 Tab 1: FDT Schema Builder
  // =========================================================================

  Widget _buildFdtSchemaTab(ThemeData theme, CraftsmanColors craftsmanColors) {
    return Column(
      children: <Widget>[
        Row(
          children: <Widget>[
            Text(
              'Fields Count: ${m_lstFieldRows.length}',
              style: TextStyle(color: craftsmanColors.m_colorWarmAmber, fontSize: 12.0, fontWeight: FontWeight.bold),
            ),
            const Spacer(),
            Text(
              'Stride: ${_calculateTotalRecordSize()} Bytes',
              style: TextStyle(color: theme.colorScheme.onSurface.withValues(alpha: 0.6), fontSize: 11.0),
            ),
            const SizedBox(width: 10.0),
            ElevatedButton.icon(
              style: ElevatedButton.styleFrom(
                backgroundColor: craftsmanColors.m_colorCraftsmanBrown,
                foregroundColor: Colors.white,
                padding: const EdgeInsets.symmetric(horizontal: 10.0, vertical: 6.0),
              ),
              onPressed: () => _addFieldRow(),
              icon: const Icon(Icons.add, size: 14.0),
              label: const Text('Add Field', style: TextStyle(fontSize: 11.0)),
            ),
          ],
        ),
        const SizedBox(height: 8.0),
        Container(
          height: 28.0,
          color: const Color(0xFF25221F),
          padding: const EdgeInsets.symmetric(horizontal: 8.0),
          child: const Row(
            children: <Widget>[
              Expanded(flex: 3, child: Text('Field Name', style: TextStyle(color: Colors.grey, fontSize: 11.0))),
              Expanded(flex: 3, child: Text('Type', style: TextStyle(color: Colors.grey, fontSize: 11.0))),
              Expanded(flex: 2, child: Text('Length', style: TextStyle(color: Colors.grey, fontSize: 11.0))),
              Expanded(flex: 2, child: Text('Decimals', style: TextStyle(color: Colors.grey, fontSize: 11.0))),
              SizedBox(width: 40.0, child: Text('Action', style: TextStyle(color: Colors.grey, fontSize: 11.0))),
            ],
          ),
        ),
        Expanded(
          child: ListView.builder(
            itemCount: m_lstFieldRows.length,
            itemBuilder: (BuildContext context, int iIndex) {
              final FieldEditRow row = m_lstFieldRows[iIndex];
              return Container(
                height: 40.0,
                padding: const EdgeInsets.symmetric(horizontal: 8.0, vertical: 4.0),
                decoration: BoxDecoration(
                  border: Border(bottom: BorderSide(color: theme.dividerColor, width: 0.5)),
                ),
                child: Row(
                  children: <Widget>[
                    Expanded(
                      flex: 3,
                      child: TextField(
                        controller: row.m_controllerName,
                        style: const TextStyle(color: Colors.white, fontSize: 12.0),
                        decoration:
                            const InputDecoration(isDense: true, contentPadding: EdgeInsets.all(6.0), border: OutlineInputBorder()),
                      ),
                    ),
                    const SizedBox(width: 6.0),
                    Expanded(
                      flex: 3,
                      child: DropdownButtonFormField<String>(
                        initialValue : row.m_strType,
                        dropdownColor: const Color(0xFF25221F),
                        style: const TextStyle(color: Colors.white, fontSize: 11.0),
                        decoration: const InputDecoration(
                            isDense: true,
                            contentPadding: EdgeInsets.symmetric(horizontal: 6.0, vertical: 2.0),
                            border: OutlineInputBorder()),
                        items: m_lstTypes.map((Map<String, String> item) {
                          return DropdownMenuItem<String>(value: item['code'], child: Text(item['label']!));
                        }).toList(),
                        onChanged: (String? strNewVal) {
                          if (strNewVal != null) setState(() => row.m_strType = strNewVal);
                        },
                      ),
                    ),
                    const SizedBox(width: 6.0),
                    Expanded(
                      flex: 2,
                      child: TextField(
                        controller: row.m_controllerLen,
                        keyboardType: TextInputType.number,
                        style: const TextStyle(color: Colors.white, fontSize: 12.0),
                        onChanged: (_) => setState(() {}),
                        decoration:
                            const InputDecoration(isDense: true, contentPadding: EdgeInsets.all(6.0), border: OutlineInputBorder()),
                      ),
                    ),
                    const SizedBox(width: 6.0),
                    Expanded(
                      flex: 2,
                      child: TextField(
                        controller: row.m_controllerDec,
                        keyboardType: TextInputType.number,
                        enabled: row.m_strType == 'N',
                        style: TextStyle(color: row.m_strType == 'N' ? Colors.white : Colors.grey, fontSize: 12.0),
                        decoration:
                            const InputDecoration(isDense: true, contentPadding: EdgeInsets.all(6.0), border: OutlineInputBorder()),
                      ),
                    ),
                    const SizedBox(width: 6.0),
                    SizedBox(
                      width: 40.0,
                      child: IconButton(
                        icon: const Icon(Icons.delete_outline, size: 16.0, color: Colors.redAccent),
                        onPressed: () => _removeFieldRow(iIndex),
                      ),
                    ),
                  ],
                ),
              );
            },
          ),
        ),
      ],
    );
  }

  // =========================================================================
  // 🏷️ Tab 2: EDX Index Builder
  // =========================================================================

  Widget _buildEdxIndexTab(ThemeData theme, CraftsmanColors craftsmanColors) {
    return Column(
      children: <Widget>[
        Row(
          children: <Widget>[
            Text(
              'Index Slots: ${m_lstIndexRows.length} / 8',
              style: TextStyle(color: craftsmanColors.m_colorWarmAmber, fontSize: 12.0, fontWeight: FontWeight.bold),
            ),
            const Spacer(),
            ElevatedButton.icon(
              style: ElevatedButton.styleFrom(
                backgroundColor: craftsmanColors.m_colorCraftsmanBrown,
                foregroundColor: Colors.white,
                padding: const EdgeInsets.symmetric(horizontal: 10.0, vertical: 6.0),
              ),
              onPressed: () => _addIndexRow(),
              icon: const Icon(Icons.add, size: 14.0),
              label: const Text('Add Index Tag', style: TextStyle(fontSize: 11.0)),
            ),
          ],
        ),
        const SizedBox(height: 8.0),
        Container(
          height: 28.0,
          color: const Color(0xFF25221F),
          padding: const EdgeInsets.symmetric(horizontal: 8.0),
          child: const Row(
            children: <Widget>[
              Expanded(flex: 3, child: Text('Tag Name', style: TextStyle(color: Colors.grey, fontSize: 11.0))),
              Expanded(
                  flex: 4,
                  child: Text('Fields Expression (e.g. CUST_ID+STATUS)', style: TextStyle(color: Colors.grey, fontSize: 11.0))),
              Expanded(flex: 2, child: Text('Unique Key', style: TextStyle(color: Colors.grey, fontSize: 11.0))),
              SizedBox(width: 40.0, child: Text('Action', style: TextStyle(color: Colors.grey, fontSize: 11.0))),
            ],
          ),
        ),
        Expanded(
          child: ListView.builder(
            itemCount: m_lstIndexRows.length,
            itemBuilder: (BuildContext context, int iIndex) {
              final IndexEditRow row = m_lstIndexRows[iIndex];
              return Container(
                height: 40.0,
                padding: const EdgeInsets.symmetric(horizontal: 8.0, vertical: 4.0),
                decoration: BoxDecoration(
                  border: Border(bottom: BorderSide(color: theme.dividerColor, width: 0.5)),
                ),
                child: Row(
                  children: <Widget>[
                    // Tag Name Input
                    Expanded(
                      flex: 3,
                      child: TextField(
                        controller: row.m_controllerTagName,
                        style: TextStyle(color: theme.colorScheme.primary, fontSize: 12.0, fontWeight: FontWeight.bold),
                        decoration:
                            const InputDecoration(isDense: true, contentPadding: EdgeInsets.all(6.0), border: OutlineInputBorder()),
                      ),
                    ),
                    const SizedBox(width: 6.0),

                    // Fields Expression Input (Supports combined fields with +)
                    Expanded(
                      flex: 4,
                      child: TextField(
                        controller: row.m_controllerFieldsStr,
                        style: const TextStyle(color: Colors.white, fontSize: 12.0),
                        decoration: const InputDecoration(
                          isDense: true,
                          hintText: 'e.g. CUST_ID or FIELD1+FIELD2',
                          contentPadding: EdgeInsets.all(6.0),
                          border: OutlineInputBorder(),
                        ),
                      ),
                    ),
                    const SizedBox(width: 6.0),

                    // Unique Checkbox Switch
                    Expanded(
                      flex: 2,
                      child: CheckboxListTile(
                        value: row.m_bIsUnique,
                        dense: true,
                        contentPadding: EdgeInsets.zero,
                        title: const Text('Unique', style: TextStyle(color: Colors.white, fontSize: 11.0)),
                        onChanged: (bool? bVal) {
                          if (bVal != null) {
                            setState(() => row.m_bIsUnique = bVal);
                          }
                        },
                      ),
                    ),
                    const SizedBox(width: 6.0),

                    // Delete Index Row
                    SizedBox(
                      width: 40.0,
                      child: IconButton(
                        icon: const Icon(Icons.delete_outline, size: 16.0, color: Colors.redAccent),
                        onPressed: () => _removeIndexRow(iIndex),
                      ),
                    ),
                  ],
                ),
              );
            },
          ),
        ),
      ],
    );
  }
}
