# Setup on macOS

This page covers everything needed to build and flash the Watcher from a Mac. Once it is done, `make doctor` should print `Ready.` and `make flash` should work.

## 1. Install ESP-IDF v5.2.1

Follow Espressif's [Get Started guide](https://docs.espressif.com/projects/esp-idf/en/v5.2.1/esp32s3/get-started/index.html) and install into `~/esp/esp-idf`. The Makefile looks there by default. If you installed somewhere else, pass `IDF_PATH=/your/path` to `make`.

```sh
mkdir -p ~/esp && cd ~/esp
git clone -b v5.2.1 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf && ./install.sh esp32s3
```

You do not need to run `export.sh` yourself. The Makefile does it for every command.

## 2. Install the USB serial driver

The Watcher talks to your Mac through a WCH CH342 USB chip. macOS recognises it with its own built-in driver, but that driver corrupts data during flashing. The symptom is this esptool error:

```
A fatal error occurred: Failed to write to target RAM (result was 0107: Checksum error)
```

Install WCH's driver to fix it:

1. Install **CH34xVCPDriver**. It is on the Mac App Store, and also on WCH's site at [wch-ic.com](https://www.wch-ic.com) (search for "CH34XSER_MAC").
2. Open the CH34xVCPDriver app from `/Applications` once and click **Install**.
3. Open **System Settings > General > Login Items & Extensions**, click the ⓘ next to **Driver Extensions**, and turn on **CH34xVCPDriver**. Enter your password when asked.
4. Unplug the Watcher and plug it back in. macOS only picks a driver when a device connects.

The toggle in step 3 can flip back to off even though the driver was enabled. Check the real state in a terminal:

```sh
systemextensionsctl list | grep wch
```

It should end in `[activated enabled]`. If it says `[activated waiting for user]`, repeat step 3.

The Silicon Labs CP210x driver is for a different chip. It is not needed for the Watcher.

## 3. Check the setup

```sh
make doctor
```

This checks ESP-IDF, the Python environment, the driver and the serial port. Each line says what to fix if it fails.

## 4. Build and flash

```sh
make flash                     # build and flash the default example (speech_recognize)
make monitor                   # watch the logs, Ctrl+] to exit
make flash EXAMPLE=lvgl_demo   # pick another example
make help                      # list all targets, settings and examples
```

## About the serial ports

The Watcher shows up as two ports:

| Port | Chip |
| --- | --- |
| `/dev/cu.wchusbserial…1` | Himax AI chip (camera and vision models) |
| `/dev/cu.wchusbserial…3` | ESP32-S3 (this is the one you flash) |

The Makefile picks the port ending in 3 automatically. Override it with `PORT=/dev/cu.…` if needed.

If the ports are named `/dev/cu.usbmodem…`, the Watcher is still using Apple's driver. Unplug and replug it, or restart the Mac.

## About the baud rate

Use 460800 or lower. 921600 and 2000000 fail with this USB chip on macOS. The Makefile defaults to 460800, and you can change it with `BAUD=…`.

## Python version

ESP-IDF creates a Python environment named after the Python version it was installed with, such as `idf5.2_py3.14_env`. When Homebrew later upgrades `python3`, ESP-IDF's `export.sh` looks for an environment that does not exist and fails with `env: python: No such file or directory`.

The Makefile avoids this by using the environment that already exists in `~/.espressif/python_env`. If you run `idf.py` by hand, set it first:

```sh
export IDF_PYTHON_ENV_PATH=~/.espressif/python_env/idf5.2_py3.14_env
export PATH=$IDF_PYTHON_ENV_PATH/bin:$PATH
. ~/esp/esp-idf/export.sh
```

This only works while that Python version is still installed by Homebrew.

## Back up the factory data first

Each Watcher stores its device ID and keys in a 200 KB partition at `0x9000` (`nvsfactory` in the factory firmware). Many of Seeed's examples put their app at `0x10000`, inside that region, so flashing them overwrites most of it. The `speech_recognize` app leaves the whole region alone. Save a copy before flashing anything else:

```sh
make backup-nvs
```

The file goes in `backups/`. Keep it somewhere safe, because it is unique to your device and the factory firmware needs it. To go back to the factory firmware, flash it and then write the backup to `0x9000`:

```sh
esptool.py --chip esp32s3 -p PORT -b 460800 write_flash 0x9000 backups/nvsfactory-YYYYMMDD-HHMMSS.bin
```

## Powering the device

There is no power switch. The Watcher runs whenever it has USB power, and it stays on while plugged in. With the factory firmware, shutting down is done from the on screen menu, and it restarts instead if USB is connected.

The examples do not all use the screen. If the display stays dark, check `make monitor` to see whether the firmware is running.

## Troubleshooting

| Symptom | Cause and fix |
| --- | --- |
| `Checksum error` when writing to RAM | Apple's driver is in use. Install the WCH driver (step 2). |
| `No serial data received` | Wrong port. Use the one ending in 3. |
| `Only got 1 byte status response` | Baud rate is too high. Use `BAUD=460800` or lower. |
| `env: python: No such file or directory` | Python version mismatch. Use the Makefile, or see "Python version" above. |
| No `wchusbserial` ports | Replug the Watcher, or restart. Check `systemextensionsctl list`. |
| `termios.error: (22, 'Invalid argument')` | The serial driver is stuck. Unplug the Watcher and plug it back in. |
