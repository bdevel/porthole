# SenseCAP Watcher

## Introduction

The project provides basic SDK for the SenseCAP Watcher, as well as the examples for getting started. It is based on the [ESP-IDF](https://github.com/espressif/esp-idf).


## Getting Started

### Quick start on macOS

On a Mac, follow [SETUP.md](SETUP.md) first. It covers the USB serial driver the Watcher needs (without it, flashing fails with a checksum error) and the other macOS quirks. After that, use the Makefile from the repo root:

```sh
make doctor     # check that ESP-IDF, the driver and the serial port are ready
make flash      # build and flash the default example (speech_recognize)
make monitor    # watch the serial output, Ctrl+] to exit
make flash EXAMPLE=lvgl_demo
```

Run `make help` for every target and setting. The steps below are the manual equivalent.

To send messages, pictures and questions to the Watcher over Wi-Fi (from a security camera, a script, or a Claude Code hook), see [MESSAGES.md](MESSAGES.md).

### The apps

The default firmware (`examples/speech_recognize`) opens on a home screen. Turn the knob to choose an app, click to open it, and double click to come back.

| App | What it does |
| --- | --- |
| Messages | Messages, pictures, voice and questions sent over Wi-Fi. Hold the knob to talk to your Mac. See [MESSAGES.md](MESSAGES.md). |
| Recorder | Hold to record, let go to hear it. Recordings are saved to the SD card and listed: turn to pick one, click to play. |
| Camera | Live preview, click to take a photo. |
| Photos | Turn to browse photos, hold for a menu with Delete. |
| Sounds | Speaker tests and alert tones. |
| Radio | Internet radio: KUOW, KNKX and C89.5. Turn to choose, click to play. While playing, turn for volume. It keeps playing in the background. To add a station, add a line to `radio_stations` in `main/radio.c` (MP3 or AAC over plain http). |
| Settings | Volume, LED and screen brightness, Wi-Fi and battery, restart and power off. |

### Install ESP IDF

Follow instructions in this guide
[ESP-IDF - Get Started](https://docs.espressif.com/projects/esp-idf/en/latest/get-started/index.html)
to setup the built toolchain used by SSCMA examples. Currently we're using the latest version `v5.2.1`.

### Clone and Setup the Repository

1. Clone our repository.

    ```sh
    git clone https://github.com/Seeed-Studio/SenseCAP-Watcher
    ```

2. Go to `SenseCAP-Watcher` folder.

    ```sh
    cd SenseCAP-Watcher
    ```

3. Fetch the submodules.

    ```sh
    git submodule update --init
    ```

### Build and Run Examples

1. Go to examples folder and list all available examples.

    ```sh
    cd examples && \
    ls
    ```

2. Choose a `<demo>` and enter its folder.

    ```sh
    cd '<demo>'
    ```

3. Generate build config using ESP-IDF.

    ```sh
    # set build target
    idf.py set-target esp32s3
    ```

4. Build the demo firmware.

    ```sh
    idf.py build
    ```

5. Flash the demo firmware to device and Run.

    To flash (the target serial port may vary depend on your operating system, please replace `/dev/ttyACM0` with your device serial port).

    ```
    idf.py --port /dev/ttyACM0 flash
    ```

    Monitor the serial output.

    ```
    idf.py --port /dev/ttyACM0 monitor
    ```

#### Tip

- Use `Ctrl+]` to exit monitor.

- The previous two commands can be combined.

    ```sh
    idf.py --port /dev/ttyACM0 flash monitor
    ```




## Contributing

- If you find any issue in using these examples, or wish to submit an enhancement request, please use the raise a [Issue](https://github.com/Seeed-Studio/SenseCAP-Watcher/issues) or submit a [Pull Request](https://github.com/Seeed-Studio/SenseCAP-Watcher/pulls).


## License

```
This project is released under the Apache 2.0 license.
```

