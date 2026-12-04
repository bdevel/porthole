#!/bin/bash
# Stores a Gemini API key in an example's sdkconfig (which git ignores). With
# a key, the Watcher talks to Gemini itself, with no computer in between.
#
#   tools/set-gemini.sh examples/speech_recognize
#
# Get a key at https://aistudio.google.com/apikey. It is built into the
# firmware, so anyone with the Watcher and a USB cable could read it out.
set -euo pipefail

dir="${1:?usage: set-gemini.sh <example dir>}"
cfg="$dir/sdkconfig"
[ -f "$cfg" ] || { echo "No $cfg yet. Run 'make build' once first."; exit 1; }

read -r -s -p "Gemini API key (hidden, empty to remove it): " key
echo
case "$key" in
    *[!A-Za-z0-9_-]*) echo "That does not look like a Gemini key."; exit 1 ;;
esac

grep -v -E "^(# )?CONFIG_WATCHER_GEMINI_KEY[= ]" "$cfg" > "$cfg.tmp" || true
printf 'CONFIG_WATCHER_GEMINI_KEY="%s"\n' "$key" >> "$cfg.tmp"
mv "$cfg.tmp" "$cfg"
chmod 600 "$cfg"

if [ -n "$key" ]; then
    echo "Saved to $cfg (ignored by git). Now run 'make flash'."
else
    echo "Removed the key. Now run 'make flash'."
fi
