#!/usr/bin/env bash
# package.sh <artifact name>: put the command line tools, FMOD Diff and the LU Audio Editor,
# with the Qt they need, in one archive. Run from the repository root after a Release build in build/,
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
    app_image() {  # program, name in packaging/, AppImage
        rm -rf build/AppDir
        OUTPUT="$PWD/dist/$3" build/linuxdeploy/linuxdeploy-x86_64.AppImage --appdir build/AppDir \
            -e "build/$1" -d "packaging/$2.desktop" -i "packaging/$2.png" --custom-apprun packaging/AppRun --plugin qt --output appimage
        QT_QPA_PLATFORM=offscreen timeout 60 "dist/$3" --check
    }
    app_image fmod_diff_app fmod-diff FMOD_Diff.AppImage
    app_image audio_editor audio-editor LU_Audio_Editor.AppImage
    tar -czf "$name.tar.gz" -C dist .
    ;;
Darwin)
    for t in $tools; do cp "build/$t" dist/; done
    mac_app() {  # program, name of the app
        cp -R "build/$1.app" "dist/$2.app"
        macdeployqt "dist/$2.app" -verbose=1
        codesign --force --deep --sign - "dist/$2.app"   # Apple silicon runs signed code only
        "dist/$2.app/Contents/MacOS/$1" --check
    }
    mac_app fmod_diff_app "FMOD Diff"
    mac_app audio_editor "LU Audio Editor"
    tar -czf "$name.tar.gz" -C dist .
    ;;
*)  # Windows, in Git Bash
    for t in $tools fmod_diff_app audio_editor; do cp "build/Release/$t.exe" dist/; done
    windeployqt --release --no-translations dist/fmod_diff_app.exe dist/audio_editor.exe
    # Microsoft's C++ runtime, which not every PC has
    VS=$("/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products '*' -property installationPath)
    CRT=$(ls -d "$(cygpath "$VS")"/VC/Redist/MSVC/*/x64/Microsoft.VC*.CRT | sort -V | tail -1)
    cp "$CRT"/{msvcp140,vcruntime140,vcruntime140_1}.dll dist/
    for t in fmod_diff_app audio_editor; do PATH=/usr/bin:/c/Windows/System32 "dist/$t.exe" --check; done
    7z a "$name.zip" ./dist/*
    ;;
esac
