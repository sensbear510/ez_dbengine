/* Flutter 原生專案跨平台執行 (Flutter Native Apps):
 *    --------------------------------------------------------------
 *    flutter run -d windows        # Flutter Windows 原生桌面版
 *    flutter run -d chrome         # Flutter Web 網頁版
 *    flutter run -d android        # Flutter Android 行動版
 *    flutter run -d linux          # Flutter Linux 原生桌面版
 *    flutter run -d macos          # Flutter macoOs 原生桌面版
 * =================================================================
 */
import 'package:flutter/material.dart';
import 'stress_runner.dart';

void main() {
  runApp(const EzStressMasterApp());
}

class EzStressMasterApp extends StatelessWidget {
  const EzStressMasterApp({super.key});

  @override
  Widget build(BuildContext context) {
    return MaterialApp(
      title: 'ez_engine FFI 壓測大師',
      debugShowCheckedModeBanner: false,
      theme: ThemeData.dark(useMaterial3: true),
      home: const StressDashboardScreen(),
    );
  }
}

class StressDashboardScreen extends StatefulWidget {
  const StressDashboardScreen({super.key});

  @override
  State<StressDashboardScreen> createState() => _StressDashboardScreenState();
}

class _StressDashboardScreenState extends State<StressDashboardScreen> {
  final TextEditingController _csvPathController = TextEditingController(text: '../../../../daily_2026-03-19.csv');

  bool _isRunning = false;
  final List<String> _consoleLogs = [];
  StressReport? _lastReport;

  void _addLog(String msg) {
    setState(() {
      _consoleLogs.add(msg);
    });
  }

  void _startTest() async {
    setState(() {
      _isRunning = true;
      _consoleLogs.clear();
      _lastReport = null;
    });

    try {
      final report = await StressRunner.runFullStressTest(_csvPathController.text, _addLog);
      setState(() {
        _lastReport = report;
      });
    } catch (e) {
      _addLog("🚨 [ERROR] 壓測過程發生例外: $e");
    } finally {
      setState(() {
        _isRunning = false;
      });
    }
  }

  @override
  Widget build(BuildContext context) {
    return Scaffold(
      appBar: AppBar(
        title: const Text('ez_engine FFI 壓測大師 (Desktop)'),
        actions: [
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 16.0),
            child: Center(
              child: Text(
                _isRunning ? '⚡ 4-Isolate 壓測中...' : '🟢 系統就緒',
                style: TextStyle(color: _isRunning ? Colors.amber : Colors.greenAccent, fontWeight: FontWeight.bold),
              ),
            ),
          ),
        ],
      ),
      body: Padding(
        padding: const EdgeInsets.all(20.0),
        child: Column(
          children: [
            Card(
              child: Padding(
                padding: const EdgeInsets.all(16.0),
                child: Row(
                  children: [
                    Expanded(
                      child: TextField(
                        controller: _csvPathController,
                        decoration: const InputDecoration(labelText: 'CSV 檔案路徑', border: OutlineInputBorder(), isDense: true),
                      ),
                    ),
                    const SizedBox(width: 16),
                    ElevatedButton.icon(
                      onPressed: _isRunning ? null : _startTest,
                      style: ElevatedButton.styleFrom(
                        padding: const EdgeInsets.symmetric(horizontal: 24, vertical: 16),
                        backgroundColor: Colors.blueAccent,
                      ),
                      icon: const Icon(Icons.flash_on),
                      label: const Text('啟動 4-Bucket 壓測'),
                    ),
                  ],
                ),
              ),
            ),
            const SizedBox(height: 16),

            if (_lastReport != null)
              Row(
                children: [
                  _buildMetricCard("總寫入筆數", "${_lastReport!.totalRecords} 筆", Colors.cyan),
                  _buildMetricCard("總耗時", "${_lastReport!.totalElapsedMs.toStringAsFixed(2)} ms", Colors.orange),
                  _buildMetricCard("整體 TPS", "${_lastReport!.tps.toStringAsFixed(2)} /s", Colors.greenAccent),
                ],
              ),

            const SizedBox(height: 16),

            Expanded(
              child: Card(
                color: Colors.black87,
                child: Padding(
                  padding: const EdgeInsets.all(12.0),
                  child: ListView.builder(
                    itemCount: _consoleLogs.length,
                    itemBuilder: (context, index) {
                      return Text(
                        _consoleLogs[index],
                        style: const TextStyle(fontFamily: 'monospace', fontSize: 13, color: Colors.greenAccent),
                      );
                    },
                  ),
                ),
              ),
            ),
          ],
        ),
      ),
    );
  }

  Widget _buildMetricCard(String title, String value, Color color) {
    return Expanded(
      child: Card(
        child: Padding(
          padding: const EdgeInsets.all(16.0),
          child: Column(
            children: [
              Text(title, style: const TextStyle(color: Colors.grey, fontSize: 14)),
              const SizedBox(height: 8),
              Text(
                value,
                style: TextStyle(color: color, fontSize: 24, fontWeight: FontWeight.bold),
              ),
            ],
          ),
        ),
      ),
    );
  }
}
