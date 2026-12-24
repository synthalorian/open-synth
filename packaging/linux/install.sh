#!/usr/bin/env bash
# Open Synth installer for Linux (per-user, no root needed).
#   ./install.sh              VST3 -> ~/.vst3, CLAP -> ~/.clap,
#                             standalone -> ~/.local/opt/open-synth (+ launcher),
#                             samples, once for all three -> ~/.local/share/opensynth/samples
#   ./install.sh --uninstall  removes the files this script installed, nothing else
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
VST3_DIR="${VST3_DIR:-$HOME/.vst3}"
CLAP_DIR="${CLAP_DIR:-$HOME/.clap}"
APP_DIR="${APP_DIR:-$HOME/.local/opt/open-synth}"
BIN_DIR="$HOME/.local/bin"
DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
DESKTOP_DIR="$DATA_HOME/applications"
ICON_DIR="$DATA_HOME/icons/hicolor/512x512/apps"
SHARE_DIR="$DATA_HOME/opensynth"
SAMPLES_DIR="$SHARE_DIR/samples"
RECORD="$SHARE_DIR/installed-files.txt"   # one absolute path per line

# Remove empty folders from the bottom up; a folder with anything in it stays.
prune() { if [[ -d "$1" ]]; then find "$1" -depth -type d -empty -delete; fi; }

remove_recorded() {
  [[ -f "$RECORD" ]] || return 0
  local path
  while IFS= read -r path; do
    if [[ "$path" == /* && ( -f "$path" || -L "$path" ) ]]; then
      rm -f -- "$path"
      rmdir -p --ignore-fail-on-non-empty -- "$(dirname "$path")" 2>/dev/null || true
    fi
  done < "$RECORD"
  rm -f -- "$RECORD"
}

# Up to 2.3.0 every format had its own copy of the samples and nothing was
# recorded. Such a copy goes only file by file, where it equals the one in
# this package: ~/.clap/samples may hold another product's files as well.
remove_old_samples() {
  local old="$1" file
  [[ -d "$old" && -d "$HERE/samples" ]] || return 0
  while IFS= read -r -d '' file; do
    if cmp -s -- "$HERE/samples/$file" "$old/$file"; then rm -f -- "$old/$file"; fi
  done < <(cd "$HERE/samples" && find . -type f -print0)
  prune "$old"
  if [[ -d "$old" ]]; then echo "Left in place, not from this package: $old"; fi
}

remove_old_install() {
  remove_old_samples "$CLAP_DIR/samples"
  remove_old_samples "$APP_DIR/samples"
}

if [[ "${1:-}" == "--uninstall" ]]; then
  remove_recorded
  remove_old_install
  # These names are Open Synth's own (installs without a record).
  rm -rf -- "$VST3_DIR/Open Synth.vst3"
  rm -f -- "$CLAP_DIR/Open Synth.clap" "$APP_DIR/Open Synth"
  if [[ -L "$BIN_DIR/open-synth" && ! -e "$BIN_DIR/open-synth" ]]; then rm -f -- "$BIN_DIR/open-synth"; fi
  if grep -qsF "Exec=\"$APP_DIR/Open Synth\"" "$DESKTOP_DIR/open-synth.desktop"; then
    rm -f -- "$DESKTOP_DIR/open-synth.desktop" "$ICON_DIR/open-synth.png"
  fi
  prune "$APP_DIR"
  prune "$SHARE_DIR"
  echo "Open Synth uninstalled. Your presets in ~/.config/open-synth are kept."
  exit 0
elif [[ $# -gt 0 ]]; then
  echo "usage: $0 [--uninstall]" >&2
  exit 2
fi

for part in "VST3/Open Synth.vst3" "CLAP/Open Synth.clap" "Standalone/Open Synth"; do
  [[ -e "$HERE/$part" ]] || { echo "error: $HERE/$part is missing, extract the whole archive" >&2; exit 1; }
done

remove_recorded
remove_old_install
rm -rf -- "$VST3_DIR/Open Synth.vst3"
mkdir -p "$SHARE_DIR"
: > "$RECORD"

# put <source file> <target file>: recorded before it is copied, so that an
# interrupted install can be removed as well.
put() {
  mkdir -p "$(dirname "$2")"
  printf '%s\n' "$2" >> "$RECORD"
  cp -f -- "$1" "$2"
}
put_tree() {
  local file
  while IFS= read -r -d '' file; do put "$1/${file#./}" "$2/${file#./}"; done < <(cd "$1" && find . -type f -print0)
}

echo "Installing VST3 -> $VST3_DIR"
put_tree "$HERE/VST3/Open Synth.vst3" "$VST3_DIR/Open Synth.vst3"
echo "Installing CLAP -> $CLAP_DIR"
put "$HERE/CLAP/Open Synth.clap" "$CLAP_DIR/Open Synth.clap"
echo "Installing standalone -> $APP_DIR"
put "$HERE/Standalone/Open Synth" "$APP_DIR/Open Synth"
if [[ -d "$HERE/samples" ]]; then
  echo "Installing samples -> $SAMPLES_DIR"
  put_tree "$HERE/samples" "$SAMPLES_DIR"
fi

mkdir -p "$BIN_DIR" "$DESKTOP_DIR"
if [[ -e "$BIN_DIR/open-synth" && ! -L "$BIN_DIR/open-synth" ]]; then
  echo "Kept your own $BIN_DIR/open-synth; start the app with \"$APP_DIR/Open Synth\""
else
  printf '%s\n' "$BIN_DIR/open-synth" >> "$RECORD"
  ln -sfn "$APP_DIR/Open Synth" "$BIN_DIR/open-synth"
fi
if [[ -f "$HERE/open-synth.png" ]]; then put "$HERE/open-synth.png" "$ICON_DIR/open-synth.png"; fi
printf '%s\n' "$DESKTOP_DIR/open-synth.desktop" >> "$RECORD"
cat > "$DESKTOP_DIR/open-synth.desktop" <<DESK
[Desktop Entry]
Type=Application
Name=Open Synth
Comment=Open-source synthesizer
Exec="$APP_DIR/Open Synth"
Icon=open-synth
Categories=AudioVideo;Audio;Music;
DESK
echo "Done. Rescan plugins in your DAW; run 'open-synth' for the standalone."
