#!/usr/bin/env bash
# Lay out the Linux release folder from a build, with the samples in it once.
#   stage.sh <build>/OpenSynth_artefacts/Release <new folder>
set -euo pipefail
ART="$1"; STAGE="$2"
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
[[ ! -e "$STAGE" ]] || { echo "error: $STAGE exists already" >&2; exit 1; }
mkdir -p "$STAGE/CLAP" "$STAGE/Standalone"
# The build keeps a copy of the samples beside every binary: leave those out.
(cd "$ART" && find "VST3/Open Synth.vst3" -name samples -prune -o -type f -print0) |
  while IFS= read -r -d '' file; do
    mkdir -p "$STAGE/$(dirname "$file")"
    cp -- "$ART/$file" "$STAGE/$file"
  done
cp "$ART/CLAP/Open Synth.clap" "$STAGE/CLAP/"
cp "$ART/Standalone/Open Synth" "$STAGE/Standalone/"
if [[ -d "$ART/Standalone/samples" ]]; then cp -R "$ART/Standalone/samples" "$STAGE/samples"; fi
cp "$REPO/packaging/linux/install.sh" "$REPO/LICENSE" "$STAGE/"
cp "$REPO/assets/icon_512.png" "$STAGE/open-synth.png"
