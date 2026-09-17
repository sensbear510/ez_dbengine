/*
 * Copyrights (c) 2026 ezLink.io All rights reserved.
 * @ Author : CHI-HSIUNG YANG
 * @ File   : phone_main_page.dart
 */

import 'dart:ffi';
import 'dart:io';
import 'package:file_picker/file_picker.dart';
import 'package:flutter/material.dart';
import '../../services/db_service.dart';
import '../../services/ez_dbengine.dart';
import '../../theme/app_theme.dart';
import '../desktop/desktop_main_page.dart';

class PhoneMainPage extends StatefulWidget {
  final String? strInitialFilePath;
  const PhoneMainPage({super.key, this.strInitialFilePath});

  @override
  State<PhoneMainPage> createState() => _PhoneMainPageState();
}

class _PhoneMainPageState extends State<PhoneMainPage> {
  final DbService m_dbService = DbService.instance;
  final List<EbfTabContext> m_listTabs = <EbfTabContext>[];
  String? m_strActiveTabId;
  int m_navIndex = 0;
  int m_iCurrentRecNo = 0;
  int m_iTotalRecs = 0;

  EbfTabContext? get m_activeTab {
    if (m_strActiveTabId == null || m_listTabs.isEmpty) return null;
    return m_listTabs.firstWhere((t) => t.strId == m_strActiveTabId, orElse: () => m_listTabs.first);
  }

  @override
  void initState() {
    super.initState();
    if (widget.strInitialFilePath != null && widget.strInitialFilePath!.isNotEmpty) {
      WidgetsBinding.instance.addPostFrameCallback((_) => _openEbf(widget.strInitialFilePath!));
    }
  }

  void _openEbf(String path) {
    final norm = File(path).absolute.path;
    final handle = m_dbService.use(norm, nullptr);
    if (handle == 0) return;

    final tags = m_dbService.getTags(iHandle: handle);
    final newTab = EbfTabContext(
      strId: 'phone_${handle}_${DateTime.now().millisecondsSinceEpoch}',
      strFileName: norm.split(RegExp(r'[/\\]')).last,
      strFilePath: norm,
      iHandle: handle,
      listEdxKeys: tags.map((t) => '${t.name} (${t.expression})').toList(),
    );

    setState(() {
      m_listTabs.add(newTab);
      m_strActiveTabId = newTab.strId;
      m_iTotalRecs = m_dbService.getRecordCount(iHandle: handle);
      m_iCurrentRecNo = m_iTotalRecs > 0 ? 1 : 0;
    });
  }

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final craftsman = context.craftsmanColors;

    return Scaffold(
      backgroundColor: theme.scaffoldBackgroundColor,
      appBar: AppBar(
        title: Text(m_activeTab?.strFileName ?? 'ezDB Mobile', style: const TextStyle(fontSize: 16)),
        backgroundColor: craftsman.m_colorHeaderBg ?? theme.cardColor,
        elevation: 0,
        actions: [
          IconButton(
            icon: const Icon(Icons.folder_open_rounded),
            onPressed: () async {
              final res = await FilePicker.platform.pickFiles(type: FileType.custom, allowedExtensions: ['ebf']);
              if (res != null && res.files.single.path != null) _openEbf(res.files.single.path!);
            },
          ),
        ],
      ),
      body: SafeArea(
        child: IndexedStack(
          index: m_navIndex,
          children: [
            _buildDataView(theme, craftsman),
            _buildIndexSlotView(theme),
            _buildToolboxView(theme),
          ],
        ),
      ),
      floatingActionButton: m_navIndex == 0 && m_iTotalRecs > 0
          ? FloatingActionButton.small(
              onPressed: _showJumpDialog,
              child: const Icon(Icons.redo_rounded),
            )
          : null,
      bottomNavigationBar: NavigationBar(
        selectedIndex: m_navIndex,
        onDestinationSelected: (idx) => setState(() => m_navIndex = idx),
        destinations: const [
          NavigationDestination(icon: Icon(Icons.table_rows_rounded), label: '資料記錄'),
          NavigationDestination(icon: Icon(Icons.vpn_key_rounded), label: 'EDX 索引'),
          NavigationDestination(icon: Icon(Icons.construction_rounded), label: '工具維護'),
        ],
      ),
    );
  }

  Widget _buildDataView(ThemeData theme, CraftsmanColors craftsman) {
    if (m_activeTab == null || m_activeTab!.iHandle == 0) {
      return const Center(child: Text('請點擊右上角開啟 EBF 檔案'));
    }

    final handle = m_activeTab!.iHandle;
    final fdt = m_dbService.getFdt(iHandle: handle);

    return RefreshIndicator(
      onRefresh: () async {
        setState(() {
          m_iTotalRecs = m_dbService.getRecordCount(iHandle: handle);
        });
      },
      child: ListView.separated(
        padding: const EdgeInsets.all(8),
        itemCount: m_iTotalRecs,
        separatorBuilder: (_, __) => const SizedBox(height: 4),
        itemBuilder: (context, idx) {
          final recNo = idx + 1;
          return Card(
            elevation: 0,
            color: theme.cardColor,
            shape: RoundedRectangleBorder(
              borderRadius: BorderRadius.circular(8),
              side: BorderSide(color: craftsman.m_colorBorder ?? theme.dividerColor, width: 0.5),
            ),
            child: ListTile(
              contentPadding: const EdgeInsets.symmetric(horizontal: 12, vertical: 4),
              leading: CircleAvatar(
                radius: 16,
                backgroundColor: theme.primaryColor.withValues(alpha:0.12),
                child: Text('$recNo', style: TextStyle(fontSize: 11, color: theme.primaryColor, fontWeight: FontWeight.bold)),
              ),
              title: Text(
                fdt.isNotEmpty ? '${fdt.first.name}: (Value)' : 'Record #$recNo',
                style: const TextStyle(fontSize: 13, fontWeight: FontWeight.w600),
              ),
              subtitle: Text(
                fdt.length > 1 ? '${fdt[1].name}: ...' : 'Tap to inspect details',
                style: const TextStyle(fontSize: 11, color: Colors.grey),
              ),
              trailing: const Icon(Icons.chevron_right_rounded, size: 18),
              onTap: () => _openRecordDetailSheet(recNo, fdt),
            ),
          );
        },
      ),
    );
  }

  void _openRecordDetailSheet(int recNo, List<EzField> fdt) {
    showModalBottomSheet(
      context: context,
      isScrollControlled: true,
      backgroundColor: Theme.of(context).cardColor,
      shape: const RoundedRectangleBorder(borderRadius: BorderRadius.vertical(top: Radius.circular(16))),
      builder: (ctx) {
        return FractionallySizedBox(
          heightFactor: 0.75, // Z Flip 4 上拉高展開 75%
          child: Column(
            children: [
              Padding(
                padding: const EdgeInsets.all(12),
                child: Row(
                  mainAxisAlignment: MainAxisAlignment.spaceBetween,
                  children: [
                    Text('Record #$recNo 詳情', style: const TextStyle(fontSize: 15, fontWeight: FontWeight.bold)),
                    IconButton(icon: const Icon(Icons.close), onPressed: () => Navigator.pop(ctx)),
                  ],
                ),
              ),
              const Divider(height: 1),
              Expanded(
                child: ListView.separated(
                  padding: const EdgeInsets.all(12),
                  itemCount: fdt.length,
                  separatorBuilder: (_, __) => const Divider(height: 12),
                  itemBuilder: (_, i) {
                    final f = fdt[i];
                    return Row(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        SizedBox(
                          width: 100,
                          child: Text(f.name, style: const TextStyle(color: Colors.grey, fontSize: 12)),
                        ),
                        const Expanded(
                          child: Text('Data Field Value', style: TextStyle(fontWeight: FontWeight.w500, fontSize: 13)),
                        ),
                      ],
                    );
                  },
                ),
              ),
            ],
          ),
        );
      },
    );
  }

  Widget _buildIndexSlotView(ThemeData theme) {
    final keys = m_activeTab?.listEdxKeys ?? [];
    if (keys.isEmpty) return const Center(child: Text('無 EDX 索引'));
    return ListView.builder(
      padding: const EdgeInsets.all(12),
      itemCount: keys.length,
      itemBuilder: (_, i) => ListTile(
        leading: const Icon(Icons.vpn_key_rounded),
        title: Text('Slot ${i + 1}'),
        subtitle: Text(keys[i]),
      ),
    );
  }

  Widget _buildToolboxView(ThemeData theme) {
    return ListView(
      padding: const EdgeInsets.all(12),
      children: [
        ListTile(
          leading: const Icon(Icons.schema_rounded),
          title: const Text('Schema 結構維護'),
          onTap: () {},
        ),
        ListTile(
          leading: const Icon(Icons.hub_rounded),
          title: const Text('Relation 關聯視圖'),
          onTap: () {},
        ),
      ],
    );
  }

  void _showJumpDialog() {
    final ctrl = TextEditingController();
    showDialog(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('跳轉記錄 (Go To)'),
        content: TextField(
          controller: ctrl,
          keyboardType: TextInputType.number,
          decoration: InputDecoration(hintText: '1 - $m_iTotalRecs'),
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(ctx), child: const Text('取消')),
          ElevatedButton(
            onPressed: () {
              Navigator.pop(ctx);
            },
            child: const Text('跳轉'),
          ),
        ],
      ),
    );
  }
}