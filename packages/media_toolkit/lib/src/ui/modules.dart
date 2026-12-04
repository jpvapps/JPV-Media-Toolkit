// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

/// Dashboard modules (spec 4), in display order.
enum ToolModule {
  videoConverter('Video Converter', 'Change format, codec, resolution or frame rate', Icons.movie_filter_outlined),
  audioConverter('Audio Converter', 'MP3, AAC, FLAC, WAV, Opus and more', Icons.music_note_outlined),
  videoCompressor('Video Compressor', 'Make videos smaller - to an exact size if needed', Icons.compress),
  audioCompressor('Audio Compressor', 'Smaller music, voice and podcast files', Icons.graphic_eq),
  batch('Batch Processing', 'Process many files in one queue', Icons.playlist_play),
  extractAudio('Extract Audio', 'Take the music or sound out of a video', Icons.audio_file_outlined),
  inspector('Media Inspector', 'What is inside a file - even with a wrong or missing extension', Icons.manage_search),
  decoder('Video Decoder', 'Try to decode files ordinary players cannot open', Icons.memory),
  repair('Media Repair', 'Fix videos and recordings that will not play', Icons.healing_outlined),
  recovery('Media Recovery', 'Save the readable parts of damaged media', Icons.restore_page_outlined),
  encrypted('Encrypted File Inspector', 'Investigate protected or unknown files (e.g. phone safe folders)', Icons.lock_outline),
  metadata('Metadata Editor', 'Title, artist, artwork, dates; remove private data', Icons.edit_note),
  player('Player and Preview', 'Play and step through media without changing it', Icons.play_circle_outline),
  history('Processing History', 'What was done, when, and where the results are', Icons.history),
  settings('Settings', 'Preferences, hardware acceleration, diagnostics, about', Icons.settings_outlined);

  const ToolModule(this.title, this.description, this.icon);
  final String title;
  final String description;
  final IconData icon;

  /// Modules that accept dropped / shared files directly.
  bool get acceptsFiles => this != ToolModule.history && this != ToolModule.settings;
}

/// Simple Mode tasks (spec 5): plain-language entry points.
class SimpleTask {
  const SimpleTask(this.label, this.icon, this.module, {this.preset});
  final String label;
  final IconData icon;
  final ToolModule module;

  /// Preset id preselected in the module.
  final String? preset;
}

const simpleTasks = [
  SimpleTask('Make this video smaller', Icons.compress, ToolModule.videoCompressor),
  SimpleTask('Convert this video to MP4', Icons.movie_outlined, ToolModule.videoConverter, preset: 'compatible'),
  SimpleTask('Convert this music to MP3', Icons.music_note, ToolModule.audioConverter, preset: 'audio_standard'),
  SimpleTask('Fix a video that will not play', Icons.healing, ToolModule.repair),
  SimpleTask('Identify this unknown file', Icons.help_outline, ToolModule.inspector),
  SimpleTask('Extract music from a video', Icons.audio_file, ToolModule.extractAudio),
  SimpleTask('Recover a damaged recording', Icons.restore, ToolModule.recovery),
];
