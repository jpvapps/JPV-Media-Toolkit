# Third-party licences

JPV Media Toolkit 1.0.0 — Copyright © 2026 Jose Prince Varghese / JPV Apps, for original components to the extent owned by the project owner.

The application includes the third-party components below. Their copyright and licence notices are preserved. The full texts of the longer licences are in [`docs/licenses/`](licenses/) (for OpenH264, dav1d, libvpx, Opus and LAME these are the Debian copyright files of the respective projects, which contain the upstream licence texts; the licence terms are the same for the versions built here) and are shipped with the app; Flutter and Dart package licences are also shown in the app (About → *Show all licences*).

## FFmpeg — LGPL-2.1-or-later
FFmpeg 8.0, https://ffmpeg.org — Copyright (c) the FFmpeg developers. Licensed under the GNU Lesser General Public License, version 2.1 or (at your option) any later version. Used as unmodified shared libraries that you may replace. Full text: [licenses/FFmpeg-LGPL-2.1.txt](licenses/FFmpeg-LGPL-2.1.txt). Source: https://github.com/FFmpeg/FFmpeg/tree/n8.0.

## LAME — LGPL-2.0-or-later
LAME 3.100 MP3 encoder, https://lame.sourceforge.io — linked into the LGPL FFmpeg libraries. Licence and copyright: [licenses/mp3lame-copyright.txt](licenses/mp3lame-copyright.txt).

## OpenH264 — BSD-2-Clause
Copyright 2004-2013, 2022, Cisco Systems, and contributors listed in [licenses/openh264-copyright.txt](licenses/openh264-copyright.txt).

## dav1d — BSD-2-Clause
Copyright 2018-2024, VideoLAN and dav1d authors, and contributors listed in [licenses/dav1d-copyright.txt](licenses/dav1d-copyright.txt).

## libvpx — BSD-3-Clause
Copyright (c) 2010-2023, The WebM Project authors, and contributors listed in [licenses/libvpx-copyright.txt](licenses/libvpx-copyright.txt).

## Opus — BSD-3-Clause
Copyright 2001-2023, Xiph.Org, and contributors listed in [licenses/opus-copyright.txt](licenses/opus-copyright.txt).

## Windows FFmpeg build (BtbN/FFmpeg-Builds, LGPL variant)
The Windows DLLs come from https://github.com/BtbN/FFmpeg-Builds (LGPL shared variant). The libraries contained in that build and their licence files are copied into the app's `licenses` folder at build time (`ffmpeg-buildconf.txt` lists them).

## miniaudio — public domain (Unlicense) or MIT No Attribution
```
This software is available as a choice of the following licenses. Choose
whichever you prefer.

===============================================================================
ALTERNATIVE 1 - Public Domain (www.unlicense.org)
===============================================================================
This is free and unencumbered software released into the public domain.

Anyone is free to copy, modify, publish, use, compile, sell, or distribute this
software, either in source code form or as a compiled binary, for any purpose,
commercial or non-commercial, and by any means.

In jurisdictions that recognize copyright laws, the author or authors of this
software dedicate any and all copyright interest in the software to the public
domain. We make this dedication for the benefit of the public at large and to
the detriment of our heirs and successors. We intend this dedication to be an
overt act of relinquishment in perpetuity of all present and future rights to
this software under copyright law.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

For more information, please refer to <http://unlicense.org/>

===============================================================================
ALTERNATIVE 2 - MIT No Attribution
===============================================================================
Copyright 2025 David Reid

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Signalsmith Stretch — MIT
```
MIT License

Copyright (c) 2022 Geraint Luff / Signalsmith Audio Ltd.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## nlohmann/json — MIT
```
MIT License

Copyright (c) 2013-2025 Niels Lohmann

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Flutter, Dart and Dart packages — BSD-3-Clause
Flutter (https://flutter.dev) and Dart (https://dart.dev): Copyright 2014 The Flutter Authors / Copyright 2012 the Dart project authors. Packages: ffi, file_selector, path_provider, plugin_platform_interface, cross_file (Copyright the Dart / Flutter project authors). All BSD-3-Clause; full texts are included in the app by Flutter's licence registry.

## Microsoft Visual C++ Redistributable (Windows)
The files vcruntime140.dll, vcruntime140_1.dll and msvcp140.dll are distributed under the Microsoft Visual Studio redistributable licence terms (app-local deployment of the files listed in redist.txt).
