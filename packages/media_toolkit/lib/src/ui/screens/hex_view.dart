// Read-only hexadecimal viewer (spec 20). Uses HexSource (random access,
// bounded cache): multi-gigabyte files are never loaded into memory, and the
// file is opened read-only - there is no editing code path at all.
import 'dart:typed_data';

// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/hex.dart';
import '../widgets/common.dart';

class HexView extends StatefulWidget {
  const HexView({super.key, required this.path, this.structures = const []});
  final String path;

  /// Recognised structures from identification: offset -> label.
  final List<(int, String)> structures;

  @override
  State<HexView> createState() => _HexViewState();
}

class _HexViewState extends State<HexView> {
  HexSource? _src;
  String? _error;
  int _top = 0; // first line offset
  static const _bpl = 16;
  static const _lines = 32;
  Uint8List _bytes = Uint8List(0);
  int? _highlight;
  int _hlLen = 0;
  String _search = '';
  bool _searchText = false;
  bool _busy = false;
  String _goto = '';

  @override
  void initState() {
    super.initState();
    _openSrc();
  }

  @override
  void didUpdateWidget(covariant HexView old) {
    super.didUpdateWidget(old);
    if (old.path != widget.path) _openSrc();
  }

  Future<void> _openSrc() async {
    await _src?.close();
    _src = null;
    try {
      final s = await HexSource.open(widget.path);
      if (!mounted) {
        await s.close();
        return;
      }
      _src = s;
      _top = 0;
      await _load();
    } catch (e) {
      setState(() => _error = 'Cannot open the file read-only: $e');
    }
  }

  @override
  void dispose() {
    _src?.close();
    super.dispose();
  }

  Future<void> _load() async {
    final s = _src;
    if (s == null) return;
    final b = await s.read(_top, _bpl * _lines);
    if (mounted) setState(() => _bytes = b);
  }

  void _jump(int offset, {int len = 0}) {
    final s = _src;
    if (s == null) return;
    final o = offset.clamp(0, s.length == 0 ? 0 : s.length - 1);
    _top = (o ~/ _bpl) * _bpl;
    _highlight = len > 0 ? o : null;
    _hlLen = len;
    _load();
  }

  Future<void> _find({bool backward = false}) async {
    final s = _src;
    if (s == null || _search.isEmpty) return;
    final pat = _searchText ? Uint8List.fromList(_search.codeUnits.map((c) => c & 0xFF).toList()) : parseHexPattern(_search);
    if (pat == null) {
      toast(context, 'Enter hex bytes like "66 74 79 70", or switch to text search.', error: true);
      return;
    }
    setState(() => _busy = true);
    final from = backward ? (_highlight ?? _top) : ((_highlight ?? _top - 1) + 1);
    final r = await s.find(pat, from, backward: backward, caseInsensitiveAscii: _searchText);
    if (!mounted) return;
    setState(() => _busy = false);
    if (r == null) {
      toast(context, 'Not found ${backward ? 'before' : 'after'} this position.');
    } else {
      _jump(r, len: pat.length);
    }
  }

  @override
  Widget build(BuildContext context) {
    if (_error != null) return MessageBox(_error!, tone: Tone.error);
    final s = _src;
    if (s == null) return const Center(child: CircularProgressIndicator());
    final mono = TextStyle(fontFamily: 'monospace', fontFamilyFallback: const ['Consolas', 'Courier New', 'Roboto Mono'], fontSize: 13, color: Theme.of(context).colorScheme.onSurface);
    final lines = <Widget>[];
    for (var i = 0; i < _bytes.length; i += _bpl) {
      final off = _top + i;
      final chunk = Uint8List.sublistView(_bytes, i, (i + _bpl).clamp(0, _bytes.length));
      final hl = _highlight != null && off + _bpl > _highlight! && off < _highlight! + _hlLen;
      final label = widget.structures.where((e) => e.$1 >= off && e.$1 < off + _bpl).map((e) => e.$2).join(', ');
      lines.add(Container(
        color: hl ? Theme.of(context).colorScheme.primaryContainer : null,
        child: Row(children: [
          SelectableText(hexLine(off, chunk), style: mono),
          if (label.isNotEmpty) Padding(padding: const EdgeInsets.only(left: 12), child: Text('<- $label', style: mono.copyWith(color: Theme.of(context).colorScheme.primary))),
        ]),
      ));
    }
    return Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [
      Wrap(spacing: 8, runSpacing: 8, crossAxisAlignment: WrapCrossAlignment.center, children: [
        Text('Read-only  -  ${s.length} bytes', style: Theme.of(context).textTheme.bodySmall),
        SizedBox(width: 170, child: StableTextField(value: _goto, label: 'Go to offset', hint: '0x1A0 or 416', onChanged: (v) => _goto = v)),
        OutlinedButton(
          onPressed: () {
            final o = parseOffset(_goto);
            o == null ? toast(context, 'Invalid offset', error: true) : _jump(o, len: 1);
          },
          child: const Text('Go'),
        ),
        SizedBox(width: 220, child: StableTextField(value: _search, label: _searchText ? 'Find text' : 'Find hex bytes', hint: _searchText ? 'ftyp' : '66 74 79 70', onChanged: (v) => _search = v)),
        FilterChip(label: const Text('Text'), selected: _searchText, onSelected: (v) => setState(() => _searchText = v)),
        IconButton(tooltip: 'Find previous', onPressed: _busy ? null : () => _find(backward: true), icon: const Icon(Icons.keyboard_arrow_up)),
        IconButton(tooltip: 'Find next', onPressed: _busy ? null : _find, icon: const Icon(Icons.keyboard_arrow_down)),
        if (_busy) const SizedBox(width: 18, height: 18, child: CircularProgressIndicator(strokeWidth: 2)),
      ]),
      const SizedBox(height: 8),
      Row(children: [
        IconButton(tooltip: 'Start', onPressed: () => _jump(0), icon: const Icon(Icons.first_page)),
        IconButton(tooltip: 'Page up', onPressed: () => _jump(_top - _bpl * _lines), icon: const Icon(Icons.chevron_left)),
        IconButton(tooltip: 'Page down', onPressed: () => _jump(_top + _bpl * _lines), icon: const Icon(Icons.chevron_right)),
        IconButton(tooltip: 'End', onPressed: () => _jump(s.length - _bpl * _lines), icon: const Icon(Icons.last_page)),
        Expanded(
          child: Slider(
            value: s.length == 0 ? 0 : (_top / s.length).clamp(0, 1).toDouble(),
            onChanged: (v) => _jump((v * s.length).round()),
          ),
        ),
      ]),
      if (widget.structures.isNotEmpty)
        Wrap(spacing: 6, runSpacing: 4, children: [
          for (final e in widget.structures.take(30)) ActionChip(label: Text('${e.$2} @ 0x${e.$1.toRadixString(16)}'), onPressed: () => _jump(e.$1, len: 8)),
        ]),
      const SizedBox(height: 6),
      SingleChildScrollView(scrollDirection: Axis.horizontal, child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: lines)),
    ]);
  }
}
