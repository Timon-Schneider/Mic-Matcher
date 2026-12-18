#!/usr/bin/env bash
# Installs Mic Matcher into your user's plugin folders (macOS and Linux; on Windows use install-vst3.ps1).
#
#   tools/install.sh              copy the plugins from the Release build (build/)
#   tools/install.sh --link       symlink them instead: every rebuild is picked up without reinstalling
#   ./install.sh                  in an unpacked release download: installs the plugins next to it
#                                 (on macOS also the Standalone app, into Applications)
#   tools/install.sh --uninstall  remove them again
#
# Options: --from DIR      install from DIR instead of the build folder
#          --config NAME   build configuration (default Release)
#          --build DIR     build folder (default build)
#          --vst3-dir DIR  VST3 destination (default ~/Library/Audio/Plug-Ins/VST3 or ~/.vst3)
#          --au-dir DIR    Audio Unit destination, macOS only (default ~/Library/Audio/Plug-Ins/Components)
#          --app-dir DIR   Standalone app destination, macOS only (default /Applications, else ~/Applications)
#
# Restart (or rescan in) your DAW afterwards.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/.." && pwd)"
config=Release
build="$root/build"
from=""
link=0
uninstall=0

case "$(uname -s)" in
    Darwin) os=mac;   vst3_dir="$HOME/Library/Audio/Plug-Ins/VST3"; au_dir="$HOME/Library/Audio/Plug-Ins/Components" ;;
    Linux)  os=linux; vst3_dir="$HOME/.vst3"; au_dir="" ;;
    *) echo "Unsupported system $(uname -s). On Windows use tools/install-vst3.ps1." >&2; exit 1 ;;
esac

usage() { sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'; }

while [ $# -gt 0 ]; do
    case "$1" in
        --link)      link=1 ;;
        --uninstall) uninstall=1 ;;
        --from)      from="${2:?--from needs a folder}"; shift ;;
        --config)    config="${2:?--config needs a name}"; shift ;;
        --build)     build="${2:?--build needs a folder}"; shift ;;
        --vst3-dir)  vst3_dir="${2:?--vst3-dir needs a folder}"; shift ;;
        --au-dir)    au_dir="${2:?--au-dir needs a folder}"; shift ;;
        --app-dir)   app_dir="${2:?--app-dir needs a folder}"; shift ;;
        -h|--help)   usage; exit 0 ;;
        *) echo "Unknown option: $1" >&2; usage >&2; exit 1 ;;
    esac
    shift
done

vst3_name="Mic Matcher.vst3"
au_name="Mic Matcher.component"
app_name="Mic Matcher.app"
if [ "$os" = mac ] && [ -z "${app_dir:-}" ]; then
    if [ -w /Applications ]; then app_dir=/Applications; else app_dir="$HOME/Applications"; fi
fi

refresh_au() {
    # make macOS rescan Audio Units
    if [ "$os" = mac ]; then killall -9 AudioComponentRegistrar 2>/dev/null || true; fi
}

if [ $uninstall -eq 1 ]; then
    for p in "$vst3_dir/$vst3_name" ${au_dir:+"$au_dir/$au_name"} ${app_dir:+"$app_dir/$app_name"}; do
        if [ -L "$p" ] || [ -e "$p" ]; then rm -rf "$p"; echo "removed $p"; fi
    done
    refresh_au
    exit 0
fi

# where the plugins come from: --from, the folder of this script (release download), or the build
if [ -z "$from" ] && [ -d "$here/$vst3_name" ]; then
    from="$here"
fi
if [ -n "$from" ]; then
    src_vst3="$from/$vst3_name"
    src_au="$from/$au_name"
else
    src_vst3="$build/MicMatcher_artefacts/$config/VST3/$vst3_name"
    src_au="$build/MicMatcher_artefacts/$config/AU/$au_name"
fi

if [ ! -d "$src_vst3" ]; then
    echo "No plugin found at $src_vst3" >&2
    echo "Build it first:  cmake -S . -B build -DCMAKE_BUILD_TYPE=$config && cmake --build build --config $config" >&2
    exit 1
fi

install_bundle() { # source bundle, destination folder
    local src dest
    src="$(cd "$1" && pwd)"
    dest="$2/$(basename "$src")"
    mkdir -p "$2"
    if [ -L "$dest" ] || [ -e "$dest" ]; then rm -rf "$dest"; fi # an old copy or link, never the build itself
    if [ $link -eq 1 ]; then
        ln -s "$src" "$dest"
        echo "linked $dest -> $src"
    else
        cp -R "$src" "$dest"
        # downloads are quarantined by macOS, which would block the plugin from loading
        if [ "$os" = mac ]; then xattr -dr com.apple.quarantine "$dest" 2>/dev/null || true; fi
        echo "copied to $dest"
    fi
}

install_bundle "$src_vst3" "$vst3_dir"
if [ "$os" = mac ]; then
    if [ -d "$src_au" ]; then
        install_bundle "$src_au" "$au_dir"
        refresh_au
    else
        echo "(no Audio Unit found at $src_au, skipped)"
    fi
    # the Standalone app, from a release download (a build folder's app runs where it is)
    if [ -n "$from" ] && [ -d "$from/$app_name" ]; then
        install_bundle "$from/$app_name" "$app_dir"
    fi
fi
echo "Done. Restart or rescan your DAW."
