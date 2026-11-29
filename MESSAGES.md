# Messages

The Watcher has a small HTTP API on your Wi-Fi. Anything that can make a web request can send it messages and questions: a security camera, a script, a cron job, a CI pipeline, or a Claude Code hook.

New messages pop up over whatever app is open, with a sound and (optionally) the LED in a colour of your choice. They collect in the **Messages** app, which is first on the home screen.

The API can only show things on the Watcher. It has no way to read the camera, microphone or SD card.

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

`say` uses the Mac's built-in text to speech (`say -v '?'` lists the voices, pick one with `--voice`). The words appear on screen too, and the Watcher plays the audio as soon as it arrives. Click the message in the feed to hear it again.

`send` options:

| Option | Meaning |
| --- | --- |
| `--from NAME` | Shown above the title, and in the banner |
| `--image FILE` | A JPEG to show with the message |
| `--audio FILE` | Audio to play when it arrives. A 16 bit WAV is sent as is. On macOS anything `afconvert` reads (MP3, M4A, AIFF and so on) is converted first. |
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

Large pictures are fine. A 1080p snapshot is shrunk to fit the screen on the Watcher. Progressive JPEGs are not supported, but cameras rarely produce them.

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

## Hold to talk

In the Messages app, hold the knob and speak. Let go and the recording goes to your Mac, which turns it into text and sends it back. It shows up as a message from "You", with the recording attached so you can hear what was heard. On the Mac, run:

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
- The conversation is kept in `~/Watcher/chat.log`, one line per turn. Claude sees the last 40 lines (`--context-lines`) each time, so it remembers what you were just talking about. Delete the file to start fresh.
- Claude works in `~/Watcher/claude` (`--chat-dir`). Without `--yolo` it cannot run tools that need permission, so it mostly just talks.
- Claude can show you a picture. Ask to see something and it adds a link to an image or to a web page about it, usually a Wikipedia article. The listener fetches the page's main picture, shrinks it, and sends it on the same message. Without `--yolo` Claude may use web search to find one, and nothing else.
- `--model`, `--effort`, `--voice` and `--rate` change the model, effort, macOS voice and speaking speed.

`--yolo` adds `--dangerously-skip-permissions`, so Claude can run commands and change files on your Mac without asking. Speech to text gets words wrong now and then, so only use it with a folder and an account you are happy for it to change:

```sh
tools/watcher listen --chat --yolo
```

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
  "audio": "<base64 WAV, optional>",
  "autoplay": true
}
```

`autoplay: false` (or `autoplay=0` in the query string) keeps audio from playing when it arrives. The message plays its `sound` and waits for a click.

Or send one attachment as the raw body, with the other fields in the query string:

- `Content-Type: image/jpeg`, up to 640 KB
- `Content-Type: audio/wav`, up to 2.6 MB (about 80 seconds at 16 kHz). It must be 16 bit PCM, mono or stereo, at 8, 11.025, 16, 22.05, 24, 32, 44.1 or 48 kHz. Stereo is mixed to mono.

At least one of `title`, `text`, an image or audio is required. Text can be up to 2000 characters and titles up to 100. Returns `{"id": 7}`.

The Watcher keeps the last 20 messages in memory, and they are cleared when it restarts. To save memory only the newest 10 keep their pictures and the newest 5 their audio. Older ones keep their text.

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

### `GET /status`

```json
{ "name": "watcher", "ip": "192.168.1.40", "battery_percent": 96, "charging": false,
  "messages": 3, "unread": 1, "asking": false, "uptime_s": 5120 }
```

## Security notes

- The token is the only thing standing between your network and the Watcher's screen and speaker. Anyone who has it can send messages. Run `make wifi` again and delete the old `CONFIG_WATCHER_API_TOKEN` line from `sdkconfig` to make a new one.
- Traffic is plain HTTP, so keep it on a network you trust.
- The Wi-Fi password and token are built into the firmware, and are not stored in the Watcher's NVS.
