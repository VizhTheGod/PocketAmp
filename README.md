# PocketAmp

A homebrew audio player for the Sony PSP, forked from [ZaidRaed4/2TUFF.wav](https://github.com/ZaidRaed4/2TUFF.wav) with expanded format support, a custom JSON theme engine, a native Winamp 2.x Classic (`.wsz`) skin loader, and full Unicode font rendering.

## Theme & Skin Hub

* **Browse & download** ready-made `.wsz` skins, custom JSON themes, and `480x272` wallpapers: [PocketAmp Theme & Skin Hub](https://vizhthegod.github.io/PocketAmp/)
* **Submit your own** themes, skins, or wallpapers (no pull request required): [Submit via Issue Form](https://github.com/VizhTheGod/PocketAmp/issues/new?template=submit-theme.yml)

## Features

* Audio formats:
  * MP3 hardware decoding via `sceMp3`.
  * FLAC lossless decoding via `libFLAC` (supports 16-bit and 24-bit files, with automatic downsampling for Hi-Res 88.2 / 96 / 192 kHz tracks).
  * M4A / AAC hardware decoding via `sceAudiocodec`, plus raw ADTS `.aac` streams.
  * Apple Lossless (ALAC) inside `.m4a` containers.
  * Opus decoding via `libopusfile` (native 48 kHz stereo output, Vorbis comments, and embedded `METADATA_BLOCK_PICTURE` cover art).
* Fast 3-tier library caching (`meta.cache`): reuses FAT directory stat data without per-track `sceIoGetstat` calls, caches folder fingerprint hashes for fast startup classification, and loads uncached metadata progressively without blocking on large 300+ track folders.
* Winamp 2.x Classic skins (`.wsz`): drop any `.wsz` archive into `themes/` and select it directly. The player unpacks the skin in a single pass (supporting `.bmp`, `.png`, and `.jpg` sheets) and reconstructs the 3-window layout (Main + live Equalizer + Playlist) across the full 480x272 screen with crisp native pixel Win95 font rendering.
* Custom JSON themes & visual options: build custom layouts via `theme.json`, use 480x272 PNG backgrounds in `wallpapers/`, enable album art blur backdrops, or override theme accent colors from the settings menu.
* 10-band Winamp-style Graphic EQ (`Preamp` + `60 Hz`–`16 kHz`, `-12` to `+12 dB`) with hardware-optimized TDF-II biquad DSP, smooth peak limiter, and 8 presets (`Off`, `Custom`, `Heavy`, `Pop`, `Jazz`, `Unique`, `Mega Bass`, `Rock`). Live-tunable via `D-Pad Up` (EQ Focus Mode) and `D-Pad Down` (quick preset cycle) on Now Playing, `L + R + Triangle` anywhere, or Settings (`Triangle`).
* Audioscrobbler `.scrobbler.log` support (Rockbox / Last.fm / ListenBrainz Portable Device Log v1.1): toggle `SCROBBLE: ON` in Settings to log played tracks to `ms0:/.scrobbler.log` (or `ef0:/.scrobbler.log`).
* Full Unicode & long filename support: renders Vietnamese (both NFC and NFD), Cyrillic (UTF-8 and CP1251), Japanese, Korean, and Chinese text via `assets/fallback.ttf`, paired with a direct FAT32 LFN reader.
* JPEG and PNG album art (embedded in tags or stored as `cover.jpg` / `cover.png` in the folder) and synced `.lrc` lyrics.

## Screenshots

### Direct Captures

| Gramophone Noir (JSON Theme) | Vinyl Card (JSON Theme) |
| :---: | :---: |
| ![Gramophone Noir](screenshots/gramophone_noir.png) | ![Vinyl Card](screenshots/vinyl_card.png) |

| Winamp Modern (JSON Theme) | Win95 CD Player (JSON Theme) |
| :---: | :---: |
| ![Winamp Modern](screenshots/winamp_modern.png) | ![Win95 CD Player](screenshots/win95_cdplayer.png) |

| Winamp Classic Skin (`Rei_Ayanami_Akarui_Skin.wsz`) | Winamp Classic Skin (`Tenchi Muyo - Aeka.wsz`) |
| :---: | :---: |
| ![Winamp Rei Skin](screenshots/wsz_rei.png) | ![Winamp Aeka Skin](screenshots/wsz_aeka.png) |

### Running on Real PSP Hardware

| Winamp Modern on PSP | Super Mario Land (`.wsz`) on PSP |
| :---: | :---: |
| ![PSP Hardware Winamp](screenshots/psp_hw_winamp.jpg) | ![PSP Hardware Mario](screenshots/psp_hw_mario.jpg) |

| Evangelion Rei Ayanami (`.wsz`) on PSP | Vinyl Card (M4A Playback) on PSP |
| :---: | :---: |
| ![PSP Hardware Rei](screenshots/psp_hw_rei.jpg) | ![PSP Hardware Vinyl](screenshots/psp_hw_vinyl.jpg) |

## Installation

1. Copy the `PocketAmp` folder to `PSP/GAME/` on your Memory Stick (`ms0:`) or PSP Go internal storage (`ef0:`):

```text
ms0:/PSP/GAME/PocketAmp/
  EBOOT.PBP
  assets/
    fallback.ttf
  themes/
    Winamp_Classic.wsz
    gramophone_noir/
    vinyl_card/
    win95_cdplayer/
    winamp_modern/
    cyberpunk/
  wallpapers/
    cyber_grid.png
    retro_wave.png
```

2. Put your audio files (`.mp3`, `.flac`, `.m4a`, `.aac`, `.opus`) inside `ms0:/MUSIC/`.
   * Tracks can be organized in album folders, nested directory trees (under the `TREES` tab), `.m3u` / `.m3u8` / `.pls` playlists, or placed as loose files.
   * For synced lyrics, place a `.lrc` file next to the track with the same filename (`track.flac` and `track.lrc`).

3. Launch PocketAmp from the PSP XMB Game menu.

## Controls

### Library & Track List
* `D-Pad Up / Down`: Move selection
* `D-Pad Left / Right`: Page jump (or step out/in when browsing folder trees)
* `Cross (X)`: Open selected item or start playback
* `Circle (O)`: Go back
* `Triangle`: Open Settings (pick Theme or Wallpaper from a scrollable list, adjust BG Dim, Accent color, Font, Equalizer, and Scrobbling)
* `Square`: Switch library tabs (Albums / Playlists / Trees)
* `Select`: Toggle Favorite star on a track (or open the Controls sheet at the top-level Library view)
* `L + Square`: Toggle Shuffle
* `R + Square`: Cycle Repeat mode (Off / All / One)

### Now Playing
* `Cross (X)`: Play / Pause
* `D-Pad Left / Right`: Seek backward / forward
* `L / R`: Previous / Next track
* `D-Pad Up`: Open **EQ Focus Mode** (`Left / Right` pick column, `Up / Down` tune `-12..+12 dB` live, `L / R` cycle presets, `Square` reset flat, `Circle` save & exit) — or scroll up when the Track Queue (`Square`) is open
* `D-Pad Down`: Quick-cycle Sound EQ presets (`Off`, `Custom`, `Heavy`, `Pop`, `Jazz`, `Unique`, `Mega Bass`, `Rock`) — or scroll down when the Track Queue (`Square`) is open
* `Triangle`: Switch view (Cover / Lyrics / Visualizer)
* `Square`: Open the Track Queue overlay (or browse tracks directly inside the `.wsz` Playlist window)
* `Select`: Toggle Favorite on the current track
* `L + R + Triangle`: Global EQ preset cycle
* `L + R + Select`: Hot-reload active theme from storage
* `Circle (O)`: Return to track list

## Winamp Skins (`.wsz`) & Wallpapers

Ready-made `.wsz` skins and `480x272` wallpapers are available on the [PocketAmp Theme & Skin Hub](https://vizhthegod.github.io/PocketAmp/), and community submissions are welcome via the [submission form](https://github.com/VizhTheGod/PocketAmp/issues/new?template=submit-theme.yml).

### Adding Winamp 2.x Skins
No conversion or extraction is required:
1. Grab any standard Winamp 2.x `.wsz` skin archive.
2. Copy the `.wsz` file into `ms0:/PSP/GAME/PocketAmp/themes/`.
3. Press `Triangle` in the player to open Settings, select `THEME`, and pick your `.wsz` file from the list.

### Adding Custom Wallpapers
1. Save a `480x272` PNG image into `ms0:/PSP/GAME/PocketAmp/wallpapers/`.
2. Open Settings (`Triangle`) and choose it under `WALLPAPER` (or select `ALBUM ART` to use a blurred backdrop of the current album cover).

## Custom JSON Themes

Browse community JSON themes on the [PocketAmp Theme & Skin Hub](https://vizhthegod.github.io/PocketAmp/) or share your own via the [submission form](https://github.com/VizhTheGod/PocketAmp/issues/new?template=submit-theme.yml). To build a custom layout, create a folder in `themes/<your_theme>/` with a `theme.json` file and PNG assets. All coordinates map directly to the PSP screen (`480x272`).

```text
themes/my_theme/
  theme.json
  bg.png
  bg_plain.png
  assets/
    vinyl_disc.png
    seek_thumb.png
    play_on.png
    pause_on.png
```

### Example `theme.json`

```json
{
  "meta": {
    "name": "MY CUSTOM THEME",
    "author": "YourName",
    "version": "1.0"
  },
  "screens": {
    "now_playing": {
      "bg_color": "#100C09",
      "bg_image": "bg.png",
      "elements": [
        {
          "type": "image",
          "src": "assets/vinyl_disc.png",
          "x": 10,
          "y": 10,
          "w": 200,
          "h": 200,
          "alpha": 255,
          "spin_rpm": 33.3,
          "spin_when_playing": true
        },
        {
          "type": "album_art",
          "x": 60,
          "y": 60,
          "w": 100,
          "h": 100,
          "circle": true,
          "spin_rpm": 33.3,
          "spin_when_playing": true,
          "fallback": "assets/default_cover.png"
        },
        {
          "type": "text",
          "content": "{title}",
          "face": "sans",
          "font": "lg",
          "x": 240,
          "y": 60,
          "max_w": 220,
          "color": "#FFFFFF",
          "align": "left",
          "scroll": true
        },
        {
          "type": "text",
          "content": "{artist}",
          "face": "sans",
          "font": "sm",
          "x": 240,
          "y": 85,
          "max_w": 220,
          "color": "#AAAAAA",
          "align": "left",
          "scroll": true
        },
        {
          "type": "progress_bar",
          "x": 240,
          "y": 130,
          "w": 200,
          "h": 4,
          "rounded": true,
          "bg_color": "#333333",
          "fill_color": "#FFFFFF",
          "style": "solid"
        }
      ]
    },
    "library": {
      "bg_color": "#100C09",
      "bg_image": "bg_plain.png",
      "dither_covers": false,
      "palette": {
        "text": "#EFE2C8",
        "text_dim": "#9C8565",
        "accent": "#E8BE74",
        "highlight_bg": "#2D2116",
        "highlight_text": "#F7D488",
        "border": "#3E2F20",
        "header_bg": "#1B140E",
        "header_text": "#EFE2C8"
      }
    }
  }
}
```

### Supported Element Types (`now_playing.elements`)
* `image`: PNG sprite with `x`, `y`, `w`, `h`, `alpha` (0-255), and optional turntable rotation (`spin_rpm`, `spin_when_playing`).
* `album_art`: Current track cover art with `circle`, `radius`, `shadow`, `dither`, `spin_rpm`, `spin_when_playing`, and `fallback`.
* `rect`: Solid or rounded rectangle (`x`, `y`, `w`, `h`, `radius`, `color`, `shadow`).
* `text`: Dynamic text label.
  * Placeholders: `{title}`, `{artist}`, `{album}`, `{elapsed}`, `{duration}`, `{codec}`, `{sample_rate_khz_tag}`, `{clock}`, `{battery}`, `{track_num}`, `{track_total}`.
  * Properties: `face` (`sans`, `serif`, `mono`, `gramo`, `hand`), `font` (`sm`, `md`, `lg`), `color`, `scale`, `align` (`left`, `center`, `right`), `max_w`, `scroll`, `shadow`.
* `progress_bar`: Seek bar with `bg_color`, `fill_color`, `rounded`, `thumb_image` (`thumb_w`, `thumb_h`) or circle thumb (`thumb_radius`, `thumb_color`, `halo_radius`, `halo_color`).
* `state_icon`: State-bound sprite (`bind`: `"playback"`, `"favorite"`, `"shuffle"`, `"repeat"`).
* `track_list`: Interactive playlist embedded in the Now Playing screen (see `themes/gramophone_noir/theme.json`).
* `lyrics`: Synced `.lrc` lyrics display (`x`, `y`, `w`, `h`, `color`, `active_color`, `align`, `empty_text`).
* `visualizer`: Real-time spectrum or oscilloscope (`style`: `"bars"` or `"wave"`, `bars`, `gap`, `color`, `peak_color`).
* `page_dots`: View indicator dots when toggling between `"view": "cover"`, `"view": "lyrics"`, and `"view": "viz"` with `Triangle`.

Refer to the bundled themes in `themes/` (`gramophone_noir`, `vinyl_card`, `winamp_modern`, `win95_cdplayer`, `cyberpunk`) for full examples.

## Building from Source

With the [PSPDEV](https://pspdev.github.io/) toolchain installed and `psp-config` in your `PATH`:

```bash
./build.sh
```

This builds the source and outputs `EBOOT.PBP` in the repository root.

## Credits

* Original 2TUFF.wav player and engine by [ZaidRaed4](https://github.com/ZaidRaed4/2TUFF.wav).
* PocketAmp expansion (`libFLAC` Hi-Res support, M4A/AAC/ALAC decoding, Opus decoding, 3-tier library caching, 10-band custom EQ DSP, `.scrobbler.log` scrobbling, JSON theme engine, full-screen Winamp `.wsz` loader, FAT32 LFN & Unicode font rendering) by Vizh.
* Font and library licenses are listed in [licenses/README.md](licenses/README.md).

## License

PocketAmp is released under the **PocketAmp Non-Commercial Attribution License** ([LICENSE](LICENSE)):
* Free to use, modify, fork, and share for personal and non-commercial community purposes.
* **Mandatory attribution**: Any fork, redistribution, or derivative work must clearly credit **Vizh** ([github.com/VizhTheGod/PocketAmp](https://github.com/VizhTheGod/PocketAmp)) and original base author **ZaidRaed4**.
* **Strictly non-commercial**: Selling this software, placing it behind paywalls, or bundling it on pre-loaded memory cards/consoles for profit is strictly prohibited without prior written permission from **Vizh**.

