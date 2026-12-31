# Bloodym

**YouTube Music without the browser.** A fast native player for Mac and Linux, with a desktop window, a terminal interface and its own audio engine.

[![Watch the Bloodym launch video](docs/images/video.jpg)](https://github.com/gusquadri/bloodym/releases/download/v1.0.0/bloodym-launch.mp4)

[Watch the launch video](https://github.com/gusquadri/bloodym/releases/download/v1.0.0/bloodym-launch.mp4): 44 seconds, with sound.

![Bloodym's home page](docs/images/home.png)

- **Fast.** The app opens and draws its home page in about 0.1 seconds, and a skip silences the old song at once.
- **An audio engine that keeps playing.** It rides out dropped connections and lost speakers, and carries on from where you last heard it.
- **Your music, as you left it.** Sign in to get your own home page, playlists, likes and Premium quality, or just listen as a guest.
- **It keeps playing.** Start a radio from any song, artist, album or playlist, and similar songs follow after the last one of a playlist too.
- **Lyrics that follow the song**, in the side drawer or on a full Now Playing page.
- **Built for the keyboard.** `⌘K` finds any song, playlist or command.
- **At home on the Mac.** Media keys and macOS's Now Playing controls work, and your session stays in the Keychain.
- **Small.** The Mac download is about 5 MB. No Electron, and no web page behind the player.

| Now Playing | Playlist and lyrics |
| --- | --- |
| ![Now Playing page with lyrics](docs/images/stage.png) | ![Playlist with the lyrics drawer](docs/images/lyrics.png) |

The covers in these pictures are samples.

## Speed

Measured on an Apple M4 with `scripts/perf-desktop`, the middle of three runs:

| | |
| --- | --- |
| Start the app, draw the home page and save a picture of it | 103 ms |
| First sound of a song, from a server 40 ms away | 53 ms |
| Engine stopped after a skip or stop | 0.13 ms |
| Jump to another part of the song, from the same server | 122 ms |
| Memory while opening, at its highest | 116 MB |

The test uses local samples and a simulated sound device, so YouTube's response time and the delay of your speakers come on top.

## The audio engine

Bloodym does not hand playback to a browser or a media player. Its engine is under 2,000 lines of C: FFmpeg decodes, and everything around it is written for streaming music.

- **Plays early, then reads ahead.** Sound starts while the song is still arriving. After that it keeps up to 2 MB ready, about a minute at Premium's 256 kbps.
- **Looks up the next song early**, so its address is ready when this one ends.
- **Survives a bad network.** A lost connection resumes at the exact byte with growing pauses between tries, while the music already loaded keeps playing.
- **Survives a lost speaker.** If the sound output fails, it opens the output again and replays from the last moment you heard.
- **Never waits for the network to obey.** Pause, skip and seek interrupt whatever it is doing.
- **Keeps honest time.** The clock subtracts the delay of your sound device, so lyrics match what you hear.

It plays straight to AudioToolbox on the Mac and PulseAudio or PipeWire on Linux. The tests break streams, stall servers and take sound devices away on purpose.

## Install

**Mac** (Apple Silicon, macOS 15 or later): download `Bloodym.dmg` from the [latest release](https://github.com/gusquadri/bloodym/releases/latest), open it and drag Bloodym to Applications.

The Mac app updates itself. It asks GitHub for a newer version when it opens and every hour after that, and a button above your account downloads it and restarts the app when you say so. It installs only versions signed by the same developer. The request says nothing about you or your music.

**Linux** (Ubuntu 24.04 or later, Debian 13 or later): download the file for your processor from the [latest release](https://github.com/gusquadri/bloodym/releases/latest), `Bloodym-amd64.deb` for Intel and AMD with AVX2 or `Bloodym-arm64.deb` for Armv8.2 with dot product, such as a Raspberry Pi 5. Then install it:

```sh
sudo apt install ./Bloodym-*.deb
```

Bloodym is then in your applications menu, and `bloodym` starts the terminal version. The app asks GitHub for a newer version when it opens and every hour after that, and a button above your account opens the download page. Install the newer file the same way, then reopen Bloodym. On other systems, build it from source as described below.

## Build from source

Bloodym is written in [Blood](https://blood-lang.org) `0.0.28`.

### Mac

Install Blood, the Xcode Command Line Tools and FFmpeg (`brew install ffmpeg`), then:

```sh
blood build gui.main --opt 3 -o out/bloodym-gui && ./out/bloodym-gui
blood build bloodym.main --opt 3 -o out/bloodym && ./out/bloodym
```

The first line is the desktop app, the second the terminal one. Signing in needs the packaged app: `scripts/package-macos` builds it as `out/Bloodym.dmg`.

### Linux

The dev container has everything needed:

```sh
devcontainer up --workspace-folder .
devcontainer exec --workspace-folder . blood build gui.main --opt 3 -o out/bloodym-gui
devcontainer exec --workspace-folder . ./out/bloodym-gui
```

Use `bloodym.main` and `out/bloodym` for the terminal version.

Signing in needs `bloodym-signin` next to the desktop app, and a desktop session with a keyring, so run the app outside the container. Premium's 256 kbps streams need `bloodym-unlock` next to it too:

```sh
sudo apt install python3-gi gir1.2-gtk-3.0 gir1.2-webkit2-4.1 gir1.2-secret-1
install -m 755 linux/bloodym-signin linux/bloodym-unlock out/
./out/bloodym-gui
```

The package names are for Ubuntu and Debian. The session is kept in your keyring. Without `bloodym-signin` the app opens as a guest.

If [yt-dlp](https://github.com/yt-dlp/yt-dlp) is installed, Bloodym falls back to it for songs it cannot open itself.

#### Processors without AVX2

Blood builds for x86-64-v3 by default, so on an older Intel or AMD processor, such as a Celeron N3350, the released package stops with "Illegal instruction". Set `BLOOD_CPU` to build a package for x86-64-v2. The compiler itself needs AVX2, so build on a newer computer:

```sh
docker build -t bloodym-dev .devcontainer
docker run --rm --user root -e HOME=/home/ubuntu -e BLOOD_CPU=x86-64-v2 -v "$PWD:/work" -w /work bloodym-dev \
  bash -ec 'blood pkg fetch
    scripts/ffmpeg
    ln -sfn "$PWD"/out/ffmpeg/lib/lib* /usr/local/lib/
    CPATH="$PWD/out/ffmpeg/include" scripts/package-linux'
```

Then install `out/Bloodym-amd64.deb` on the older one.

### Try it offline

`--demo fixtures` opens either interface with sample data. `./out/bloodym --search "clair de lune"` prints search results and exits.

## Keys

In the desktop app, `⌘` on a Mac is `Ctrl` on Linux:

| Key | Action |
| --- | --- |
| `⌘K` / `⌘L` | Command palette / search |
| `⌘1` / `⌘2` | Home / Liked Songs |
| `⌘[` / `⌘]` | Back / forward |
| `I` | Now Playing page |
| `Q` / `L` | Queue / lyrics drawer |
| Right click, `O` or `Shift F10` | Options for a song, artist, album or playlist: start a radio, play it next, add it to the queue, go to the artist or album. The keys take the row picked with the arrows or the card focused with `Tab` |
| `Page Up` / `Page Down` | Scroll the page |
| `Shift R` | Start a radio from the picked song, or from the one that plays |
| `Alt ↑` / `Alt ↓` / `Delete` | Move or remove the focused song of the queue, which can also be dragged |

`Space`, `N`, `P`, `S`, `R`, `M`, `F` and `B` work as in the terminal, `A` and `Shift A` on the row picked with the arrows:

| Key | Action |
| --- | --- |
| `Ctrl+K` | Command palette |
| `/` | Search YouTube Music |
| `j` / `k` or `↑` / `↓` | Move selection |
| `Enter` | Play the selected track (from a search, its radio follows), or open the selected playlist, album or artist |
| `Esc` | Close the search box or palette, or go back to Home |
| `Space` | Play / pause |
| `n` / `p` | Next / previous track |
| `←` / `→` | Seek ±5s |
| `+` / `-` / `m` | Volume ±5% / mute |
| `s` / `r` | Shuffle / repeat |
| `f` / `F` | Like current / selected track |
| `a` / `A` | Add the selected track, album or playlist to the end of the queue / play it next |
| `R` | Start a radio from the selected track, artist, album or playlist |
| `o` | The same and more as a menu |
| `Tab` | Step into the queue and back: `J` / `K` move the song, `A` plays it next, `x` removes it |
| `1` / `3` | Home / Liked |
| `P` / `Q` / `L` | Now Playing / Queue / Lyrics drawer |
| `b` | Compact sidebar |
| `q` | Quit |

## Contributing

Run these before opening a pull request:

```sh
scripts/quality
blood test
```

`scripts/test-macos` tests the Mac helpers, `scripts/perf` measures speed, and `scripts/live-check` searches YouTube Music and plays a few seconds of a real song without sound. `./out/bloodym-gui --shot out/shots` saves pictures of the main screens.

- [Architecture](docs/architecture.md): how the packages fit together
- [Releasing](docs/releasing.md): how a signed Mac release is made

## License

[MIT](LICENSE). Parts by others are listed in [THIRD-PARTY.md](THIRD-PARTY.md). To report a security problem, see [SECURITY.md](SECURITY.md).

## Not affiliated with YouTube

Bloodym is an independent project. It is not made, endorsed or supported by YouTube or Google, and YouTube Music is a trademark of Google LLC. It uses YouTube's private interfaces, which can change or stop working at any time.
