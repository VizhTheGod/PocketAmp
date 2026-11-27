# 2TUFF.wav (Fork by Vizh)

A homebrew music player for the Sony PSP, forked from [ZaidRaed4/2TUFF.wav](https://github.com/ZaidRaed4/2TUFF.wav) with expanded codec support, a JSON custom theme engine, native Winamp Classic (`.wsz`) skin loading, and full Unicode / CJK / Vietnamese text rendering.

## What is New in This Fork

* **Multi-format Audio Playback**:
  * **MP3**: Hardware decoded via `sceMp3`.
  * **FLAC**: Lossless decoding via `dr_flac`.
  * **M4A (AAC)**: Hardware decoded via `sceAudiocodec`.
  * **M4A (ALAC)**: Apple Lossless decoding support.
* **Winamp Classic Skins (`.wsz`)**: Drop any standard Winamp 2.x `.wsz` skin archive into `themes/` and use it right away, complete with bitmap digits, spectrum/oscilloscope visualizers, scrolling title marquee, EQ panel, and side-by-side playlist window.
* **Custom JSON Theme Engine**: Create complete custom UI layouts using a `theme.json` manifest and PNG assets. Supports spinning vinyl records, tonearms, custom progress bars, multi-page views (cover, synced lyrics, visualizer), state icons, and embedded track lists.
* **Full UTF-8 & Fallback Font Rendering**: Renders Vietnamese, Chinese, Japanese, Korean, and other Unicode characters cleanly when `assets/fallback.ttf` is present.
* **PNG & JPEG Cover Art**: Supports both JPEG and PNG album covers (embedded inside audio tags or placed as `cover.jpg` / `cover.png` in album folders).
* **Custom Wallpapers**: Place 480x272 PNG backgrounds into `wallpapers/` to customize built-in themes.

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

1. Copy the app folder to `PSP/GAME/` on your Memory Stick (`ms0:`) or PSP Go internal storage (`ef0:`):

```text
ms0:/PSP/GAME/2TUFFwav/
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

2. Place your music files (`.mp3`, `.flac`, `.m4a`) inside `ms0:/MUSIC/`.
   * You can organize tracks by album folders, nested directory trees (accessible under the **TREES** tab), `.m3u` / `.m3u8` / `.pls` playlists, or loose files.
   * For synced lyrics, place a `.lrc` file next to the audio file with the same filename (`song.flac` and `song.lrc`).

3. Launch **2TUFF.wav** from the PSP Game menu.

## Controls

### Library & Track List
* **D-Pad Up / Down**: Move selection
* **D-Pad Left / Right**: Jump page (or step out/in when browsing folder trees)
* **Cross (X)**: Open album/folder or play selected track
* **Circle (O)**: Go back
* **Square**: Cycle library tabs (Albums / Playlists / Trees)
* **Triangle**: Open Settings (change Themes, Fonts, Wallpapers, Cover Styles)
* **Select**: Toggle Favorite on the highlighted track (or open Controls help in top-level Library)
* **L + Square**: Toggle Shuffle

### Now Playing
* **Cross (X)**: Play / Pause
* **D-Pad Left / Right**: Seek backward / forward 5 seconds
* **L / R Triggers**: Previous / Next track
* **D-Pad Up / Down**: Adjust software volume (or navigate the embedded track list in split-screen themes and `.wsz` skins)
* **Square**: Cycle views (Cover Art / Visualizer / Synced Lyrics)
* **Triangle**: Cycle Repeat mode (Off / All / One)
* **Select**: Favorite / Unfavorite current track
* **Circle (O)**: Return to track list

## Adding Winamp Skins (`.wsz`) and Wallpapers

### Winamp 2.x Skins (`.wsz`)
You do not need to extract or convert `.wsz` files:
1. Download any classic Winamp 2.x skin (`.wsz` format, for example from the Winamp Skin Museum).
2. Copy the `.wsz` file directly into `ms0:/PSP/GAME/2TUFFwav/themes/`.
3. Open **Settings** (Triangle) in the player and cycle the **THEME** option to select your `.wsz` skin.

### Custom Wallpapers
1. Prepare a `480x272` PNG image.
2. Copy it into `ms0:/PSP/GAME/2TUFFwav/wallpapers/`.
3. Open **Settings** (Triangle) and cycle the **WALLPAPER** option when using any built-in theme.

## Creating a Custom JSON Theme

In addition to built-in palettes and `.wsz` skins, you can build custom layouts by creating a folder under `themes/<your_theme_name>/` containing a `theme.json` file and your PNG assets.

### Folder Layout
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

### Example `theme.json` Structure
All screen coordinates use the native PSP resolution of `480x272`.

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

### Supported Element Types in `now_playing.elements`
* **`image`**: Draws a PNG sprite. Supports `x`, `y`, `w`, `h`, `alpha` (0 to 255), and rotation via `spin_rpm` and `spin_when_playing`.
* **`album_art`**: Renders the current track cover art. Supports `circle` (true/false), `radius` (rounded corners), `shadow`, `dither`, `spin_rpm`, `spin_when_playing`, and `fallback`.
* **`rect`**: Draws a solid or rounded rectangle (`x`, `y`, `w`, `h`, `radius`, `color`, `shadow`).
* **`text`**: Renders dynamic text strings.
  * Placeholders: `{title}`, `{artist}`, `{album}`, `{elapsed}`, `{duration}`, `{codec}`, `{sample_rate_khz_tag}`, `{clock}`, `{battery}`, `{track_num}`, `{track_total}`.
  * Properties: `face` (`sans`, `serif`, `mono`, `gramo`, `hand`), `font` (`sm`, `md`, `lg`), `color`, `scale`, `align` (`left`, `center`, `right`), `max_w`, `scroll` (true/false), `shadow`.
* **`progress_bar`**: Renders the playback seek bar. Supports `bg_color`, `fill_color`, `rounded`, `thumb_image` (`thumb_w`, `thumb_h`) or circle thumb (`thumb_radius`, `thumb_color`, `halo_radius`, `halo_color`).
* **`state_icon`**: Displays different PNG sprites based on player state (`bind`: `"playback"`, `"favorite"`, `"shuffle"`, `"repeat"`).
* **`track_list`**: Embeds an interactive playlist right on the Now Playing screen (see `themes/gramophone_noir/theme.json` for a complete example).
* **`lyrics`**: Displays synced `.lrc` lyrics (`x`, `y`, `w`, `h`, `color`, `active_color`, `align`, `empty_text`).
* **`visualizer`**: Embeds a real-time spectrum or waveform visualizer (`style`: `"bars"` or `"wave"`, `bars`, `gap`, `color`, `peak_color`).
* **`page_dots`**: Indicator dots when using multiple views (`"view": "cover"`, `"view": "lyrics"`, `"view": "viz"` toggled with Square).

Check the included folders inside `themes/` (`gramophone_noir`, `vinyl_card`, `winamp_modern`, `win95_cdplayer`, `cyberpunk`) for complete working templates.

## Building from Source

Requires [PSPDEV](https://pspdev.github.io/) toolchain installed with `psp-config` in your `PATH`:

```bash
./build.sh
```

This compiles the source and produces `EBOOT.PBP` in the project root.

## Credits

* Original **2TUFF.wav** concept, UI, and engine by [ZaidRaed4](https://github.com/ZaidRaed4/2TUFF.wav).
* Fork features (FLAC/M4A/ALAC decoding, JSON Theme Engine, Winamp `.wsz` loader, Unicode font fallback) by **Vizh**.
* Third-party libraries and font licenses are documented in [licenses/README.md](licenses/README.md).
