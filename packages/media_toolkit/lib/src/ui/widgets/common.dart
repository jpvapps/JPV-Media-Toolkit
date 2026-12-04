// Shared widgets. NumField is reused from JPV Video Editor 1.1.0
// (packages/video_editor/lib/src/ui/widgets/common.dart) with its keyboard and
// focus fixes; the other widgets are new.
// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../../core/format.dart';

/// Numeric field with exact typed entry (decimals, negatives), +/- nudging.
///
/// 1.1 fixes (the value could not be replaced without deleting digits):
///  * focusing the field (click / Tab) selects the whole value, so typing
///    replaces it; a further click places the cursor; double-click, Ctrl+A,
///    copy / paste, Backspace / Delete and the arrow keys work normally (the
///    editor shortcuts never take these keys while the field has focus);
///  * Up / Down change the value (Shift x10, Alt x0.1), Enter applies,
///    Escape restores the value from before the edit;
///  * the controller is created once and never rewritten while the field
///    has focus; incomplete input ("-", "1.", "") is allowed while typing
///    and is validated only when applied, so invalid values never reach the
///    project.
class NumField extends StatefulWidget {
  const NumField({
    super.key,
    required this.value,
    required this.onChanged,
    this.label,
    this.suffix = '',
    this.min = -1e9,
    this.max = 1e9,
    this.step = 1,
    this.decimals = 2,
    this.width = 110,
    this.parse,
    this.format,
    this.tooltip,
  });
  final double value;
  final ValueChanged<double> onChanged;
  final String? label;
  final String suffix;
  final double min, max, step;
  final int decimals;
  final double width;
  final double? Function(String)? parse;
  final String Function(double)? format;
  final String? tooltip;

  @override
  State<NumField> createState() => _NumFieldState();
}

class _NumFieldState extends State<NumField> {
  late final TextEditingController _c = TextEditingController(text: _fmt(widget.value));
  final _focus = FocusNode(debugLabel: 'number-field');
  bool _error = false;
  bool _selectOnTap = false;
  String _before = '';

  String _fmt(double v) {
    if (widget.format != null) return widget.format!(v);
    var s = v.toStringAsFixed(widget.decimals);
    if (s.contains('.')) s = s.replaceAll(RegExp(r'0+$'), '').replaceAll(RegExp(r'\.$'), '');
    return s;
  }

  @override
  void initState() {
    super.initState();
    _focus.addListener(_onFocus);
  }

  void _onFocus() {
    if (_focus.hasFocus) {
      _before = _c.text;
      _selectOnTap = true;
      _c.selection = TextSelection(baseOffset: 0, extentOffset: _c.text.length);
    } else {
      _commit(silentIfUnchanged: true);
    }
  }

  @override
  void didUpdateWidget(covariant NumField old) {
    super.didUpdateWidget(old);
    // never rewrite the text the user is editing
    if (!_focus.hasFocus && _fmt(widget.value) != _c.text) _c.text = _fmt(widget.value);
  }

  @override
  void dispose() {
    _focus.removeListener(_onFocus);
    _c.dispose();
    _focus.dispose();
    super.dispose();
  }

  /// Parses the text: comma or point as decimal separator, unit text ignored.
  double? _parse(String text) {
    if (widget.parse != null) return widget.parse!(text);
    var t = text.trim().replaceAll(',', '.');
    if (widget.suffix.trim().isNotEmpty) t = t.replaceAll(widget.suffix.trim(), '');
    t = t.replaceAll(RegExp(r'[x×%]$'), '').trim();
    return double.tryParse(t);
  }

  void _commit({bool silentIfUnchanged = false}) {
    if (silentIfUnchanged && _c.text == _before) return;
    final v = _parse(_c.text);
    if (v == null || v.isNaN || v.isInfinite) {
      if (silentIfUnchanged) {
        // leaving with invalid text: restore the last valid value
        setState(() => _error = false);
        _c.text = _fmt(widget.value);
        return;
      }
      setState(() => _error = true);
      return;
    }
    final cl = v.clamp(widget.min, widget.max).toDouble();
    setState(() => _error = false);
    _c.text = _fmt(cl);
    _before = _c.text;
    if ((cl - widget.value).abs() > 1e-12 || v != cl) widget.onChanged(cl);
  }

  void _bump(double d) {
    final cur = _parse(_c.text) ?? widget.value;
    final v = (cur + d).clamp(widget.min, widget.max).toDouble();
    _c.text = _fmt(v);
    _c.selection = TextSelection(baseOffset: 0, extentOffset: _c.text.length);
    _before = _c.text;
    widget.onChanged(v);
  }

  @override
  Widget build(BuildContext context) {
    final field = SizedBox(
      width: widget.width,
      child: Focus(
        onKeyEvent: (n, e) {
          if (e is! KeyDownEvent && e is! KeyRepeatEvent) return KeyEventResult.ignored;
          final kb = HardwareKeyboard.instance;
          final k = kb.isShiftPressed ? 10.0 : (kb.isAltPressed ? 0.1 : 1.0);
          if (e.logicalKey == LogicalKeyboardKey.arrowUp) {
            _bump(widget.step * k);
            return KeyEventResult.handled;
          }
          if (e.logicalKey == LogicalKeyboardKey.arrowDown) {
            _bump(-widget.step * k);
            return KeyEventResult.handled;
          }
          if (e.logicalKey == LogicalKeyboardKey.escape) {
            // nothing to cancel: let the editor take the focus back
            final orig = _before.isEmpty ? _fmt(widget.value) : _before;
            if (_c.text == orig && !_error) return KeyEventResult.ignored;
            // cancel the uncommitted edit
            _c.text = _before.isEmpty ? _fmt(widget.value) : _before;
            setState(() => _error = false);
            _c.selection = TextSelection(baseOffset: 0, extentOffset: _c.text.length);
            return KeyEventResult.handled;
          }
          return KeyEventResult.ignored;
        },
        child: TextField(
          controller: _c,
          focusNode: _focus,
          textAlign: TextAlign.right,
          keyboardType: const TextInputType.numberWithOptions(decimal: true, signed: true),
          style: const TextStyle(fontFeatures: [FontFeature.tabularFigures()]),
          decoration: InputDecoration(
            labelText: widget.label,
            suffixText: widget.suffix.isEmpty ? null : widget.suffix,
            errorText: _error ? 'Invalid' : null,
            isDense: true,
            contentPadding: const EdgeInsets.symmetric(horizontal: 8, vertical: 10),
          ),
          onTap: () {
            // the first click after focusing keeps "select all"; later clicks place the cursor
            if (_selectOnTap) {
              _selectOnTap = false;
              _c.selection = TextSelection(baseOffset: 0, extentOffset: _c.text.length);
            }
          },
          onSubmitted: (_) {
            _commit();
            _focus.requestFocus();
            _c.selection = TextSelection(baseOffset: 0, extentOffset: _c.text.length);
          },
          onTapOutside: (_) {
            if (_focus.hasFocus) _focus.unfocus();
          },
        ),
      ),
    );
    return widget.tooltip == null ? field : Tooltip(message: widget.tooltip!, child: field);
  }
}


/// Slider combined with an exact number field (spec 56). Dragging and typing
/// edit the same value; the field keeps its controller while focused.
class SliderNumField extends StatelessWidget {
  const SliderNumField({
    super.key,
    required this.label,
    required this.value,
    required this.min,
    required this.max,
    required this.onChanged,
    this.suffix = '',
    this.step = 1,
    this.decimals = 0,
    this.fieldMin,
    this.fieldMax,
    this.help,
  });
  final String label;
  final double value;
  final double min, max;
  final ValueChanged<double> onChanged;
  final String suffix;
  final double step;
  final int decimals;

  /// The typed value may exceed the slider range (e.g. a 2000 MB target).
  final double? fieldMin, fieldMax;
  final String? help;

  @override
  Widget build(BuildContext context) {
    return Padding(
      padding: const EdgeInsets.symmetric(vertical: 4),
      child: Row(children: [
        SizedBox(width: 150, child: Text(label)),
        Expanded(
          child: Slider(
            value: value.clamp(min, max).toDouble(),
            min: min,
            max: max,
            label: value.toStringAsFixed(decimals),
            onChanged: (v) => onChanged(decimals == 0 ? v.roundToDouble() : double.parse(v.toStringAsFixed(decimals))),
          ),
        ),
        NumField(
          value: value,
          onChanged: onChanged,
          min: fieldMin ?? min,
          max: fieldMax ?? max,
          step: step,
          decimals: decimals,
          suffix: suffix,
          width: 120,
          tooltip: help,
        ),
      ]),
    );
  }
}

/// Titled group of controls.
class Section extends StatelessWidget {
  const Section({super.key, required this.title, required this.children, this.subtitle, this.trailing, this.initiallyExpanded = true, this.collapsible = false});
  final String title;
  final String? subtitle;
  final List<Widget> children;
  final Widget? trailing;
  final bool initiallyExpanded;
  final bool collapsible;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    if (collapsible) {
      return Card(
        child: ExpansionTile(
          title: Text(title, style: t.textTheme.titleMedium),
          subtitle: subtitle == null ? null : Text(subtitle!),
          initiallyExpanded: initiallyExpanded,
          childrenPadding: const EdgeInsets.fromLTRB(16, 0, 16, 12),
          expandedCrossAxisAlignment: CrossAxisAlignment.stretch,
          children: children,
        ),
      );
    }
    return Card(
      child: Padding(
        padding: const EdgeInsets.fromLTRB(16, 12, 16, 12),
        child: Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [
          Row(children: [
            Expanded(child: Text(title, style: t.textTheme.titleMedium)),
            if (trailing != null) trailing!,
          ]),
          if (subtitle != null) Padding(padding: const EdgeInsets.only(top: 2), child: Text(subtitle!, style: t.textTheme.bodySmall)),
          const SizedBox(height: 8),
          ...children,
        ]),
      ),
    );
  }
}

/// Labelled dropdown that never loses the current value.
class ChoiceRow<T> extends StatelessWidget {
  const ChoiceRow({super.key, required this.label, required this.value, required this.choices, required this.onChanged, this.help});
  final String label;
  final T value;
  final Map<T, String> choices;
  final ValueChanged<T> onChanged;
  final String? help;

  @override
  Widget build(BuildContext context) {
    final items = {...choices};
    if (!items.containsKey(value)) items[value] = '$value';
    return Padding(
      padding: const EdgeInsets.symmetric(vertical: 4),
      child: Row(children: [
        SizedBox(width: 150, child: Text(label)),
        Expanded(
          child: DropdownButtonFormField<T>(
            // keyed by the value: a value changed elsewhere (preset, mode
            // switch) is shown instead of the field's stale internal state
            key: ValueKey<Object?>(value),
            initialValue: value,
            isExpanded: true,
            decoration: InputDecoration(isDense: true, helperText: help, helperMaxLines: 3),
            items: [for (final e in items.entries) DropdownMenuItem(value: e.key, child: Text(e.value, overflow: TextOverflow.ellipsis))],
            onChanged: (v) {
              if (v != null) onChanged(v);
            },
          ),
        ),
      ]),
    );
  }
}

/// Text field that keeps its controller while the widget rebuilds (spec 56:
/// "do not recreate input controllers unnecessarily during active editing").
class StableTextField extends StatefulWidget {
  const StableTextField({super.key, required this.value, required this.onChanged, this.label, this.hint, this.obscure = false, this.maxLines = 1, this.enabled = true});
  final String value;
  final ValueChanged<String> onChanged;
  final String? label;
  final String? hint;
  final bool obscure;
  final int maxLines;
  final bool enabled;

  @override
  State<StableTextField> createState() => _StableTextFieldState();
}

class _StableTextFieldState extends State<StableTextField> {
  late final TextEditingController _c = TextEditingController(text: widget.value);
  final _focus = FocusNode(debugLabel: 'text-field');

  @override
  void didUpdateWidget(covariant StableTextField old) {
    super.didUpdateWidget(old);
    if (!_focus.hasFocus && widget.value != _c.text) _c.text = widget.value;
  }

  @override
  void dispose() {
    _c.dispose();
    _focus.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => TextField(
        controller: _c,
        focusNode: _focus,
        enabled: widget.enabled,
        obscureText: widget.obscure,
        maxLines: widget.obscure ? 1 : widget.maxLines,
        enableSuggestions: !widget.obscure,
        autocorrect: !widget.obscure,
        decoration: InputDecoration(labelText: widget.label, hintText: widget.hint, isDense: true),
        onChanged: widget.onChanged,
        onTapOutside: (_) {
          if (_focus.hasFocus) _focus.unfocus();
        },
      );
}

/// Progress of a running job with stage, ETA and a cancel button.
class JobProgressView extends StatelessWidget {
  const JobProgressView({super.key, required this.fraction, required this.stage, this.eta, this.onCancel});
  final double fraction;
  final String stage;
  final double? eta;
  final VoidCallback? onCancel;

  @override
  Widget build(BuildContext context) {
    return Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [
      Row(children: [
        Expanded(child: Text(stage.isEmpty ? 'Working...' : stage)),
        Text('${(fraction * 100).clamp(0, 100).toStringAsFixed(0)} %'),
        if (eta != null) Padding(padding: const EdgeInsets.only(left: 12), child: Text('about ${formatSpan(eta)} left')),
        if (onCancel != null) Padding(padding: const EdgeInsets.only(left: 8), child: TextButton(onPressed: onCancel, child: const Text('Cancel'))),
      ]),
      const SizedBox(height: 6),
      LinearProgressIndicator(value: fraction <= 0 ? null : fraction.clamp(0, 1).toDouble(), semanticsLabel: 'Progress'),
    ]);
  }
}

/// Coloured message box (info / success / warning / error).
enum Tone { info, success, warning, error }

class MessageBox extends StatelessWidget {
  const MessageBox(this.text, {super.key, this.tone = Tone.info, this.title, this.actions = const []});
  final String text;
  final String? title;
  final Tone tone;
  final List<Widget> actions;

  @override
  Widget build(BuildContext context) {
    final cs = Theme.of(context).colorScheme;
    final (bg, fg, icon) = switch (tone) {
      Tone.info => (cs.secondaryContainer, cs.onSecondaryContainer, Icons.info_outline),
      Tone.success => (cs.tertiaryContainer, cs.onTertiaryContainer, Icons.check_circle_outline),
      Tone.warning => (cs.surfaceContainerHighest, cs.onSurface, Icons.warning_amber_rounded),
      Tone.error => (cs.errorContainer, cs.onErrorContainer, Icons.error_outline),
    };
    return Container(
      margin: const EdgeInsets.symmetric(vertical: 6),
      padding: const EdgeInsets.all(12),
      decoration: BoxDecoration(color: bg, borderRadius: BorderRadius.circular(10)),
      child: Row(crossAxisAlignment: CrossAxisAlignment.start, children: [
        Icon(icon, color: fg),
        const SizedBox(width: 10),
        Expanded(
          child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
            if (title != null) Text(title!, style: TextStyle(color: fg, fontWeight: FontWeight.w600)),
            SelectableText(text, style: TextStyle(color: fg)),
            if (actions.isNotEmpty) Padding(padding: const EdgeInsets.only(top: 6), child: Wrap(spacing: 8, runSpacing: 4, children: actions)),
          ]),
        ),
      ]),
    );
  }
}

/// Two-column key / value table (selectable, copyable).
class KeyValueTable extends StatelessWidget {
  const KeyValueTable(this.rows, {super.key, this.keyWidth = 170});
  final List<(String, String)> rows;
  final double keyWidth;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context).textTheme;
    return Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [
      for (final (k, v) in rows)
        Padding(
          padding: const EdgeInsets.symmetric(vertical: 2),
          child: Row(crossAxisAlignment: CrossAxisAlignment.start, children: [
            SizedBox(width: keyWidth, child: Text(k, style: t.bodySmall)),
            Expanded(child: SelectableText(v)),
          ]),
        ),
    ]);
  }
}

Future<bool> confirm(BuildContext context, String title, String message, {String ok = 'OK', bool destructive = false}) async {
  final r = await showDialog<bool>(
    context: context,
    builder: (c) => AlertDialog(
      title: Text(title),
      content: SingleChildScrollView(child: Text(message)),
      actions: [
        TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Cancel')),
        FilledButton(
          style: destructive ? FilledButton.styleFrom(backgroundColor: Theme.of(c).colorScheme.error) : null,
          onPressed: () => Navigator.pop(c, true),
          child: Text(ok),
        ),
      ],
    ),
  );
  return r ?? false;
}

void toast(BuildContext context, String msg, {bool error = false}) {
  final m = ScaffoldMessenger.maybeOf(context);
  if (m == null) return;
  m
    ..hideCurrentSnackBar()
    ..showSnackBar(SnackBar(
      content: Text(msg),
      backgroundColor: error ? Theme.of(context).colorScheme.error : null,
      behavior: SnackBarBehavior.floating,
    ));
}

/// Copies text to the clipboard and confirms it.
Future<void> copyText(BuildContext context, String text, {String what = 'Copied'}) async {
  await Clipboard.setData(ClipboardData(text: text));
  if (context.mounted) toast(context, '$what to the clipboard');
}
