/// Identity of the application (shown on the About page, in reports and in
/// the Windows / Android package metadata).
abstract final class AppInfo {
  static const name = 'JPV Media Toolkit';
  static const version = '1.0.0';
  static const developer = 'Jose Prince Varghese';
  static const company = 'JPV Apps';
  static const website = 'https://jpvapps.com';
  static const androidApplicationId = 'com.jpvapps.mediatoolkit';
  static const copyright = 'Copyright © 2026 Jose Prince Varghese / JPV Apps, for original components to the extent owned by the project owner.';
  static const purpose = 'Professional multimedia conversion, inspection, repair and recovery made simple.';
  static const description =
      'JPV Media Toolkit converts, compresses, inspects and repairs video and audio files on your own device. '
      'It works completely offline: your files are never uploaded, and the originals are never changed.';
  static const privacyStatement =
      'JPV Media Toolkit processes every file locally on this device. It has no ads, no subscriptions, no account, '
      'no online activation and no telemetry. Files, previews, keys and passwords are never sent anywhere - not to AI '
      'services, cloud storage, repair servers, diagnostics services or online converters. Original files are only '
      'read: every result is written to a new file.';
}
