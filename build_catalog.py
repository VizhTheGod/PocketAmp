#!/usr/bin/env python3
"""
PocketAmp Theme & Skin Hub — Catalog Builder

Drop new items into `themes_src/`:
  - `themes_src/wsz/<skin>.wsz`        -> Winamp 2.x Classic skins
  - `themes_src/json/<theme_folder>/`  -> Custom JSON theme directories (must contain theme.json)
  - `themes_src/wallpapers/<name>.png` -> 480x272 PNG wallpapers
  - `themes_src/screenshots/`          -> Optional manual screenshots / real PSP photos
  - `themes_src/metadata.json`         -> Optional name/author/tags/screenshot overrides

Run:
  python3 build_catalog.py

Outputs:
  - `items/`       (downloadable .wsz, .zip, and .png files)
  - `previews/`    (480x272 preview PNGs + optimized extra photos)
  - `catalog.json` (static API consumed by the hub UI & future PSP client)
"""

import io
import json
import os
import re
import shutil
import zipfile
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent
SRC_DIR = ROOT / "themes_src"
ITEMS_DIR = ROOT / "items"
PREVIEWS_DIR = ROOT / "previews"
CATALOG_PATH = ROOT / "catalog.json"

PSP_W, PSP_H = 480, 272

INSTALL_PATHS = {
    "wsz": "ms0:/PSP/GAME/PocketAmp/themes/",
    "json": "ms0:/PSP/GAME/PocketAmp/themes/",
    "wallpaper": "ms0:/PSP/GAME/PocketAmp/wallpapers/",
}


def slugify(text: str) -> str:
    slug = re.sub(r"[^a-z0-9]+", "_", text.lower()).strip("_")
    return slug or "item"


def parse_hex_color(value: str, default=(0, 0, 0)):
    if not value:
        return default
    v = value.strip().lstrip("#")
    if len(v) == 6:
        try:
            return tuple(int(v[i : i + 2], 16) for i in (0, 2, 4))
        except ValueError:
            return default
    if len(v) == 8:
        # ARGB (used in PocketAmp theme.json e.g. #B00A0E17)
        try:
            a = int(v[0:2], 16)
            r = int(v[2:4], 16)
            g = int(v[4:6], 16)
            b = int(v[6:8], 16)
            return (r, g, b, a)
        except ValueError:
            return default
    return default


def find_zip_member(zf: zipfile.ZipFile, filename_lower: str):
    """Find a member in a .wsz/.zip archive, skipping macOS metadata and allowing image stem fallbacks."""
    stem_match = None
    target_stem, target_ext = os.path.splitext(filename_lower)
    img_exts = (".bmp", ".png", ".jpg", ".jpeg")

    for name in zf.namelist():
        if name.endswith("/"):
            continue
        norm = name.replace("\\", "/")
        parts = norm.split("/")
        if any(p == "__MACOSX" or p.startswith("._") for p in parts):
            continue
        base = parts[-1].lower()
        if base == filename_lower:
            return name
        if target_ext in img_exts or target_ext == "":
            b_stem, b_ext = os.path.splitext(base)
            if b_stem == target_stem and b_ext in img_exts and stem_match is None:
                stem_match = name
    return stem_match


def parse_pledit_txt(raw: bytes) -> dict:
    colors = {
        "normal": (0, 255, 0),
        "current": (255, 255, 255),
        "normalbg": (0, 0, 0),
        "selectedbg": (0, 0, 198),
    }
    text = raw.decode("latin-1", errors="ignore")
    for line in text.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            k = k.strip().lower()
            if k in colors:
                c = parse_hex_color(v.strip(), colors[k])
                colors[k] = c[:3]
    return colors


def render_wsz_preview(wsz_path: Path, out_path: Path) -> None:
    """Reconstruct PocketAmp's 480x272 3-window layout (Main + EQ + Playlist) from a .wsz archive."""
    canvas = Image.new("RGB", (PSP_W, PSP_H), (22, 22, 26))
    draw = ImageDraw.Draw(canvas)

    with zipfile.ZipFile(wsz_path, "r") as zf:
        def load_bmp(name_lower):
            member = find_zip_member(zf, name_lower)
            if not member:
                return None
            try:
                return Image.open(io.BytesIO(zf.read(member))).convert("RGBA")
            except Exception:
                return None

        main_img = load_bmp("main.bmp")
        eq_img = load_bmp("eqmain.bmp")
        pl_img = load_bmp("pledit.bmp")

        pl_colors = {
            "normal": (0, 255, 0),
            "current": (255, 255, 255),
            "normalbg": (12, 14, 18),
            "selectedbg": (0, 0, 180),
        }
        pledit_txt_member = find_zip_member(zf, "pledit.txt")
        if pledit_txt_member:
            pl_colors = parse_pledit_txt(zf.read(pledit_txt_member))

        # Slight background tint from skin's playlist background
        bg_r, bg_g, bg_b = pl_colors["normalbg"]
        frame_bg = (max(10, int(bg_r * 0.45)), max(10, int(bg_g * 0.45)), max(12, int(bg_b * 0.45)))
        draw.rectangle([0, 0, PSP_W, PSP_H], fill=frame_bg)

        left_x, top_y = 3, 20
        if main_img:
            main_crop = main_img.crop((0, 0, min(275, main_img.width), min(116, main_img.height)))
            canvas.paste(main_crop.convert("RGB"), (left_x, top_y))

        if eq_img:
            eq_crop = eq_img.crop((0, 0, min(275, eq_img.width), min(116, eq_img.height)))
            canvas.paste(eq_crop.convert("RGB"), (left_x, top_y + 116))

        # Reconstruct Playlist window on the right (196 x 232)
        pl_x, pl_y, pl_w, pl_h = 281, 20, 196, 232
        draw.rectangle([pl_x, pl_y, pl_x + pl_w - 1, pl_y + pl_h - 1], fill=pl_colors["normalbg"])

        if pl_img and pl_img.width >= 150 and pl_img.height >= 110:
            # Top bar (height 20)
            tl = pl_img.crop((0, 0, 25, 20))
            title = pl_img.crop((26, 0, 126, 20))
            tfill = pl_img.crop((127, 0, 152, 20))
            tr = pl_img.crop((153, 0, min(178, pl_img.width), 20))
            for tx in range(pl_x, pl_x + pl_w, 25):
                canvas.paste(tfill.convert("RGB"), (tx, pl_y))
            canvas.paste(tl.convert("RGB"), (pl_x, pl_y))
            canvas.paste(title.convert("RGB"), (pl_x + (pl_w - 100) // 2, pl_y))
            canvas.paste(tr.convert("RGB"), (pl_x + pl_w - tr.width, pl_y))

            # Left/Right side borders (height 29 tiles)
            lside = pl_img.crop((0, 42, 12, 71))
            rside = pl_img.crop((31, 42, 51, 71))
            for ty in range(pl_y + 20, pl_y + pl_h - 38, 29):
                canvas.paste(lside.convert("RGB"), (pl_x, ty))
                canvas.paste(rside.convert("RGB"), (pl_x + pl_w - 20, ty))

            # Bottom bar (height 38)
            bl = pl_img.crop((0, 72, min(110, pl_img.width), 110))
            br_w = min(90, pl_img.width - 126) if pl_img.width > 126 else 0
            canvas.paste(bl.convert("RGB"), (pl_x, pl_y + pl_h - 38))
            if br_w > 0:
                br = pl_img.crop((pl_img.width - br_w, 72, pl_img.width, 110))
                canvas.paste(br.convert("RGB"), (pl_x + pl_w - br_w, pl_y + pl_h - 38))

        # Sample playlist tracks so the preview feels alive like a real PSP capture
        font = ImageFont.load_default()
        sample_tracks = [
            ("1. PocketAmp Intro", "0:42"),
            ("2. Midnight City.flac", "4:03"),
            ("3. Rainy Shibuya.mp3", "3:36"),
            ("4. Neon Highway.m4a", "3:54"),
            ("5. Tape Loop #04.flac", "2:48"),
            ("6. Cassette Dreams", "4:15"),
            ("7. Lo-Fi UMD Spin", "3:12"),
            ("8. Late Night PSP", "3:29"),
            ("9. Afterglow.flac", "5:01"),
        ]
        row_y = pl_y + 26
        for idx, (title_txt, dur) in enumerate(sample_tracks):
            if row_y + 15 > pl_y + pl_h - 42:
                break
            if idx == 3:
                draw.rectangle([pl_x + 12, row_y - 1, pl_x + pl_w - 22, row_y + 13], fill=pl_colors["selectedbg"])
                col = pl_colors["current"]
            else:
                col = pl_colors["normal"]
            draw.text((pl_x + 15, row_y + 1), title_txt[:22], fill=col, font=font)
            draw.text((pl_x + pl_w - 48, row_y + 1), dur, fill=col, font=font)
            row_y += 17

    out_path.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out_path, "PNG", optimize=True)


def render_json_theme_preview(theme_dir: Path, out_path: Path) -> None:
    """Render a 480x272 preview from a JSON theme's theme.json and assets."""
    theme_json_path = theme_dir / "theme.json"
    data = json.loads(theme_json_path.read_text(encoding="utf-8"))
    np_cfg = data.get("screens", {}).get("now_playing", {})
    bg_col = parse_hex_color(np_cfg.get("bg_color", "#101014"), (16, 16, 20))[:3]
    canvas = Image.new("RGBA", (PSP_W, PSP_H), (*bg_col, 255))

    bg_img_rel = np_cfg.get("bg_image")
    if bg_img_rel and (theme_dir / bg_img_rel).is_file():
        bg_img = Image.open(theme_dir / bg_img_rel).convert("RGBA").resize((PSP_W, PSP_H))
        canvas.alpha_composite(bg_img)

    overlay = Image.new("RGBA", (PSP_W, PSP_H), (0, 0, 0, 0))
    draw = ImageDraw.Draw(overlay)
    font = ImageFont.load_default()

    sample_vars = {
        "codec": "FLAC",
        "sample_rate": "44100",
        "sample_rate_khz": "44",
        "sample_rate_khz_tag": "44.1kHz",
        "bitrate": "920",
        "channels": "STEREO",
        "bit_depth": "16",
        "clock": "20:45",
        "battery": "88%",
        "title": "MIDNIGHT DRIVE",
        "artist": "NEON ARCHIVE",
        "album": "NIGHT CITY VOL. 2",
        "state": "PLAY",
        "track": "04",
        "track_num": "04",
        "track_total": "12",
        "elapsed": "01:42",
        "time_elapsed": "01:42",
        "duration": "04:18",
    }

    def get_preview_font(size: int, face: str = "sans"):
        font_candidates = {
            "mono": [
                "/System/Library/Fonts/Menlo.ttc",
                "/System/Library/Fonts/Courier.ttc",
                "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
            ],
            "serif": [
                "/System/Library/Fonts/Georgia.ttf",
                "/System/Library/Fonts/Times.ttc",
                "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf",
            ],
            "sans": [
                "/System/Library/Fonts/Helvetica.ttc",
                "/System/Library/Fonts/SFNS.ttf",
                "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
            ],
        }
        for path in font_candidates.get(face, font_candidates["sans"]) + font_candidates["sans"]:
            if os.path.isfile(path):
                try:
                    return ImageFont.truetype(path, max(8, size))
                except Exception:
                    continue
        return font

    for el in np_cfg.get("elements", []):
        if el.get("view") not in (None, "cover"):
            continue
        if el.get("show_on_select"):
            continue
        etype = el.get("type")
        x, y = int(el.get("x", 0)), int(el.get("y", 0))
        w, h = int(el.get("w", 0)), int(el.get("h", 0))

        if etype == "rect":
            fill_c = parse_hex_color(el.get("color", "#80000000"), (0, 0, 0, 128))
            if len(fill_c) == 3:
                fill_c = (*fill_c, 255)
            border_c = parse_hex_color(el.get("border_color", ""), None) if el.get("border_color") else None
            if border_c and len(border_c) == 3:
                border_c = (*border_c, 255)
            bw = int(el.get("border_width", 1)) if border_c else 0
            rad = int(el.get("radius", 0))
            if rad > 0:
                draw.rounded_rectangle([x, y, x + w, y + h], radius=rad, fill=fill_c, outline=border_c, width=bw)
            else:
                draw.rectangle([x, y, x + w, y + h], fill=fill_c, outline=border_c, width=bw)

        elif etype == "album_art":
            fb = el.get("fallback")
            if fb and (theme_dir / fb).is_file():
                art = Image.open(theme_dir / fb).convert("RGBA").resize((w, h), Image.Resampling.LANCZOS)
            else:
                art = Image.new("RGBA", (max(1, w), max(1, h)), (35, 45, 70, 255))
            rad = int(el.get("radius", 0))
            if el.get("circle") or rad > 0:
                mask = Image.new("L", (w, h), 0)
                md = ImageDraw.Draw(mask)
                if el.get("circle"):
                    md.ellipse([0, 0, w - 1, h - 1], fill=255)
                else:
                    md.rounded_rectangle([0, 0, w - 1, h - 1], radius=rad, fill=255)
                art_masked = Image.new("RGBA", (w, h), (0, 0, 0, 0))
                art_masked.paste(art, (0, 0), mask)
                art = art_masked
            overlay.alpha_composite(art, (x, y))

        elif etype == "image":
            src = el.get("src")
            if src and (theme_dir / src).is_file():
                im = Image.open(theme_dir / src).convert("RGBA")
                if w > 0 and h > 0:
                    im = im.resize((w, h), Image.Resampling.LANCZOS)
                alpha_val = int(el.get("alpha", 255))
                if alpha_val < 255:
                    a = im.getchannel("A").point(lambda p: (p * alpha_val) // 255)
                    im.putalpha(a)
                overlay.alpha_composite(im, (x, y))

        elif etype == "state_icon":
            states = el.get("states", {})
            src = states.get("playing") or next(iter(states.values()), None)
            if src and (theme_dir / src).is_file():
                im = Image.open(theme_dir / src).convert("RGBA")
                if w > 0 and h > 0:
                    im = im.resize((w, h), Image.Resampling.LANCZOS)
                overlay.alpha_composite(im, (x, y))

        elif etype == "visualizer":
            bars = int(el.get("bars", 16))
            gap = int(el.get("gap", 2))
            bar_col = parse_hex_color(el.get("color", "#00E5FF"), (0, 229, 255))[:3]
            peak_col = parse_hex_color(el.get("peak_color", "#FFFFFF"), (255, 255, 255))[:3]
            heights = [0.35, 0.55, 0.8, 0.65, 0.92, 0.72, 0.58, 0.84, 0.95, 0.7, 0.5, 0.68, 0.45, 0.6, 0.38, 0.28]
            bw = max(2, (w - gap * (bars - 1)) // max(1, bars))
            for i in range(bars):
                bh = int(h * heights[i % len(heights)])
                bx = x + i * (bw + gap)
                by = y + h - bh
                draw.rectangle([bx, by, bx + bw, y + h], fill=(*bar_col, 230))
                draw.rectangle([bx, max(y, by - 3), bx + bw, max(y, by - 1)], fill=(*peak_col, 255))

        elif etype == "progress_bar":
            bg_raw = el.get("bg_color", "#33FFFFFF")
            bh = max(h, 3)
            rad = bh // 2 if el.get("rounded") else 0
            if bg_raw and str(bg_raw).lower() != "none":
                bg = parse_hex_color(bg_raw, (50, 60, 80, 120))
                if len(bg) == 3:
                    bg = (*bg, 255)
                if rad > 0:
                    draw.rounded_rectangle([x, y, x + w, y + bh], radius=rad, fill=bg)
                else:
                    draw.rectangle([x, y, x + w, y + bh], fill=bg)
            fg = parse_hex_color(el.get("fill_color") or el.get("fg_color", "#00E5FF"), (0, 229, 255))[:3]
            fw = int(w * 0.42)
            if rad > 0:
                draw.rounded_rectangle([x, y, x + fw, y + bh], radius=rad, fill=(*fg, 255))
            else:
                draw.rectangle([x, y, x + fw, y + bh], fill=(*fg, 255))
            tr = int(el.get("thumb_radius", 0))
            if tr > 0:
                tc = parse_hex_color(el.get("thumb_color", "#FFFFFF"), (255, 255, 255))[:3]
                cx, cy = x + fw, y + bh // 2
                draw.ellipse([cx - tr, cy - tr, cx + tr, cy + tr], fill=(*tc, 255))

        elif etype == "page_dots":
            count = int(el.get("count", 3))
            r = int(el.get("radius", 3))
            gap = int(el.get("gap", 10))
            dc = parse_hex_color(el.get("color", "#666666"), (102, 102, 102))[:3]
            ac = parse_hex_color(el.get("active_color", "#FFFFFF"), (255, 255, 255))[:3]
            for i in range(count):
                cx = x + i * gap
                col = ac if i == 0 else dc
                draw.ellipse([cx - r, y - r, cx + r, y + r], fill=(*col, 255))

        elif etype == "text":
            raw_txt = el.get("content") or el.get("text") or ""
            txt = raw_txt
            for k, v in sample_vars.items():
                txt = txt.replace("{" + k + "}", v)
            if txt:
                col = parse_hex_color(el.get("color", "#FFFFFF"), (255, 255, 255))[:3]
                base_sz = {"sm": 11, "md": 14, "lg": 18}.get(el.get("font", "sm"), 12)
                scale = float(el.get("scale", 1.0))
                fnt = get_preview_font(int(round(base_sz * scale)), el.get("face", "sans"))
                align = el.get("align", "left")
                max_w = int(el.get("max_w", 0))
                bbox = draw.textbbox((0, 0), str(txt), font=fnt)
                tw = bbox[2] - bbox[0]
                tx = x
                if align == "center" and max_w > 0:
                    tx = x + max(0, (max_w - tw) // 2)
                elif align == "right":
                    tx = x - tw
                draw.text((tx, y), str(txt), fill=(*col, 255), font=fnt)

    canvas.alpha_composite(overlay)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    canvas.convert("RGB").save(out_path, "PNG", optimize=True)


def optimize_extra_image(src_path: Path, out_path: Path, max_w: int = 960) -> None:
    im = Image.open(src_path).convert("RGB")
    if im.width > max_w:
        ratio = max_w / im.width
        im = im.resize((max_w, int(im.height * ratio)), Image.Resampling.LANCZOS)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    if out_path.suffix.lower() in (".jpg", ".jpeg"):
        im.save(out_path, "JPEG", quality=86, optimize=True)
    else:
        im.save(out_path, "PNG", optimize=True)


STARTER_PACK_PATH = ITEMS_DIR / "pocketamp_starter_pack.zip"

STARTER_PACK_CURATED = {
    "json": [
        "ipod_classic",
        "cassette_deck",
        "sony_walkman_lcd",
        "minimal_obsidian",
        "vinyl_card",
        "gramophone_noir",
        "winamp_modern",
    ],
    "wsz": [
        "Winamp_Classic.wsz",
        "Amp_Cobalt.wsz",
        "Super_Mario_Land.wsz",
        "Rei_Ayanami_Akarui_Skin.wsz",
    ],
    "wallpapers": [
        "xmb_cobalt_wave.png",
        "frutiger_aqua_glass.png",
        "lofi_rainy_shibuya.png",
        "minimal_obsidian_grain.png",
        "pixel_sunset_rooftop.png",
        "y2k_chrome_grid.png",
        "retro_wave.png",
        "cyber_grid.png",
    ],
}


def build_starter_pack() -> None:
    """Build items/pocketamp_starter_pack.zip with a clean PSP/GAME/PocketAmp/{themes,wallpapers} bundle."""
    STARTER_PACK_PATH.parent.mkdir(parents=True, exist_ok=True)
    added_themes = 0
    added_wsz = 0
    added_wps = 0

    with zipfile.ZipFile(STARTER_PACK_PATH, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        json_src = SRC_DIR / "json"
        for folder in STARTER_PACK_CURATED["json"]:
            theme_dir = json_src / folder
            if not (theme_dir / "theme.json").is_file():
                continue
            for file_path in sorted(theme_dir.rglob("*")):
                if file_path.is_file() and not file_path.name.startswith("."):
                    arcname = f"PSP/GAME/PocketAmp/themes/{folder}/{file_path.relative_to(theme_dir).as_posix()}"
                    zf.write(file_path, arcname)
            added_themes += 1

        wsz_src = SRC_DIR / "wsz"
        for fname in STARTER_PACK_CURATED["wsz"]:
            wsz_path = wsz_src / fname
            if wsz_path.is_file():
                zf.write(wsz_path, f"PSP/GAME/PocketAmp/themes/{fname}")
                added_wsz += 1

        wp_src = SRC_DIR / "wallpapers"
        for fname in STARTER_PACK_CURATED["wallpapers"]:
            wp_path = wp_src / fname
            if wp_path.is_file():
                zf.write(wp_path, f"PSP/GAME/PocketAmp/wallpapers/{fname}")
                added_wps += 1

    size_kb = round(STARTER_PACK_PATH.stat().st_size / 1024, 1)
    print(
        f"Built {STARTER_PACK_PATH.name} ({size_kb} KB): "
        f"{added_themes} JSON themes, {added_wsz} .wsz skins, {added_wps} wallpapers"
    )


def zip_json_theme(theme_dir: Path, zip_out: Path) -> None:
    zip_out.parent.mkdir(parents=True, exist_ok=True)
    folder_name = theme_dir.name
    with zipfile.ZipFile(zip_out, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for file_path in sorted(theme_dir.rglob("*")):
            if file_path.is_file() and not file_path.name.startswith("."):
                arcname = f"{folder_name}/{file_path.relative_to(theme_dir).as_posix()}"
                zf.write(file_path, arcname)


def build_catalog() -> None:
    ITEMS_DIR.mkdir(parents=True, exist_ok=True)
    PREVIEWS_DIR.mkdir(parents=True, exist_ok=True)

    meta_file = SRC_DIR / "metadata.json"
    meta_cfg = json.loads(meta_file.read_text(encoding="utf-8")) if meta_file.is_file() else {}
    ss_dir = SRC_DIR / "screenshots"

    catalog = []

    def copy_extras(item_id: str, extra_list):
        extras_out = []
        for idx, ex in enumerate(extra_list or []):
            src_name = ex["file"] if isinstance(ex, dict) else ex
            label = ex.get("label", f"Preview {idx + 2}") if isinstance(ex, dict) else f"Preview {idx + 2}"
            src_p = ss_dir / src_name
            if not src_p.is_file():
                continue
            ext = src_p.suffix.lower()
            out_name = f"{item_id}_extra_{idx + 1}{ext}"
            optimize_extra_image(src_p, PREVIEWS_DIR / out_name)
            extras_out.append({"url": f"previews/{out_name}", "label": label})
        return extras_out

    # 1. JSON Themes
    json_src = SRC_DIR / "json"
    if json_src.is_dir():
        for theme_dir in sorted(p for p in json_src.iterdir() if p.is_dir() and not p.name.startswith(".")):
            tj = theme_dir / "theme.json"
            if not tj.is_file():
                continue
            tinfo = json.loads(tj.read_text(encoding="utf-8")).get("meta", {})
            ov = meta_cfg.get("json", {}).get(theme_dir.name, {})
            item_id = f"json_{slugify(theme_dir.name)}"
            zip_name = f"{theme_dir.name}.zip"
            zip_path = ITEMS_DIR / zip_name
            zip_json_theme(theme_dir, zip_path)

            preview_path = PREVIEWS_DIR / f"{item_id}.png"
            manual_ss = ov.get("screenshot")
            if manual_ss and (ss_dir / manual_ss).is_file():
                im = Image.open(ss_dir / manual_ss).convert("RGB").resize((PSP_W, PSP_H), Image.Resampling.LANCZOS)
                im.save(preview_path, "PNG", optimize=True)
            else:
                render_json_theme_preview(theme_dir, preview_path)

            catalog.append({
                "id": item_id,
                "name": ov.get("name") or tinfo.get("name", theme_dir.name).title(),
                "type": "json",
                "author": ov.get("author") or tinfo.get("author", "Community"),
                "tags": ov.get("tags", ["Minimal"]),
                "preview": f"previews/{item_id}.png",
                "extra_previews": copy_extras(item_id, ov.get("extra_screenshots")),
                "download_url": f"items/{zip_name}",
                "size_kb": round(zip_path.stat().st_size / 1024, 1),
                "install_path": INSTALL_PATHS["json"],
            })

    # 2. Winamp Classic Skins (.wsz)
    wsz_src = SRC_DIR / "wsz"
    if wsz_src.is_dir():
        for wsz_file in sorted(p for p in wsz_src.iterdir() if p.is_file() and p.suffix.lower() == ".wsz"):
            ov = meta_cfg.get("wsz", {}).get(wsz_file.name, {})
            item_id = f"wsz_{slugify(wsz_file.stem)}"
            dest_wsz = ITEMS_DIR / wsz_file.name
            shutil.copy2(wsz_file, dest_wsz)

            preview_path = PREVIEWS_DIR / f"{item_id}.png"
            manual_ss = ov.get("screenshot")
            if manual_ss and (ss_dir / manual_ss).is_file():
                im = Image.open(ss_dir / manual_ss).convert("RGB").resize((PSP_W, PSP_H), Image.Resampling.LANCZOS)
                im.save(preview_path, "PNG", optimize=True)
            else:
                render_wsz_preview(wsz_file, preview_path)

            default_name = wsz_file.stem.replace("_", " ").replace("-", " - ").strip()
            catalog.append({
                "id": item_id,
                "name": ov.get("name") or default_name,
                "type": "wsz",
                "author": ov.get("author", "Winamp Archive"),
                "tags": ov.get("tags", ["Y2K", "Retro"]),
                "preview": f"previews/{item_id}.png",
                "extra_previews": copy_extras(item_id, ov.get("extra_screenshots")),
                "download_url": f"items/{wsz_file.name}",
                "size_kb": round(dest_wsz.stat().st_size / 1024, 1),
                "install_path": INSTALL_PATHS["wsz"],
            })

    # 3. Wallpapers (.png)
    wp_src = SRC_DIR / "wallpapers"
    if wp_src.is_dir():
        for wp_file in sorted(p for p in wp_src.iterdir() if p.is_file() and p.suffix.lower() in (".png", ".jpg", ".jpeg")):
            ov = meta_cfg.get("wallpapers", {}).get(wp_file.name, {})
            item_id = f"wp_{slugify(wp_file.stem)}"
            dest_wp = ITEMS_DIR / wp_file.name
            shutil.copy2(wp_file, dest_wp)

            preview_path = PREVIEWS_DIR / f"{item_id}.png"
            im = Image.open(wp_file).convert("RGB").resize((PSP_W, PSP_H), Image.Resampling.LANCZOS)
            im.save(preview_path, "PNG", optimize=True)

            default_name = wp_file.stem.replace("_", " ").title()
            catalog.append({
                "id": item_id,
                "name": ov.get("name") or default_name,
                "type": "wallpaper",
                "author": ov.get("author", "Community"),
                "tags": ov.get("tags", ["Retro"]),
                "preview": f"previews/{item_id}.png",
                "extra_previews": copy_extras(item_id, ov.get("extra_screenshots")),
                "download_url": f"items/{wp_file.name}",
                "size_kb": round(dest_wp.stat().st_size / 1024, 1),
                "install_path": INSTALL_PATHS["wallpaper"],
            })

    build_starter_pack()

    CATALOG_PATH.write_text(json.dumps(catalog, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"Built catalog.json with {len(catalog)} items:")
    for item in catalog:
        extras = f" (+{len(item['extra_previews'])} extra)" if item["extra_previews"] else ""
        print(f"  - [{item['type']:9s}] {item['name']} ({item['size_kb']} KB){extras}")


if __name__ == "__main__":
    build_catalog()
