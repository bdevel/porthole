#!/bin/bash
# Stores Wi-Fi settings and an API token in an example's sdkconfig (which git
# ignores), and saves the token for the `watcher` sender script.
#
#   tools/set-wifi.sh examples/speech_recognize
set -euo pipefail

dir="${1:?usage: set-wifi.sh <example dir>}"
cfg="$dir/sdkconfig"
[ -f "$cfg" ] || { echo "No $cfg yet. Run 'make build' once first."; exit 1; }

read -r -p "Wi-Fi network name: " ssid
read -r -s -p "Wi-Fi password (hidden): " pass
echo

current_token=$(sed -n 's/^CONFIG_WATCHER_API_TOKEN="\(.*\)"$/\1/p' "$cfg")
if [ -n "$current_token" ]; then
    token="$current_token"
    echo "Keeping the existing API token."
else
    token=$(openssl rand -hex 16)
    echo "Generated a new API token."
fi

# Escape for a Kconfig string: backslash and double quote.
esc() { printf '%s' "$1" | sed -e 's/\\/\\\\/g' -e 's/"/\\"/g'; }

set_key() {
    local key="$1" value="$2"
    # Remove any existing line for the key, then append the new one.
    grep -v -E "^(# )?${key}[= ]" "$cfg" > "$cfg.tmp" || true
    printf '%s="%s"\n' "$key" "$(esc "$value")" >> "$cfg.tmp"
    mv "$cfg.tmp" "$cfg"
}

set_key CONFIG_WATCHER_WIFI_SSID "$ssid"
set_key CONFIG_WATCHER_WIFI_PASSWORD "$pass"
set_key CONFIG_WATCHER_API_TOKEN "$token"
chmod 600 "$cfg"

host=$(sed -n 's/^CONFIG_WATCHER_HOSTNAME="\(.*\)"$/\1/p' "$cfg")
host="${host:-watcher}.local"
conf_dir="$HOME/.config/watcher"
mkdir -p "$conf_dir"
umask 077
printf 'WATCHER_HOST=%s\nWATCHER_TOKEN=%s\n' "$host" "$token" > "$conf_dir/env"

echo "Saved to $cfg (ignored by git)."
echo "Sender settings saved to $conf_dir/env."
echo "Now run 'make flash'."
