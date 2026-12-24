#!/usr/bin/env bash
# package.sh <artifact name>: put the command line tools and the FMOD Diff app, with the Qt
# it needs, in one archive. Run from the repository root after a Release build in build/,
# with Qt's tools (windeployqt, macdeployqt, qmake) on PATH.
set -euo pipefail
name=$1
tools="fsb_extract fev_downgrade fdp_export fmod_extract fsb_splice ndaudio_dump fmod_diff"
rm -rf dist && mkdir dist
cp LICENSE THIRD_PARTY_NOTICES dist/
echo "Source code: https://github.com/${GITHUB_REPOSITORY:-LU-Rebuilt/audio-tools}/tree/${GITHUB_SHA:-main}" > dist/SOURCE.txt

case "$(uname -s)" in
Linux)
    for t in $tools; do cp "build/$t" dist/; done
    base=https://github.com/linuxdeploy
    mkdir -p build/linuxdeploy
    for f in linuxdeploy linuxdeploy-plugin-qt; do
        [ -x "build/linuxdeploy/$f-x86_64.AppImage" ] && continue
        curl -fsSL -o "build/linuxdeploy/$f-x86_64.AppImage" "$base/$f/releases/download/continuous/$f-x86_64.AppImage"
        chmod +x "build/linuxdeploy/$f-x86_64.AppImage"
    done
    QMAKE=$(command -v qmake6 || command -v qmake); export QMAKE
    export APPIMAGE_EXTRACT_AND_RUN=1   # no FUSE needed
    export NO_STRIP=1   # its strip is too old for some systems' libraries
    export EXTRA_PLATFORM_PLUGINS=libqoffscreen.so
    rm -rf build/AppDir
    OUTPUT="$PWD/dist/FMOD_Diff.AppImage" build/linuxdeploy/linuxdeploy-x86_64.AppImage --appdir build/AppDir \
        -e build/fmod_diff_app -d packaging/fmod-diff.desktop -i packaging/fmod-diff.png --custom-apprun packaging/AppRun --plugin qt --output appimage
    QT_QPA_PLATFORM=offscreen timeout 60 dist/FMOD_Diff.AppImage --check
    tar -czf "$name.tar.gz" -C dist .
    ;;
Darwin)
    for t in $tools; do cp "build/$t" dist/; done
    cp -R build/fmod_diff_app.app "dist/FMOD Diff.app"
    macdeployqt "dist/FMOD Diff.app" -verbose=1
    codesign --force --deep --sign - "dist/FMOD Diff.app"   # Apple silicon runs signed code only
    "dist/FMOD Diff.app/Contents/MacOS/fmod_diff_app" --check
    tar -czf "$name.tar.gz" -C dist .
    ;;
*)  # Windows, in Git Bash
    for t in $tools fmod_diff_app; do cp "build/Release/$t.exe" dist/; done
    windeployqt --release --no-translations dist/fmod_diff_app.exe
    # Microsoft's C++ runtime, which not every PC has
    VS=$("/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products '*' -property installationPath)
    CRT=$(ls -d "$(cygpath "$VS")"/VC/Redist/MSVC/*/x64/Microsoft.VC*.CRT | sort -V | tail -1)
    cp "$CRT"/{msvcp140,vcruntime140,vcruntime140_1}.dll dist/
    PATH=/usr/bin:/c/Windows/System32 dist/fmod_diff_app.exe --check
    7z a "$name.zip" ./dist/*
    ;;
esac
