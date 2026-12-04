#!/usr/bin/env python3
"""Copies settings from .env into an example's sdkconfig before a build.

    tools/apply-env.py examples/speech_recognize [.env]

sdkconfig is ignored by git, like .env. Nothing secret is printed. Settings
that .env leaves out are left as they are (so `make gemini` still works).
"""
import os
import re
import sys

# .env name -> sdkconfig name
NAMES = {
    "GEMINI_API_KEY": "CONFIG_WATCHER_GEMINI_KEY",
    "GEMINI_MODEL": "CONFIG_WATCHER_GEMINI_MODEL",
    "GEMINI_TTS_MODEL": "CONFIG_WATCHER_GEMINI_TTS_MODEL",
    "GEMINI_VOICE_MALE": "CONFIG_WATCHER_GEMINI_VOICE_MALE",
    "GEMINI_VOICE_FEMALE": "CONFIG_WATCHER_GEMINI_VOICE_FEMALE",
}
SECRET = {"GEMINI_API_KEY"}


def read_env(path):
    values = {}
    with open(path) as f:
        for number, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            if line.startswith("export "):
                line = line[7:].strip()
            key, sep, value = line.partition("=")
            key, value = key.strip(), value.strip()
            if not sep:
                print(f"{path} line {number} has no '=', so it is left out", file=sys.stderr)
                continue
            if len(value) >= 2 and value[0] == value[-1] and value[0] in "'\"":
                value = value[1:-1]
            if key in NAMES:
                values[key] = value
    return values


def main():
    example = sys.argv[1]
    env_path = sys.argv[2] if len(sys.argv) > 2 else ".env"
    cfg_path = os.path.join(example, "sdkconfig")
    if not os.path.exists(env_path):
        return
    values = read_env(env_path)
    if not values:
        return
    if not os.path.exists(cfg_path):
        print(f"No {cfg_path} yet, so .env could not be applied. Run the build again.", file=sys.stderr)
        return
    for key, value in values.items():
        if not re.fullmatch(r"[A-Za-z0-9_.\-]*", value):
            sys.exit(f"{key} in {env_path} has characters it should not have, such as spaces or quotes")

    with open(cfg_path) as f:
        lines = f.read().splitlines()
    changed = []
    for key, value in values.items():
        name = NAMES[key]
        wanted = f'{name}="{value}"'
        found = [i for i, l in enumerate(lines) if re.match(rf"^(# )?{name}[= ]", l)]
        if found and lines[found[0]] == wanted and len(found) == 1:
            continue
        lines = [l for i, l in enumerate(lines) if i not in found]
        lines.append(wanted)
        changed.append(key)
    if changed:
        old = os.umask(0o077)
        with open(cfg_path + ".tmp", "w") as f:
            f.write("\n".join(lines) + "\n")
        os.umask(old)
        os.chmod(cfg_path + ".tmp", 0o600)
        os.replace(cfg_path + ".tmp", cfg_path)
        shown = [k if k in SECRET else f"{k}={values[k]}" for k in changed]
        print(f"Applied from {env_path}: {', '.join(shown)}")


if __name__ == "__main__":
    main()
