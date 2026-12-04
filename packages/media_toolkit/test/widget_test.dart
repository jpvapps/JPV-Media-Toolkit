// Flutter widget tests (spec 70). They need the Flutter test engine:
// `flutter test` (run in CI). The engine is replaced by FakeEngine.
import 'dart:io';

// ignore: deprecated_member_use
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:media_toolkit/media_toolkit.dart';
import 'package:media_toolkit/src/ui/widgets/common.dart';

import 'fake_engine.dart';

void main() {
  late Directory tmp;
  late MediaToolkit tk;
  late FakeEngine eng;

  // Construct the toolkit inside the widget test's FakeAsync zone. In
  // particular, JsonFileStore's initial Future must belong to the same zone
  // as its later flushes; constructing it in setUp can strand the await.
  void toolkitTest(String name, Future<void> Function(WidgetTester) body) {
    testWidgets(name, (t) async {
      tmp = Directory.systemTemp.createTempSync('jmt_widget_');
      addTearDown(() => tmp.deleteSync(recursive: true));
      eng = FakeEngine();
      tk = MediaToolkit.create(dataDir: '${tmp.path}/data', engine: eng);
      await body(t);
      await t.pumpWidget(const SizedBox.shrink());
      await tk.flush();
      await t.pump();
    });
  }

  Future<void> pumpApp(WidgetTester t) async {
    t.view.physicalSize = const Size(1400, 1000);
    t.view.devicePixelRatio = 1;
    addTearDown(t.view.reset);
    await t.pumpWidget(MediaToolkitApp(toolkit: tk));
    await t.pumpAndSettle();
  }

  toolkitTest('dashboard shows every module and Simple Mode tasks', (t) async {
    await pumpApp(t);
    for (final m in ToolModule.values) {
      expect(find.byKey(Key('module-${m.name}')), findsOneWidget, reason: m.title);
    }
    for (final task in simpleTasks) {
      expect(find.text(task.label), findsOneWidget);
    }
  });

  toolkitTest('navigation: open a module and go back', (t) async {
    await pumpApp(t);
    await t.tap(find.byKey(const Key('module-inspector')));
    await t.pumpAndSettle();
    expect(find.text('Media Inspector'), findsWidgets);
    await t.pageBack();
    await t.pumpAndSettle();
    expect(find.text('What would you like to do?'), findsOneWidget);
  });

  toolkitTest('switching Simple / Advanced keeps selected files and options', (t) async {
    final f = (File('${tmp.path}/clip.mp4')..writeAsStringSync('x')).path;
    await pumpApp(t);
    await t.tap(find.byKey(const Key('module-videoConverter')));
    await t.pumpAndSettle();
    tk.incomingFiles.value = [f]; // as if dropped onto the window
    await t.pumpAndSettle();
    expect(find.text('clip.mp4'), findsOneWidget);
    tk.settings.set(SettingKeys.advancedMode, true);
    await t.pumpAndSettle();
    expect(find.text('clip.mp4'), findsOneWidget, reason: 'files kept after the mode switch');
    expect(find.text('Pixel format'), findsOneWidget, reason: 'advanced options shown');
    tk.settings.set(SettingKeys.advancedMode, false);
    await t.pumpAndSettle();
    expect(find.text('clip.mp4'), findsOneWidget);
    expect(find.text('Pixel format'), findsNothing);
    await tk.flush();
  });

  toolkitTest('dropped / shared files with no tool open offer actions', (t) async {
    final f = (File('${tmp.path}/shared.mp4')..writeAsStringSync('x')).path;
    await pumpApp(t);
    tk.incomingFiles.value = [f];
    await t.pumpAndSettle();
    expect(find.text('What would you like to do?'), findsWidgets);
    expect(find.text('Compress'), findsOneWidget);
    await t.tap(find.text('Repair'));
    await t.pumpAndSettle();
    expect(find.text('Media Repair'), findsWidgets);
    expect(find.text('shared.mp4'), findsOneWidget);
  });

  toolkitTest('number field: select-all on focus, typing, decimals, negatives, Escape, arrows', (t) async {
    double value = 50;
    await t.pumpWidget(MaterialApp(
      home: Scaffold(
        body: StatefulBuilder(
          builder: (c, set) => NumField(key: const Key('nf'), value: value, min: -100, max: 1000, decimals: 1, onChanged: (v) => set(() => value = v)),
        ),
      ),
    ));
    final field = find.byType(TextField);
    await t.tap(field);
    await t.pump();
    final ctl = t.widget<TextField>(field).controller!;
    expect(ctl.selection.start, 0);
    expect(ctl.selection.end, ctl.text.length, reason: 'focusing selects the value so typing replaces it');
    await t.enterText(field, '12.5');
    await t.testTextInput.receiveAction(TextInputAction.done);
    await t.pump();
    expect(value, 12.5);
    await t.enterText(field, '-3');
    await t.testTextInput.receiveAction(TextInputAction.done);
    await t.pump();
    expect(value, -3);
    await t.sendKeyEvent(LogicalKeyboardKey.arrowUp);
    await t.pump();
    expect(value, -2);
    await t.enterText(field, '999x'); // invalid while typing
    await t.sendKeyEvent(LogicalKeyboardKey.escape);
    await t.pump();
    expect(ctl.text, '-2', reason: 'Escape restores the value from before the edit');
    expect(value, -2);
  });

  toolkitTest('number field keeps its controller and focus while the parent rebuilds', (t) async {
    double value = 10;
    late StateSetter setOuter;
    await t.pumpWidget(MaterialApp(
      home: Scaffold(
        body: StatefulBuilder(builder: (c, set) {
          setOuter = set;
          return NumField(value: value, onChanged: (v) => value = v);
        }),
      ),
    ));
    final field = find.byType(TextField);
    await t.tap(field);
    await t.pump();
    final before = t.widget<TextField>(field).controller;
    await t.enterText(field, '7');
    setOuter(() => value = 99); // rebuild with another value while typing
    await t.pump();
    expect(t.widget<TextField>(field).controller, same(before));
    expect(t.widget<TextField>(field).controller!.text, '7', reason: 'the text being typed is never overwritten');
    expect(t.widget<TextField>(field).focusNode!.hasFocus, isTrue);
  });

  toolkitTest('app shortcuts do not fire while typing in a text field', (t) async {
    await pumpApp(t);
    await t.tap(find.byKey(const Key('module-history')));
    await t.pumpAndSettle();
    await t.tap(find.byType(TextField).first);
    await t.enterText(find.byType(TextField).first, 'abc');
    final advBefore = tk.settings.advancedMode;
    await t.sendKeyDownEvent(LogicalKeyboardKey.controlLeft);
    await t.sendKeyEvent(LogicalKeyboardKey.keyM);
    await t.sendKeyUpEvent(LogicalKeyboardKey.controlLeft);
    await t.sendKeyEvent(LogicalKeyboardKey.escape);
    await t.pumpAndSettle();
    expect(tk.settings.advancedMode, advBefore, reason: 'Ctrl+M ignored while typing');
    expect(find.text('Processing History'), findsWidgets, reason: 'Escape did not leave the page while typing');
  });

  toolkitTest('queue controls: pause / resume, progress, cancel, retry', (t) async {
    eng.steps = 50;
    final f = (File('${tmp.path}/a.mp4')..writeAsStringSync('a')).path;
    tk.queue.pause();
    final it = tk.convertToCompatibleMp4(f);
    await pumpApp(t);
    await t.tap(find.byKey(const Key('module-batch')));
    await t.pumpAndSettle();
    expect(find.byKey(const Key('resume')), findsOneWidget);
    await t.tap(find.byKey(const Key('resume')));
    await t.pump(const Duration(milliseconds: 600));
    expect(it.status, JobStatus.running);
    expect(find.byType(LinearProgressIndicator), findsWidgets);
    tk.queue.cancel(it.id);
    await t.pump(const Duration(milliseconds: 600));
    expect(it.status, JobStatus.cancelled);
    tk.queue.retry(it.id);
    for (var i = 0; i < 80 && !it.finished; i++) {
      await t.pump(const Duration(milliseconds: 250));
    }
    expect(it.status, JobStatus.done);
    await t.pumpAndSettle();
    await tk.flush();
  });

  toolkitTest('history lists results and errors; removing keeps files', (t) async {
    eng.failInputs.add('${tmp.path}/bad.mp4');
    final good = (File('${tmp.path}/good.mp4')..writeAsStringSync('g')).path;
    final bad = (File('${tmp.path}/bad.mp4')..writeAsStringSync('b')).path;
    final a = tk.convertToCompatibleMp4(good);
    tk.convertToCompatibleMp4(bad);
    // The queue polling timers belong to the widget test fake clock.
    // Advance that clock rather than waiting in a real-clock runAsync zone.
    for (var i = 0; i < 80 && (tk.queue.pendingCount > 0 || tk.queue.busy); i++) {
      await t.pump(const Duration(milliseconds: 250));
    }
    expect(tk.queue.pendingCount, 0);
    expect(tk.queue.busy, isFalse);
    await pumpApp(t);
    await t.tap(find.byKey(const Key('module-history')));
    await t.pumpAndSettle();
    expect(find.textContaining('good.mp4'), findsWidgets);
    expect(find.textContaining('bad.mp4'), findsWidgets);
    await t.tap(find.textContaining('bad.mp4').first);
    await t.pumpAndSettle();
    expect(find.text('Simulated failure'), findsOneWidget, reason: 'error details are shown');
    tk.history.remove(tk.history.entries.firstWhere((e) => e.ok).id);
    await t.pumpAndSettle();
    expect(File(a.output).existsSync(), isTrue, reason: 'history removal never deletes media');
    await tk.flush();
  });

  toolkitTest('settings are live-saved and survive a restart', (t) async {
    await pumpApp(t);
    await t.tap(find.byKey(const Key('mode-switch')));
    await t.pumpAndSettle();
    expect(tk.settings.advancedMode, isTrue);
    await tk.flush();
    final again = MediaToolkit.create(dataDir: '${tmp.path}/data', engine: FakeEngine());
    expect(again.settings.advancedMode, isTrue);
  });

  toolkitTest('About page shows the required identity', (t) async {
    await pumpApp(t);
    await t.tap(find.byTooltip('About (F1)'));
    await t.pumpAndSettle();
    for (final s in ['JPV Media Toolkit', 'Version 1.0.0', 'Developed by Jose Prince Varghese', 'JPV Apps', 'https://jpvapps.com', AppInfo.purpose]) {
      expect(find.text(s), findsWidgets, reason: s);
    }
    await t.scrollUntilVisible(find.text(AppInfo.copyright), 300);
    expect(find.text(AppInfo.copyright), findsOneWidget);
  });
}
