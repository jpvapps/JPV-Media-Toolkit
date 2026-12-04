import 'dart:ui' as ui;

// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/engine_gateway.dart';
import '../../core/format.dart';

/// A row of decoded frames (thumbnails) at evenly spaced times - used to
/// preview repaired / recovered / decoded media. Undecodable positions show
/// a placeholder instead of a guessed picture.
class FrameStrip extends StatefulWidget {
  const FrameStrip({super.key, required this.engine, required this.path, required this.duration, this.count = 6, this.tolerant = true, this.label});
  final EngineGateway engine;
  final String path;
  final double duration;
  final int count;
  final bool tolerant;
  final String? label;

  @override
  State<FrameStrip> createState() => _FrameStripState();
}

class _FrameStripState extends State<FrameStrip> {
  final Map<int, ui.Image?> _imgs = {};
  bool _done = false;

  @override
  void initState() {
    super.initState();
    _load();
  }

  @override
  void didUpdateWidget(covariant FrameStrip old) {
    super.didUpdateWidget(old);
    if (old.path != widget.path) {
      _clear();
      _load();
    }
  }

  void _clear() {
    for (final i in _imgs.values) {
      i?.dispose();
    }
    _imgs.clear();
    _done = false;
  }

  Future<void> _load() async {
    final path = widget.path;
    for (var i = 0; i < widget.count; i++) {
      final t = widget.duration <= 0 ? 0.0 : widget.duration * (i + 0.5) / widget.count;
      final f = await widget.engine.frame(path, t, maxW: 240, maxH: 135, tolerant: widget.tolerant);
      if (!mounted || path != widget.path) return;
      ui.Image? img;
      if (f != null) {
        final c = await ui.ImmutableBuffer.fromUint8List(f.pixels);
        final d = ui.ImageDescriptor.raw(c, width: f.width, height: f.height, pixelFormat: ui.PixelFormat.rgba8888);
        final codec = await d.instantiateCodec();
        img = (await codec.getNextFrame()).image;
        codec.dispose();
        d.dispose();
        c.dispose();
      }
      if (!mounted) {
        img?.dispose();
        return;
      }
      setState(() => _imgs[i] = img);
    }
    if (mounted) setState(() => _done = true);
  }

  @override
  void dispose() {
    _clear();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final failed = _done && _imgs.values.every((i) => i == null);
    return Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
      if (widget.label != null) Text(widget.label!, style: Theme.of(context).textTheme.titleSmall),
      const SizedBox(height: 4),
      if (failed) const Text('No frames could be decoded for a preview.')
      else
        SizedBox(
          height: 90,
          child: ListView(scrollDirection: Axis.horizontal, children: [
            for (var i = 0; i < widget.count; i++)
              Padding(
                padding: const EdgeInsets.only(right: 6),
                child: Column(children: [
                  Container(
                    width: 128,
                    height: 72,
                    color: Colors.black,
                    alignment: Alignment.center,
                    child: !_imgs.containsKey(i)
                        ? const SizedBox(width: 16, height: 16, child: CircularProgressIndicator(strokeWidth: 2))
                        : (_imgs[i] == null ? const Icon(Icons.broken_image_outlined, color: Colors.white38) : RawImage(image: _imgs[i], fit: BoxFit.contain)),
                  ),
                  Text(formatDuration(widget.duration * (i + 0.5) / widget.count), style: Theme.of(context).textTheme.bodySmall),
                ]),
              ),
          ]),
        ),
    ]);
  }
}
