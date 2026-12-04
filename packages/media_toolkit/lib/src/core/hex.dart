// Read-only hexadecimal file access (spec 20). Reads only the bytes that are
// shown (random access); multi-gigabyte files are never loaded into memory.
// The file is opened read-only - there is no code path that writes to it.
import 'dart:io';
import 'dart:typed_data';

class HexSource {
  HexSource._(this.path, this._raf, this.length);

  final String path;
  final RandomAccessFile _raf;
  final int length;
  final Map<int, Uint8List> _cache = {};
  static const pageSize = 64 * 1024;
  static const _maxPages = 32; // 2 MiB of cache

  static Future<HexSource> open(String path) async {
    final raf = await File(path).open(mode: FileMode.read);
    return HexSource._(path, raf, await raf.length());
  }

  Future<void> close() => _raf.close();

  Future<Uint8List> _page(int index) async {
    final c = _cache.remove(index);
    if (c != null) {
      _cache[index] = c; // most recently used last
      return c;
    }
    await _raf.setPosition(index * pageSize);
    final b = await _raf.read(pageSize);
    _cache[index] = b;
    while (_cache.length > _maxPages) {
      _cache.remove(_cache.keys.first);
    }
    return b;
  }

  /// Bytes [offset, offset + count) (shorter at the end of the file).
  Future<Uint8List> read(int offset, int count) async {
    if (offset < 0) offset = 0;
    if (offset >= length || count <= 0) return Uint8List(0);
    count = count.clamp(0, length - offset);
    final out = Uint8List(count);
    var done = 0;
    while (done < count) {
      final pos = offset + done;
      final p = await _page(pos ~/ pageSize);
      final inPage = pos % pageSize;
      if (inPage >= p.length) break;
      final n = (p.length - inPage).clamp(0, count - done);
      out.setRange(done, done + n, p, inPage);
      done += n;
    }
    return done == count ? out : Uint8List.sublistView(out, 0, done);
  }

  /// Finds [pattern] starting at [from] (forward) or before [from]
  /// (backward). Scans in chunks; [cancelled] stops long searches.
  Future<int?> find(Uint8List pattern, int from, {bool backward = false, bool caseInsensitiveAscii = false, bool Function()? cancelled}) async {
    if (pattern.isEmpty) return null;
    const chunk = 1 << 20;
    final m = pattern.length;
    int lower(int b) => caseInsensitiveAscii && b >= 0x41 && b <= 0x5A ? b + 32 : b;
    final pat = Uint8List.fromList([for (final b in pattern) lower(b)]);
    if (!backward) {
      for (var start = from.clamp(0, length); start < length; start += chunk - m + 1) {
        if (cancelled?.call() ?? false) return null;
        final buf = await read(start, chunk);
        final i = indexOfBytes(buf, pat, lower: lower);
        if (i >= 0) return start + i;
        if (buf.length < chunk) break;
      }
    } else {
      var end = from.clamp(0, length);
      while (end > 0) {
        if (cancelled?.call() ?? false) return null;
        final start = (end - chunk).clamp(0, length);
        final buf = await read(start, end - start + m - 1);
        final i = lastIndexOfBytes(buf, pat, lower: lower, before: end - start);
        if (i >= 0) return start + i;
        if (start == 0) break;
        end = start;
      }
    }
    return null;
  }
}

int indexOfBytes(Uint8List h, Uint8List n, {int Function(int)? lower}) {
  final lw = lower ?? (int b) => b;
  outer:
  for (var i = 0; i + n.length <= h.length; i++) {
    for (var j = 0; j < n.length; j++) {
      if (lw(h[i + j]) != n[j]) continue outer;
    }
    return i;
  }
  return -1;
}

int lastIndexOfBytes(Uint8List h, Uint8List n, {int Function(int)? lower, int? before}) {
  final lw = lower ?? (int b) => b;
  final last = ((before ?? h.length) - 1).clamp(-1, h.length - n.length);
  outer:
  for (var i = last; i >= 0; i--) {
    for (var j = 0; j < n.length; j++) {
      if (lw(h[i + j]) != n[j]) continue outer;
    }
    return i;
  }
  return -1;
}

/// Parses "00 00 00 18 66 74 79 70", "0x6674", "66747970" (spaces optional).
Uint8List? parseHexPattern(String s) {
  var t = s.replaceAll(RegExp(r'0x', caseSensitive: false), '').replaceAll(RegExp(r'[\s,:-]'), '');
  if (t.isEmpty || t.length.isOdd || !RegExp(r'^[0-9a-fA-F]+$').hasMatch(t)) return null;
  return Uint8List.fromList([for (var i = 0; i < t.length; i += 2) int.parse(t.substring(i, i + 2), radix: 16)]);
}

/// Parses an offset: decimal ("1024"), hex ("0x400", "400h").
int? parseOffset(String s) {
  final t = s.trim().toLowerCase().replaceAll('_', '').replaceAll(',', '');
  if (t.startsWith('0x')) return int.tryParse(t.substring(2), radix: 16);
  if (t.endsWith('h')) return int.tryParse(t.substring(0, t.length - 1), radix: 16);
  return int.tryParse(t);
}

/// One dump line: offset, 16 hex bytes, ASCII.
String hexLine(int offset, Uint8List bytes, {int width = 16}) {
  final b = StringBuffer(offset.toRadixString(16).padLeft(10, '0').toUpperCase());
  b.write('  ');
  for (var i = 0; i < width; i++) {
    b.write(i < bytes.length ? bytes[i].toRadixString(16).padLeft(2, '0').toUpperCase() : '  ');
    b.write(i == 7 ? '  ' : ' ');
  }
  b.write(' ');
  for (var i = 0; i < bytes.length && i < width; i++) {
    final c = bytes[i];
    b.writeCharCode(c >= 0x20 && c < 0x7F ? c : 0x2E);
  }
  return b.toString();
}
