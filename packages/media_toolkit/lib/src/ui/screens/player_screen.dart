// Player and Preview (spec 38): plays a file with the preview player reused
// from JPV Video Editor 1.1.0. Read-only - the file is never modified.
import 'dart:async';
import 'dart:ui' as ui;

// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';
import 'package:flutter/scheduler.dart';
import 'package:flutter/services.dart';
import 'package:jmt_engine/jmt_engine.dart';

import '../../core/format.dart';
import '../../platform/files.dart';
import '../media_info.dart';
import '../modules.dart';
import '../widgets/common.dart';
import '../workspace.dart';

/// Opens the player for [path] (used by "Preview" buttons everywhere).
void openPlayer(BuildContext context, Workspace ws, String path) {
  ws.setFiles(ToolModule.player, [path]);
  Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => PlayerScreen(ws: ws)));
}

class PlayerScreen extends StatefulWidget {
  const PlayerScreen({super.key, required this.ws});
  final Workspace ws;

  @override
  State<PlayerScreen> createState() => _PlayerScreenState();
}

class _PlayerScreenState extends State<PlayerScreen> with SingleTickerProviderStateMixin {
  JmtPlayer? _player;
  Ticker? _ticker;
  ui.Image? _image;
  bool _decoding = false;
  PlayerState? _state;
  String? _file;
  String? _error;
  Map<String, dynamic>? _info;
  double? _dragPos;
  double _volume = 1;
  final _focus = FocusNode(debugLabel: 'player');
  static const _w = 960, _h = 540;

  @override
  void initState() {
    super.initState();
    widget.ws.addListener(_onFiles);
    _onFiles();
  }

  void _onFiles() {
    final f = widget.ws.filesFor(ToolModule.player);
    if (f.isNotEmpty && f.first != _file) _open(f.first);
  }

  Future<void> _open(String path) async {
    _file = path;
    _close();
    setState(() {
      _error = null;
      _info = null;
      _image = null;
    });
    Map<String, dynamic> info;
    try {
      info = await widget.ws.toolkit.inspect(path);
    } catch (e) {
      setState(() => _error = 'Cannot read the file: $e');
      return;
    }
    if (!mounted || _file != path) return;
    final v = firstStream(info, 'video');
    final a = firstStream(info, 'audio');
    if (v == null && a == null) {
      setState(() => _error = 'No playable video or audio was found. Try the Media Inspector or Video Decoder.');
      return;
    }
    try {
      final p = JmtPlayer();
      final err = p.open(path,
          hasVideo: v != null,
          duration: (info['duration'] as num?)?.toDouble() ?? 0,
          width: (v?['width'] as num?)?.toInt() ?? 0,
          height: (v?['height'] as num?)?.toInt() ?? 0,
          audioStream: (a?['index'] as num?)?.toInt() ?? -1);
      if (err != null) {
        p.dispose();
        setState(() => _error = err);
        return;
      }
      p.setPreviewSize(_w, _h);
      p.setVolume(_volume);
      _player = p;
      _ticker = createTicker(_tick)..start();
      setState(() => _info = info);
    } catch (e) {
      setState(() => _error = 'The preview player is not available: $e');
    }
  }

  void _tick(Duration _) {
    final p = _player;
    if (p == null) return;
    final s = p.state();
    if (_state == null || s.position != _state!.position || s.playing != _state!.playing) setState(() => _state = s);
    if (_decoding) return;
    final f = p.frame(_w, _h);
    if (f == null) return;
    _decoding = true;
    ui.decodeImageFromPixels(f.pixels, f.width, f.height, ui.PixelFormat.rgba8888, (img) {
      _decoding = false;
      if (!mounted) {
        img.dispose();
        return;
      }
      final old = _image;
      setState(() => _image = img);
      old?.dispose();
    });
  }

  void _close() {
    _ticker?.dispose();
    _ticker = null;
    _player?.dispose();
    _player = null;
    _state = null;
  }

  @override
  void dispose() {
    widget.ws.removeListener(_onFiles);
    _close();
    _image?.dispose();
    _focus.dispose();
    super.dispose();
  }

  void _toggle() {
    final p = _player;
    if (p == null) return;
    (_state?.playing ?? false) ? p.pause() : p.play();
  }

  Future<void> _step(int dir) async {
    final p = _player;
    final f = _file;
    if (p == null || f == null) return;
    p.pause();
    final t = _state?.position ?? 0;
    final r = await JmtEngine.frameStep(f, t, dir);
    final nt = r['ok'] == true ? (r['t'] as num?)?.toDouble() : null;
    if (nt != null) p.seek(nt);
  }

  KeyEventResult _key(FocusNode n, KeyEvent e) {
    if (e is! KeyDownEvent && e is! KeyRepeatEvent) return KeyEventResult.ignored;
    final k = e.logicalKey;
    if (k == LogicalKeyboardKey.space) {
      _toggle();
      return KeyEventResult.handled;
    }
    if (k == LogicalKeyboardKey.arrowRight || k == LogicalKeyboardKey.period) {
      _step(1);
      return KeyEventResult.handled;
    }
    if (k == LogicalKeyboardKey.arrowLeft || k == LogicalKeyboardKey.comma) {
      _step(-1);
      return KeyEventResult.handled;
    }
    return KeyEventResult.ignored;
  }

  @override
  Widget build(BuildContext context) {
    final s = _state;
    final dur = s?.duration ?? (_info?['duration'] as num?)?.toDouble() ?? 0;
    final pos = _dragPos ?? s?.position ?? 0;
    return Scaffold(
      appBar: AppBar(
        title: Text(_file == null ? ToolModule.player.title : baseName(_file!)),
        actions: [
          IconButton(
            tooltip: 'Open a file',
            icon: const Icon(Icons.folder_open),
            onPressed: () async {
              final f = await pickFiles(kind: PickKind.media, multiple: false);
              if (f.isNotEmpty) widget.ws.setFiles(ToolModule.player, f);
            },
          ),
        ],
      ),
      body: Focus(
        focusNode: _focus,
        autofocus: true,
        onKeyEvent: _key,
        child: Column(children: [
          Expanded(
            child: Container(
              color: Colors.black,
              alignment: Alignment.center,
              child: _error != null
                  ? Padding(padding: const EdgeInsets.all(24), child: MessageBox(_error!, tone: Tone.error))
                  : _file == null
                      ? const Text('Choose a file to play.', style: TextStyle(color: Colors.white70))
                      : _image != null
                          ? RawImage(image: _image, fit: BoxFit.contain)
                          : (firstStream(_info, 'video') == null && _info != null
                              ? const Icon(Icons.music_note, size: 96, color: Colors.white54)
                              : const CircularProgressIndicator()),
            ),
          ),
          Padding(
            padding: const EdgeInsets.fromLTRB(12, 4, 12, 12),
            child: Column(children: [
              Row(children: [
                Text(formatDuration(pos, fraction: true)),
                Expanded(
                  child: Slider(
                    value: dur > 0 ? pos.clamp(0, dur).toDouble() : 0,
                    max: dur > 0 ? dur : 1,
                    onChanged: _player == null ? null : (v) => setState(() => _dragPos = v),
                    onChangeEnd: (v) {
                      _player?.seek(v);
                      setState(() => _dragPos = null);
                    },
                  ),
                ),
                Text(formatDuration(dur)),
              ]),
              Row(mainAxisAlignment: MainAxisAlignment.center, children: [
                IconButton(tooltip: 'Previous frame (Left arrow)', onPressed: _player == null ? null : () => _step(-1), icon: const Icon(Icons.skip_previous)),
                IconButton.filled(
                  tooltip: 'Play / pause (Space)',
                  iconSize: 32,
                  onPressed: _player == null ? null : _toggle,
                  icon: Icon((s?.playing ?? false) ? Icons.pause : Icons.play_arrow),
                ),
                IconButton(tooltip: 'Next frame (Right arrow)', onPressed: _player == null ? null : () => _step(1), icon: const Icon(Icons.skip_next)),
                const SizedBox(width: 24),
                const Icon(Icons.volume_up, size: 20),
                SizedBox(
                  width: 140,
                  child: Slider(
                    value: _volume,
                    onChanged: (v) {
                      setState(() => _volume = v);
                      _player?.setVolume(v);
                    },
                  ),
                ),
              ]),
              if (s != null && !s.audioOk && firstStream(_info, 'audio') != null)
                const Text('The sound could not be played on this device (no audio output).', style: TextStyle(fontStyle: FontStyle.italic)),
            ]),
          ),
        ]),
      ),
    );
  }
}
