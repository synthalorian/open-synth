#!/usr/bin/env bash
# Install, upgrade and uninstall in a throwaway home, with stand-in binaries.
# Checks that the samples land once and that foreign files survive.
set -euo pipefail
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
T="$(mktemp -d)"; trap 'rm -rf -- "$T"' EXIT
export HOME="$T/home dir"; unset XDG_DATA_HOME VST3_DIR CLAP_DIR APP_DIR
fail() { echo "FAIL: $*"; exit 1; }
snapshot() { (cd "$HOME" && find . \( -type f -o -type l \) | sort); }

art="$T/art"; so="VST3/Open Synth.vst3/Contents/x86_64-linux"
mkdir -p "$art/$so" "$art/CLAP" "$art/Standalone"
echo vst > "$art/$so/Open Synth.so"; echo clap > "$art/CLAP/Open Synth.clap"; echo app > "$art/Standalone/Open Synth"
for d in "$art/$so" "$art/CLAP" "$art/Standalone"; do
  mkdir -p "$d/samples/manifests" "$d/samples/pi ano"; echo m > "$d/samples/manifests/p.json"; echo w > "$d/samples/pi ano/a.wav"
done
"$REPO/packaging/linux/stage.sh" "$art" "$T/pkg"
[[ "$(find "$T/pkg" -name a.wav | wc -l)" == 1 ]] || fail "the package must hold the samples once"

# someone else's files, in every folder the installer touches
mkdir -p "$HOME/.clap/samples/other" "$HOME/.vst3" "$HOME/.local/share/opensynth/samples" "$HOME/.local/opt/open-synth" "$HOME/.config/open-synth/presets"
for f in .clap/samples/other/x.wav .clap/Other.clap .vst3/other .local/share/opensynth/samples/mine.wav .local/opt/open-synth/notes.txt .config/open-synth/presets/user_presets.json; do echo mine > "$HOME/$f"; done
before="$(snapshot)"

# a 2.3.0 install: copies beside the CLAP and the app, no record
cp -R "$art/CLAP/." "$HOME/.clap/"; cp -R "$art/VST3/." "$HOME/.vst3/"; cp -R "$art/Standalone/." "$HOME/.local/opt/open-synth/"
"$T/pkg/install.sh" > /dev/null
[[ "$(find "$HOME" -name a.wav)" == "$HOME/.local/share/opensynth/samples/pi ano/a.wav" ]] || fail "samples must be installed once"
[[ "$("$HOME/.local/bin/open-synth" 2>/dev/null || cat "$HOME/.local/bin/open-synth")" == app ]] || fail "launcher"
"$T/pkg/install.sh" > /dev/null   # again, over itself
"$T/pkg/install.sh" --uninstall > /dev/null
[[ "$(snapshot)" == "$before" ]] || { diff <(echo "$before") <(snapshot); fail "uninstall must leave exactly what was there before"; }

# uninstalling a 2.3.0 install directly
cp -R "$art/CLAP/." "$HOME/.clap/"; cp -R "$art/VST3/." "$HOME/.vst3/"; cp -R "$art/Standalone/." "$HOME/.local/opt/open-synth/"
"$T/pkg/install.sh" --uninstall > /dev/null
[[ "$(snapshot)" == "$before" ]] || { diff <(echo "$before") <(snapshot); fail "uninstalling 2.3.0"; }

# an own launcher script is not replaced or removed
mkdir -p "$HOME/.local/bin"; echo own > "$HOME/.local/bin/open-synth"
"$T/pkg/install.sh" > /dev/null; "$T/pkg/install.sh" --uninstall > /dev/null
[[ "$(cat "$HOME/.local/bin/open-synth")" == own ]] || fail "own launcher"
echo "linux_installer_test: OK"
