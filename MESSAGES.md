# Messages

The Watcher has a small HTTP API on your Wi-Fi. Anything that can make a web request can send it messages and questions: a security camera, a script, a cron job, a CI pipeline, or a Claude Code hook.

New messages pop up over whatever app is open, with a sound and (optionally) the LED in a colour of your choice. They collect in the **Messages** app, which is first on the home screen.

The API can only show things on the Watcher and add books. It has no way to read the camera, microphone or SD card, including which books you have or are reading.

## Setup

1. Run `make wifi` and enter your Wi-Fi network name and password. This stores them, along with a generated API token, in `examples/speech_recognize/sdkconfig`, which git ignores. It also saves the token to `~/.config/watcher/env` for the `watcher` script.
2. Run `make flash`.
3. Open **Messages** on the Watcher. Once it has joined the network it shows its address, `http://watcher.local`, and its IP address.

Test it:

```sh
tools/watcher send "Hello" "First message from my computer"
```

If `watcher.local` does not resolve on your network, set `WATCHER_HOST` to the IP address shown in the Messages app.

Two things to know on macOS, if you write your own sender:

- Ask for IPv4 only (`curl -4`). Otherwise looking up `watcher.local` waits five seconds for an IPv6 address the Watcher does not have.
- macOS's Local Network privacy setting blocks programs such as Homebrew's Python from reaching devices on your network, with a "No route to host" error. Apple's own `curl` is allowed, which is why `tools/watcher` sends through it. For other programs, allow them under System Settings > Privacy & Security > Local Network.

## The `watcher` script

`tools/watcher` needs only Python 3. It reads `WATCHER_HOST` and `WATCHER_TOKEN` from the environment or from `~/.config/watcher/env`.

```sh
tools/watcher send "Build finished" "All 212 tests passed" --from CI --sound success
tools/watcher send "Front door" "Motion detected" --image snap.jpg --sound alarm --light ff0000
tools/watcher send "Doorbell" --audio doorbell.mp3
tools/watcher say "The build finished and all tests passed"    # text to speech
tools/watcher ask "Deploy to staging?" Yes No       # prints the answer
tools/watcher status
```

`say` uses the Mac's built-in text to speech (`say -v '?'` lists the voices, pick one with `--voice`). The words appear on screen too, and the Watcher plays the audio as soon as it arrives. Click the message in the feed to hear it again, and click once more to stop it. Leaving Messages stops it too.

`send` options:

| Option | Meaning |
| --- | --- |
| `--from NAME` | Shown above the title, and in the banner |
| `--image FILE` | A JPEG to show with the message |
| `--audio FILE` | Audio to play when it arrives. On macOS anything `afconvert` reads (MP3, M4A, WAV and so on) is compressed to mono AAC first, about 4 KB a second. Elsewhere it must be a 16 bit WAV. |
| `--sound NAME` | Any sound from the Sounds app, or `none`. The default is `notification`. |
| `--light RRGGBB` | The LED shows this colour until the message is read |
| `--timeout S` | Seconds to try before giving up (default 10) |
| `--best-effort` | Never fail. Use it in hooks, so a Watcher that is off never holds anything up. |

`ask` waits until you answer with the knob, prints the answer and exits 0. It exits 1 if the question is dismissed (double click) or times out (`--timeout`, default 120 seconds).

## Ideas

### A security camera

Most cameras and NVRs (Frigate, Home Assistant, Blue Iris, Synology and so on) can run a command or call a URL when they detect motion. Send the snapshot:

```sh
tools/watcher send "Front door" "Motion detected" --image /tmp/snapshot.jpg --sound alarm --light ff0000 --best-effort
```

Or with curl, from anything that can't run Python:

```sh
curl -4 -s -X POST "http://watcher.local/message?title=Front%20door&from=Camera&sound=alarm&light=ff0000" \
     -H "Authorization: Bearer $WATCHER_TOKEN" \
     -H "Content-Type: image/jpeg" \
     --data-binary @snapshot.jpg
```

Large pictures are fine. A 1080p snapshot is shrunk to fit on the Watcher. Click a message to open its picture full screen, and click again to close it. If the message also has audio, a menu asks which you want. Progressive JPEGs are not supported, but cameras rarely produce them.

### Claude Code

Claude Code can run a command when it finishes a turn (`Stop`) or needs your attention (`Notification`). Add hooks like these to `~/.claude/settings.json`, using the full path to `tools/watcher` in this repo:

```json
{
  "hooks": {
    "Stop": [
      { "hooks": [ { "type": "command",
        "command": "/path/to/wrist-watcher/tools/watcher send \"Claude finished\" \"$(basename \"$PWD\")\" --from \"Claude Code\" --sound chime --best-effort" } ] }
    ],
    "Notification": [
      { "hooks": [ { "type": "command",
        "command": "/path/to/wrist-watcher/tools/watcher send \"Claude needs you\" \"$(basename \"$PWD\")\" --from \"Claude Code\" --sound notification --light ffb300 --best-effort" } ] }
    ]
  }
}
```

### Anything with a yes or no

`ask` makes the knob into a confirm button for any script:

```sh
if [ "$(tools/watcher ask 'Restart the server?' Yes No)" = "Yes" ]; then
    systemctl restart myserver
fi
```

## Speech to text

`tools/transcribe` turns recordings into text with [whisper.cpp](https://github.com/ggml-org/whisper.cpp), entirely on your Mac. Set it up once:

```sh
brew install whisper-cpp
mkdir -p ~/.local/share/whisper
curl -L -o ~/.local/share/whisper/ggml-base.en.bin \
     https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-base.en.bin
```

Then:

```sh
tools/transcribe REC00007.WAV
tools/transcribe /Volumes/SDCARD/rec      # every recording on the Watcher's SD card
```

The base English model is about 150 MB and transcribes a short phrase in about half a second on Apple Silicon. For better accuracy at some cost in speed, download `ggml-small.en.bin` the same way and set `WHISPER_MODEL` to its path.

## Talk to Gemini

With a Gemini API key, hold to talk and Translate go straight from the Watcher to Google's Gemini API, so no computer needs to be on.

1. Get a key at [Google AI Studio](https://aistudio.google.com/apikey).
2. Copy `.env.example` to `.env` at the top of the repo, and put the key after `GEMINI_API_KEY=`. Git ignores `.env`.
3. Run `make flash`. Every `make build` and `make flash` copies `.env` into the firmware settings (`sdkconfig`, also ignored by git), and says which settings it applied without showing the key. `make gemini` asks for the key instead, if you prefer.

Then hold the knob in Messages and speak. A hold under a second, or a recording with nothing said, is not sent (it is usually an accident). When you let go, the recording goes to Gemini, which writes down what you said and answers. Your words show up as a message from "You, to Gemini", with the recording. While it works, a little sailboat rocks on the screen: "Sending", then "Gemini is thinking", then "Answering". Gemini's voice starts as soon as the first of it arrives, with its words on the screen, and the answer is then kept as a message from "Gemini" that you can play again. From letting go of the knob to hearing the answer takes about 5 to 6 seconds: about 3.5 to hear and answer, and about 1.6 more for the voice to start.

- Gemini is told it is talking through a small device: one to three short sentences, in plain spoken words, unless you ask for more. It knows the date and time.
- It remembers the last 8 turns, so you can ask follow up questions. After half an hour without talking, it starts a new conversation.
- In Settings, **Voice** chooses Gemini's male or female voice.
- While the voice plays, turn the knob to change the volume.
- In Settings, **Talk to** switches hold to talk and Translate between Gemini and your Mac (`tools/watcher listen`). Messages from your Mac still arrive either way.
- In `.env`, `GEMINI_MODEL` sets the model that listens and answers (default `gemini-flash-latest`), `GEMINI_TTS_MODEL` the one that speaks (default `gemini-3.8-flash-tts`), and `GEMINI_VOICE_MALE` and `GEMINI_VOICE_FEMALE` the two voices that **Voice** in Settings chooses between (defaults `Iapetus` and `Gacrux`, others include Kore, Puck, Charon, Zephyr and Sulafat).
- Your recordings go to Google, but only those you make by holding the knob. The key is built into the firmware, so anyone with your Watcher and a USB cable could read it out. Use a key you can revoke.

## Hold to talk with your Mac

Without a Gemini key, or with **Talk to** set to your Mac in Settings, hold to talk goes to your Mac instead. In the Messages app, hold the knob and speak. Let go and the recording goes to your Mac, which turns it into text and sends it back. It shows up as a message from "You", with the recording attached so you can hear what was heard. On the Mac, run:

```sh
tools/watcher listen
```

It prints each transcript, keeps the recordings in `~/Watcher/voice` (`--no-save` to not keep them), and checks in with the Watcher every 30 seconds so the Watcher always knows where to send. The first time, macOS may ask whether Python can accept incoming connections. Allow it, or the Watcher cannot reach the Mac.

To do something with what you said, give it a command. Each transcript goes to the command's standard input, and whatever it prints comes back to the Watcher as a message:

```sh
tools/watcher listen --command "claude -p"            # ask Claude, the answer appears on the Watcher
tools/watcher listen --command "tee -a ~/notes.txt"   # dictate notes
```

The Watcher only records while you hold the knob. Nothing on the network can start the microphone.

### Chat with Claude

```sh
tools/watcher listen --chat
```

Each thing you say goes to Claude Code (`claude -p`) with the fast model at low effort, and the answer comes back as one message with both text and a spoken version. It plays a chime, not the voice: click the message to hear it, or just scroll and read. A typical turn takes about 5 seconds: under half a second to transcribe, three to four for Claude, and a moment to speak it.

- Claude is told it is talking through a small device: one to three short sentences, plain spoken words, no markdown. Anything that slips through is stripped before it is spoken.
- Ask for something longer, such as a story, and it gives you the whole thing, up to about 800 words. Speaking a long reply takes your Mac a while (about 15 seconds for two minutes of speech), and it is sent once that is done.
- If the Watcher does not accept the audio or picture, the text is sent on its own.
- The conversation is kept in `~/Watcher/chat.log`, one line per turn. Claude sees the last 40 lines (`--context-lines`) each time, so it remembers what you were just talking about. Delete the file to start fresh.
- Claude works in `~/Watcher/claude` (`--chat-dir`). Without `--yolo` it cannot run tools that need permission, so it mostly just talks.
- Claude can show you a picture. Ask to see something and it adds a link to an image or to a web page about it, usually a Wikipedia article. The listener fetches the page's main picture, shrinks it, and sends it on the same message. Without `--yolo` Claude may use web search to find one, and nothing else.
- `--model`, `--effort`, `--voice` and `--rate` change the model, effort, macOS voice and speaking speed.

`--yolo` adds `--dangerously-skip-permissions`, so Claude can run commands and change files on your Mac without asking. Speech to text gets words wrong now and then, so only use it with a folder and an account you are happy for it to change:

```sh
tools/watcher listen --chat --yolo
```

## Translate

The **Translate** app on the Watcher turns speech in one language into speech in another:

- English to Vietnamese, and Vietnamese to English
- English to Spanish, and Spanish to English

Turn to choose a direction, hold the knob, speak (for up to 30 seconds) and let go. The Watcher shows each step as it is ready: what it heard, then the translation, then it plays the voice. This takes about 5 to 12 seconds. Click to stop the voice or to hear it again. The translation is at the top and what was heard is under it, so drag long text with a finger. Each direction keeps its last translation until the Watcher restarts. When it expects Vietnamese or Spanish, the screen says so in that language, so you can hand it to the other person.

`tools/watcher listen` does the work, with or without `--chat`, and never needs `--yolo`. If the listener was already running when you updated, restart it. It needs a speech model that knows every language (574 MB), as the one for hold to talk only knows English:

```sh
curl -L -o ~/.local/share/whisper/ggml-large-v3-turbo-q5_0.bin \
     https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q5_0.bin
```

- **Voices:** macOS `say` speaks the translation, with Linh for Vietnamese and Paulina for Spanish. Use others with, for example, `--voices vi=Linh,es=Mónica`. `say -v '?'` lists the ones you have, and System Settings has more under Accessibility.
- **Privacy:** speech to text and the voice run on your Mac. The text goes to Claude to be translated. Recordings to translate are deleted straight away, and the text is not saved or printed. The last translation stays in the Watcher's memory until you translate something else in that direction or restart it.
- **Safety:** Claude gets no tools and none of your settings, so nothing anyone says can make it do anything except write text back.
- **Mistakes:** check what was heard before relying on a translation. Vietnamese is the hardest, because similar sounds and accents change the meaning. In testing, "allergic to peanuts" was misheard. Never rely on it alone for medicine, allergies, emergencies or legal matters.
- **Silence:** speech models make up sentences when nobody talks, so both the Watcher and the Mac check for speech first.
- **Sign in:** if Claude needs you to sign in again, the Watcher says so. Run `claude auth login` on your Mac.

The Vietnamese and Spanish letters also work in messages. `tools/make-accents.py` makes them, and you only need it to add more letters.

## API reference

Every request must send `Authorization: Bearer <token>`. With no token configured the API refuses everything. Responses are JSON.

### `POST /message`

Either a JSON body:

```json
{
  "title": "Front door",
  "text": "Motion detected",
  "from": "Camera",
  "sound": "alarm",
  "light": "ff0000",
  "image": "<base64 JPEG, optional>",
  "audio": "<base64 WAV or AAC, optional>",
  "autoplay": true
}
```

`autoplay: false` (or `autoplay=0` in the query string) keeps audio from playing when it arrives. The message plays its `sound` and waits for a click.

For pictures and audio, `multipart/form-data` is better: one part for each field above, with `image` and `audio` as plain files. Base64 in JSON is a third bigger, and the Watcher needs room for it twice. `curl -F` sends it this way:

```sh
curl -4 -s http://watcher.local/message -H "Authorization: Bearer $WATCHER_TOKEN" \
     -F title="Front door" -F image=@snapshot.jpg -F audio=@message.aac
```

Or send one attachment as the raw body, with the other fields in the query string:

- `Content-Type: image/jpeg`, up to 640 KB
- `Content-Type: audio/aac`, up to 2.6 MB (over 10 minutes at 32 kbit/s). It must be AAC in an ADTS file, such as `afconvert -f adts -d aac@16000 -c 1 -b 32000` makes.
- `Content-Type: audio/wav`, up to 2.6 MB (about 80 seconds at 16 kHz). It must be 16 bit PCM, mono or stereo, at 8, 11.025, 16, 22.05, 24, 32, 44.1 or 48 kHz. Stereo is mixed to mono.

At least one of `title`, `text`, an image or audio is required. Text can be up to about 6000 characters and titles up to 100. Longer ones are cut, and accented letters count as two or more. Returns `{"id": 7}`.

The Watcher keeps the last 20 messages. With an SD card in, they are saved in `/sdcard/msgs`, one file each, and come back after a restart or a new `make flash`, including which ones you have read. Without a card they are lost when it restarts.

To save memory, only the newest 10 messages show their pictures. The others say "Picture", and you can still open them. The original picture is saved on the card too, so it opens sharp. Messages from before that change (and all of them if there is no card) open the small version, enlarged. Audio is loaded from the card when you click it. Without a card, only the newest 5 messages keep their audio.

### `POST /ask`

```json
{ "question": "Deploy to staging?", "choices": ["Yes", "No"], "timeout": 120, "sound": "chime" }
```

1 to 6 choices. The question takes over the screen until it is answered. The request stays open until then, so set your client's timeout longer than `timeout` (5 to 3600 seconds, default 120). It returns one of:

```json
{ "answer": "Yes", "index": 0 }
{ "answer": null, "reason": "dismissed" }
{ "answer": null, "reason": "timeout" }
```

Only one question can be on screen at a time. A second one gets `409 Conflict`.

### `POST /listener`

```json
{ "url": "http://192.168.1.20:8787/voice" }
```

Tells the Watcher where to send hold to talk recordings. `watcher listen` does this for you every 30 seconds, and sends an empty `url` when it stops. The Watcher POSTs each recording there as `audio/wav`, with the same `Authorization` header, and expects `{"text": "...", "name": "Mac"}` back.

### `POST /book?id=XXXXXXXX`

Adds a book to the Books app, or replaces one with the same id (8 capital letters or digits). The body is a `.BOK` file of up to 16 MB, made by [tools/make_book.py](tools/make_book.py), which also describes the format. `watcher book` does all of this for you. The Watcher checks the whole file before it adds it, and answers 409 if that book is open.

### `GET /status`

```json
{ "name": "watcher", "ip": "192.168.1.40", "battery_percent": 96, "charging": false,
  "messages": 3, "unread": 1, "asking": false, "uptime_s": 5120 }
```

## Security notes

- The token is the only thing standing between your network and the Watcher's screen and speaker. Anyone who has it can send messages. Run `make wifi` again and delete the old `CONFIG_WATCHER_API_TOKEN` line from `sdkconfig` to make a new one.
- Traffic is plain HTTP, so keep it on a network you trust.
- The Wi-Fi password and token are built into the firmware, and are not stored in the Watcher's NVS.
- Messages, recordings and photos on the SD card are not encrypted, so anyone with the card can read them. To clear the messages, delete the card's `msgs` folder while the Watcher is off, or with the card in a computer.
