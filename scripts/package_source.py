#!/usr/bin/env python3
"""Creates JPVMediaToolkit_v1.0.0_source.zip with the single root folder
JPVMediaToolkit_v1.0.0/. Excludes caches and build outputs (.dart_tool, build,
dist, third_party downloads, IDE folders, *.part) and refuses to package files
that look like secrets (keystores, key.properties, .env).
Usage: python3 scripts/package_source.py <output.zip>"""
import os, sys, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOP = 'JPVMediaToolkit_v1.0.0'
SKIP_DIRS = {'.dart_tool', 'build', 'dist', '.idea', '.vscode', '.gradle', '__pycache__', '.git', 'third_party_downloads', 'ffmpeg-win64', '.cxx', 'ephemeral'}
SKIP_SUFFIX = ('.part', '.pyc', '.o', '.so', '.dll', '.a', '.class', '.iml', '.tmp', '.bak', '.log~')
SECRETS = ('key.properties', '.env', 'release.jks', '.keystore', '.jks', 'local.properties', 'google-services.json')

def main(out):
    n = 0
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for d, dirs, files in os.walk(ROOT):
            rel = os.path.relpath(d, ROOT)
            dirs[:] = sorted(x for x in dirs if x not in SKIP_DIRS and not (rel == '.' and x == 'third_party'))
            for f in sorted(files):
                p = os.path.join(d, f)
                r = os.path.normpath(os.path.join(rel, f))
                if f.endswith(SKIP_SUFFIX) or f in ('pubspec.lock', '.packages', '.flutter-plugins', '.flutter-plugins-dependencies'):
                    continue
                if any(f == s or f.endswith(s) for s in SECRETS):
                    sys.exit(f'refusing to package a possible secret: {r}')
                if os.path.abspath(p) == os.path.abspath(out):
                    continue
                z.write(p, f'{TOP}/{r}')
                n += 1
    print(f'{out}: {n} files')

if __name__ == '__main__':
    main(sys.argv[1] if len(sys.argv) > 1 else 'JPVMediaToolkit_v1.0.0_source.zip')
