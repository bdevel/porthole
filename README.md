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
| Recorder | Hold to record, let go to hear it. Recordings are saved to the SD card and listed by number, with the date and time if the clock was set: turn to pick one, click to play. |
| Camera | Live preview, mirrored so it moves the way you do. Click to take a photo. Saved photos are not mirrored, so text in them reads normally. |
| Photos | Turn to browse photos. Click to show or hide the details (number, file name, date and size). Hold for a menu with Delete. |
| Sounds | Speaker tests and alert tones. |
| Radio | Internet radio: KUOW, KNKX, C89.5, The Christmas Station, Jack 96.5, Northwest Newsradio and Seattle Sports 710. Turn to choose, click to play. While playing, turn for volume. It keeps playing in the background. While it plays, the screen turns off after a minute without a turn, press or touch, but only in Radio and on the home screen. The first turn or press only wakes it, and messages, questions, the timer and the alarm do too. To add a station, add a line to `radio_stations` in `main/radio.c` (MP3 or AAC over plain http). |
| Clock | Digital numbers only. Turn for four pages. **Clock:** click for 12 or 24 hour time. **Alarm:** dim red on black, for next to the bed. Click to set the hour, the minutes and on or off, or hold to turn it on or off. **Stopwatch:** click to start and stop, hold to reset. **Timer:** click to start and pause. Hold to set it, or to reset it once it has started. |
| Draw | Draw with a finger. Turn for brush size, click for colour, hold for a menu with Save to Photos and Clear. The top line shows where it sees your finger, and how many positions a second it reports. |
| Games | **Night Drive:** turn to steer up and down, and stay clear of everything else. You have three cars, and passing something closely is worth 25 points. The dots along the bottom edge show your speed, which climbs steadily and reaches 100 mph after about a minute without a crash. Click to pause. When it is paused or over, hold to go back to the list. **Animal Pairs:** a memory game. Tap a tile to turn it over, or turn to choose one and click. Find all 8 pairs in as few tries as you can. Hold to go back to the list. **Sheepdog:** turn to run the dog round the edge of the field. Sheep walk away from it, so get behind them and send them through the gate into the pen before sunset. Tap the screen or press the knob to bark, which moves every sheep, hurries cows and turns horses round (the collar is red when the dog is ready). Each day is a new scene, with rocks, woods, cows, a horse, a pond or slippery snow. The black sheep goes its own way and is worth 30 points instead of 10. A wolf scatters sheep, and lets some out if it gets to the gate. Run or bark near it to chase it off, for 15 points. Nothing is ever hurt. Hold to pause, and hold again to go back to the list. **Hummingbird:** turn to fly up and down. Put the beak in an open flower and the bird hovers and sips until the flower is empty or closes. Bigger flowers hold more nectar, shown by the drops above them. Later on the flowers sway, so follow them. Fly over fences and bushes, under willow branches, and round bees, which keep coming while you hover. Bumping into something costs energy. The more energy the bird has, the faster it flies. Emptying flowers one after another multiplies the points (up to 5 times), but leaving one half full or bumping into something starts again from 1. The dots along the bottom edge are the bird's energy, and it goes home for a nap when they run out. Click to pause. When it is paused or over, hold to go back to the list. To add a game, write a `game_t` (see `main/games.h`) and list it in `main/app_games.c`. |
| Translate | Speak and hear it in another language: English to or from Vietnamese or Spanish. Turn to choose, hold the knob and speak. Click to hear the translation again or to stop it, and drag long text with a finger. It needs `tools/watcher listen` running on your Mac. See [MESSAGES.md](MESSAGES.md). |
| Books | Reads books from the SD card, by scrolling or one word at a time. See [Books](#books). |
| Settings | Volume, LED and screen brightness, Wi-Fi and battery, restart and power off. |

The alarm rings whatever app is open, every day at the time you set. It plays soft, rising bells that start very quietly and take a minute to reach full volume (your volume setting, or 80 if that is lower). To hear a shorter version, play Wake up in Sounds. Click to snooze for 9 minutes, or hold to stop it. The Watcher has to be switched on for it to ring.

The timer keeps counting whatever app is open and also rings over all of them, at volume 70 or more. Click to stop it. If the radio was playing, it comes back on. The timer does not survive a restart.

The home screen shows the time (once it is known) and the battery at the top.

The time comes from the network, and the clock chip keeps it across restarts, even without Wi-Fi. Run `make timezone` and then `make flash` to give the Watcher your computer's time zone (`make wifi` does this too). Without it, the clock shows UTC.

### Books

Add books from EPUB files. It converts each one and sends it over Wi-Fi, which takes a few seconds:

```sh
tools/watcher book my-book.epub another.epub
```

[Standard Ebooks](https://standardebooks.org) has free, carefully proofread ones. Choose "Compatible epub". The cover, chapters and punctuation are kept. Title pages, copyright pages and notes are left out. A new book opens where the story starts, and the chapter list still has any introduction. Books with DRM do not work.

You can also copy books straight to the card. `tools/make_book.py -o /Volumes/SDCARD/books *.epub` makes the files (create the `books` folder first if it is not there).

There are two ways to read. **Scroll** is normal text. **One word at a time** shows each word in the same place, so your eyes do not have to move. To switch, hold the knob and then click, as the other way is always first in the menu. You stay at the same place in the book, and your choice is remembered for every book.

| Where | What to do |
| --- | --- |
| Library | Turn or swipe to choose. Click, or tap the cover, to open. Hold for Start again and Delete book. The last one you read comes first. |
| Scroll | Turn to scroll a line at a time, and faster to go further. Or drag or flick with a finger. Click or tap for the next page, which starts with the first line you have not read. At the end of a chapter, a slow turn, a click, a tap or a long pull goes on to the next one. Hold for the menu: One word at a time, Chapters and Library. The lines at the top and bottom are dim, as the round edge cuts them off. |
| Page (one word at a time) | The current word is highlighted. Turn slowly to move by a word. Turn faster to move by 4 words, then 10, then to the start of a paragraph or sentence 20 to 70 words away. Turning the other way goes back to single words. Tap a word to go to it, or swipe to turn the page. Click to start reading. Hold for the menu: Scroll, Chapters and Library. |
| Chapter list | Turn to choose, and faster to go further. Click to go there, or hold to go back. |
| Reading (one word at a time) | Turn for speed, from 100 to 1,000 words a minute. Press the knob or touch the screen to pause, which shows the page. |

- Long words, and the ends of sentences and paragraphs, stay up longer. Other words are a little quicker to make up for it, so the speed and the time left are right for a whole book.
- Look at the red letter between the two marks. It is always in the same place, a little before the middle of the word, where words are easiest to read.
- Your place is saved whenever you pause or leave, a few seconds after you stop scrolling, and about every 2 minutes while you read one word at a time. Sending a newer version of a book keeps your place, but it may be a little off if the text changed.
- The alarm, the timer or a question pauses reading.
- A few letters, such as Greek and Hebrew, are not in the fonts and show as ?. `watcher book` lists them.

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

