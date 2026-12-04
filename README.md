# Porthole

Porthole is a personal firmware for the [SenseCAP Watcher](https://www.seeedstudio.com/watcher), the small round screen with a knob. It replaces the factory app with a home screen of apps: messages and voice chat with your computer, a recorder, camera and photos, internet radio, a clock with an alarm and a timer, drawing, games, translation, books and a Bluetooth scanner. Everything runs on the Watcher, and the chat goes to a program on your own computer on the same Wi-Fi.

<p align="center">
<img src="docs/screenshots/home.png" width="160" alt="Home screen">
<img src="docs/screenshots/translate.png" width="160" alt="Translate">
<img src="docs/screenshots/books.png" width="160" alt="Books">
<img src="docs/screenshots/timer.png" width="160" alt="Timer">
<img src="docs/screenshots/bluetooth.png" width="160" alt="Bluetooth">
<br>
<img src="docs/screenshots/sheepdog.png" width="160" alt="Sheepdog">
<img src="docs/screenshots/hummingbird.png" width="160" alt="Hummingbird">
<img src="docs/screenshots/geode.png" width="160" alt="Geode">
<img src="docs/screenshots/night-drive.png" width="160" alt="Night Drive">
<img src="docs/screenshots/animal-pairs.png" width="160" alt="Animal Pairs">
</p>

It is built on Seeed Studio's [SenseCAP Watcher SDK](https://github.com/Seeed-Studio/SenseCAP-Watcher-Firmware) and [ESP-IDF](https://github.com/espressif/esp-idf), and it is not made or supported by Seeed. The firmware is in `examples/speech_recognize` (the name of the SDK example it grew from), and the tools for your computer are in `tools/`. Seeed's other examples and the factory firmware are still here, unchanged.

### Quick start

You need a Mac (other systems should work, but only macOS has been tried), a Watcher, a microSD card and a USB-C cable.

1. Follow [SETUP.md](SETUP.md) to install ESP-IDF 5.2 and the USB serial driver.
2. Run `make backup-nvs` once. It saves the Watcher's factory data (its ID and keys) to `backups/`, which git ignores.
3. Run `make build` once, then `make wifi`. It makes the API token that lets your computer send messages to the Watcher, and can build in your Wi-Fi network too. Both stay out of git. You can leave the network empty and set up Wi-Fi on the Watcher instead (see [Wi-Fi](#wi-fi)).
4. Run `make flash`. The Watcher restarts into the home screen.
5. Add books with `tools/watcher book my-book.epub` (see [Books](#books)).
6. To talk to it, put a [Gemini API key](https://aistudio.google.com/apikey) in `.env` (copy `.env.example`) and run `make flash`. Then hold the knob in Messages and speak, and Gemini answers out loud. No computer is needed. Or, to talk to Claude on your Mac instead, install [Claude Code](https://claude.com/claude-code) and run `tools/watcher listen --chat` (see [MESSAGES.md](MESSAGES.md)).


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

The default firmware (`examples/speech_recognize`) opens on a home screen. Turn the knob to choose an app, click to open it, and double click to come back (the hints in most apps say so too). The top line shows the time, the battery and the Wi-Fi, with a cross if the Wi-Fi is not connected.

| App | What it does |
| --- | --- |
| Messages | Messages, pictures, voice and questions sent over Wi-Fi. Hold the knob to talk to Gemini, or to your Mac. A hold under a second, or one with nothing said, is not sent. A little sailboat rocks while it is sent and answered. See [MESSAGES.md](MESSAGES.md). |
| Recorder | Hold to record, let go to hear it. Recordings are saved to the SD card and listed by number, with the date and time if the clock was set: turn to pick one, click to play. |
| Camera | Live preview, mirrored so it moves the way you do. Click to take a photo. Saved photos are not mirrored, so text in them reads normally. |
| Photos | Turn to browse photos. Click to show or hide the details (number, file name, date and size). Hold for a menu with Delete. |
| Sounds | Speaker tests and alert tones. |
| Radio | Internet radio. It comes with seven Seattle stations, and you can change them in `radio.txt` on the SD card (see [Radio stations](#radio-stations)). Turn to choose, click to play. While playing, turn for volume. It keeps playing in the background. While it plays, the screen turns off after a minute without a turn, press or touch, but only in Radio and on the home screen. The first turn or press only wakes it, and messages, questions, the timer and the alarm do too. |
| Clock | Digital numbers only. Turn for four pages. **Clock:** click for 12 or 24 hour time. **Alarm:** dim red on black, for next to the bed. Click to set the hour, the minutes and on or off, or hold to turn it on or off. **Stopwatch:** click to start and stop, hold to reset. **Timer:** click to start and pause. Hold to set it, or to reset it once it has started. |
| Draw | Draw with a finger. Turn for brush size, click for colour, hold for a menu with Save to Photos and Clear. The top line shows where it sees your finger, and how many positions a second it reports. |
| Games | Five original games: **Night Drive** (steer through traffic at night), **Animal Pairs** (a memory game), **Sheepdog** (herd sheep into the pen before sunset), **Hummingbird** (sip nectar and dodge bees) and **Geode** (a calm game of falling crystals, with no way to lose). Each starts with a screen that explains its controls. See [docs/GAMES.md](docs/GAMES.md) for how to play. |
| Translate | Speak and hear it in another language: English to or from Vietnamese or Spanish. Turn to choose, hold the knob and speak. The translation plays as soon as it arrives. Click to hear it again or to stop it, turn while it plays to change the volume, and drag long text with a finger. It uses Gemini when there is a key, or `tools/watcher listen` running on your Mac. See [MESSAGES.md](MESSAGES.md). |
| Books | Reads books from the SD card, by scrolling or one word at a time. See [Books](#books). |
| Bluetooth | Lists the Bluetooth devices heard nearby, strongest first, with their names or, when they do not say, who made them or what they are (such as an AirTag or a Tile). Each one also shows the end of its address, to tell apart those with the same name, and how strong it is. The number at the top is how many it heard in the last minute (up to 128). Turn to choose one and click (or tap it) for a chart of how strong it has been over the last 90 seconds, with a rough word for how near it is and whether you are getting closer or further away. Click to go back. It hears Bluetooth Low Energy, which covers phones, watches, earbuds and trackers, but not older Bluetooth on its own. Phones change their address every few minutes, so one can show up again as a new device. It only listens while it is open. It never connects to anything, and nothing it hears leaves the Watcher. Having Bluetooth in the firmware takes about 22 KB of the scarce internal memory all the time, and listening takes about 32 KB more. Wi-Fi always sleeps between uses while it listens (see below), so it is a little slower. |
| Settings | Volume, LED and screen brightness, who hold to talk goes to (Gemini or your Mac), Gemini's voice (male or female), Wi-Fi networks, battery, restart and power off. Turn to choose a row. For volume and brightness, click to edit (the row turns amber), turn to change it, and click again to save. |

The alarm rings whatever app is open, every day at the time you set. It plays soft, rising bells that start very quietly and take a minute to reach full volume (your volume setting, or 80 if that is lower). To hear a shorter version, play Wake up in Sounds. Click to snooze for 9 minutes, or hold to stop it. The Watcher has to be switched on for it to ring.

The timer keeps counting whatever app is open and also rings over all of them, at volume 70 or more. Click to stop it. If the radio was playing, it comes back on. The timer does not survive a restart.

To save the battery, Wi-Fi stays connected but its radio sleeps between uses. It wakes up fully to send your voice, translate, play the radio, or receive pictures, sound and books. Messages still arrive while it sleeps, usually a fraction of a second later.

### Wi-Fi

To join a network, open Settings and click **Wi-Fi**. It lists the networks nearby, strongest first. The one it is on has a tick, and saved ones say **saved**, or **first** for the first choice. Turn to choose one and click.

- A saved or open network is joined straight away.
- For a network with a password, the Watcher turns on a hotspot of its own and shows a QR code. Point your phone's camera at it and join the hotspot, and a page opens on your phone (if it does not, go to `192.168.4.1`). Choose the network, type the password and tap **Join**. Both the phone and the Watcher show whether it worked, and the hotspot turns itself off a few seconds later.
- **Save for later** on that page saves the network without joining it. Use it for your phone's own hotspot: a phone cannot share its hotspot while it is on the Watcher's, so the Watcher cannot see it yet. It joins once you turn the hotspot back on. If a join fails, the Watcher also offers **Save for later**, **Try again** or **Cancel**.
- For a network that hides its name, tick **My network is hidden or not listed** on the page and type its name. **Other network** on the Watcher does the same.
- Hold on a saved network for **Join now**, **Make it first choice** and **Forget**.

The Watcher remembers up to five networks in the order you chose them, in a small area of flash of its own (not the factory data). When it is not connected, it joins the first choice it can find. When it is on any other, it looks every two minutes for a better one in range and moves there, unless something is using the network at that moment. So with your home network first and your phone's hotspot second, it uses the hotspot when you are out and goes back to home Wi-Fi when you return. A new network goes last, and the one from `make wifi` keeps the place it had. When no saved network is in range, it tries again less and less often, up to every five minutes, to save the battery.

The hotspot has a new password each time, shown under the QR code, so only someone who can see the screen can join it. The page only works while the hotspot is on, and only for phones on it.

While a voice message or Gemini's answer is playing in Messages, turn the knob to change the volume, as in Radio.

On battery, the Watcher powers itself off after five minutes without a touch or a turn or press of the knob. For the last 20 seconds it shows a countdown, and a touch or turn keeps it on (without doing anything else). It stays on in Clock, while the radio plays, while the timer runs, while the alarm rings or snoozes, while the recorder or a sound plays, while a message or question is on screen, and while a book is reading itself. When one of those ends, the five minutes start again. It never powers off on USB. Before powering off it closes the open app, so a book saves your place. A powered off Watcher cannot ring the alarm.

The home screen shows the time (once it is known) and the battery at the top.

The time comes from the network, and the clock chip keeps it across restarts, even without Wi-Fi. Run `make timezone` and then `make flash` to give the Watcher your computer's time zone (`make wifi` does this too). Without it, the clock shows UTC.

### Radio stations

The stations are in `radio.txt` on the SD card, one per line, in the order the Radio app shows them. The Watcher writes the file with the built in stations the first time it starts with a card, so there is always one to edit:

```
KUOW | 94.9 FM, NPR news, Seattle | http://playerservices.streamtheworld.com/api/livestream-redirect/KUOWFM_HIGH_MP3.mp3
Jazz | http://example.com/jazz.mp3
```

Each line is a name, what it is (which can be left out) and the stream's address, with `|` between them. The stream must be MP3 or AAC over plain http, not https. Lines starting with `#` are ignored, and it uses up to 50 stations. Restart the Watcher after changing the file. To get the built in stations back, delete it.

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

- For Porthole, open an issue or a pull request in this repository.
- For Seeed's SDK, examples and factory firmware, use [Seeed's repository](https://github.com/Seeed-Studio/SenseCAP-Watcher-Firmware).


## License

```
This project is released under the Apache 2.0 license.
```

