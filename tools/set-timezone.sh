#!/bin/bash
# Gives the Watcher this computer's time zone, including its daylight saving
# rule, by writing it to an example's sdkconfig (which git ignores).
#
#   tools/set-timezone.sh examples/speech_recognize
set -euo pipefail

cfg="${1:?usage: set-timezone.sh <example dir>}/sdkconfig"
[ -f "$cfg" ] || { echo "No $cfg yet. Run 'make build' once first."; exit 1; }

tz=$(tail -n 1 /etc/localtime)  # time zone files end with their rule as text
case "$tz" in
    *[!A-Za-z0-9,./:\<\>+-]* | "") echo "Could not work out this computer's time zone."; exit 1 ;;
esac
grep -v -E '^(# )?CONFIG_WATCHER_TZ[= ]' "$cfg" > "$cfg.tmp" || true
printf 'CONFIG_WATCHER_TZ="%s"\n' "$tz" >> "$cfg.tmp"
chmod 600 "$cfg.tmp"  # it can also hold the Wi-Fi password
mv "$cfg.tmp" "$cfg"
echo "Time zone set to $tz. Now run 'make flash'."
