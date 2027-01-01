#!/usr/bin/env python3
"""
X-Men vs. Street Fighter: Hyper Reborn — Clean-Room User Launcher (Spec 015)

Zero-dependency Python 3 + Tkinter GUI launcher supporting:
  - Source checkout (Linux/macOS/Windows) — read-only against repo, writes only to user data dir!
  - Linux portable AppImage ($APPIMAGE / $APPDIR)
  - Windows portable .exe (PyInstaller sys.frozen)

Strictly Clean-Room: never bundles or transmits Capcom ROMs, keys, or extracted assets,
and never modifies files inside the source repository.
"""

from __future__ import annotations

import json
import os
import platform
import queue
import re
import struct
import subprocess
import sys
import tempfile
import threading
import urllib.parse
import urllib.request
import webbrowser
import zipfile
import zlib
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path
from typing import Callable, Optional

REPO_ISSUES_URL = "https://github.com/VaGNaroK/X-Men_vs_Street_Fighter_Hyper_Reborn/issues/new"
REPO_RELEASES_API_URL = "https://api.github.com/repos/VaGNaroK/X-Men_vs_Street_Fighter_Hyper_Reborn/releases"
REPO_RELEASES_PAGE_URL = "https://github.com/VaGNaroK/X-Men_vs_Street_Fighter_Hyper_Reborn/releases"
REQUIRED_ASSETS = ("rom_data.bin", "gfx_4bpp.bin")
DEFAULT_VERSION = "0.3.0-beta.1"

BACKUP_ASSETS_WHITELIST = (
    "xmvsf_config.ini",
    "xmvsf_custom_palettes.ini",
    "xmvsf_patches.ini",
)
BACKUP_PROFILE_WHITELIST = (
    "xmvsf_identity.ini",
    "xmvsf_blocked.ini",
)


@dataclass(frozen=True)
class UpdateInfo:
    tag: str
    html_url: str
    title: str


def parse_semver_tuple(raw: str) -> tuple[int, int, int, int, int]:
    """Parse version string like 'v0.2.0-alpha.18' or '0.3.0-beta.1' into a sortable tuple.
    Order: alpha (1) < beta (2) < rc (3) < stable (4).
    """
    s = raw.strip().lstrip("vV")
    m = re.match(r"^(\d+)\.(\d+)\.(\d+)(?:-(alpha|beta|rc)\.?(\d+)?)?", s, re.IGNORECASE)
    if not m:
        return (0, 0, 0, 0, 0)
    maj, mn, pat = int(m.group(1)), int(m.group(2)), int(m.group(3))
    pre = (m.group(4) or "").lower()
    pre_num = int(m.group(5)) if m.group(5) else 0
    stage_rank = {"alpha": 1, "beta": 2, "rc": 3, "": 4}.get(pre, 0)
    return (maj, mn, pat, stage_rank, pre_num)


def check_latest_github_release(
    current_version: str,
    *,
    fetcher: Optional[Callable[[str, float], str]] = None,
    timeout: float = 4.0,
) -> Optional[UpdateInfo]:
    """Query GitHub Releases (including pre-releases) and return UpdateInfo if a newer version exists."""
    def _default_fetch(url: str, tmo: float) -> str:
        req = urllib.request.Request(
            url,
            headers={
                "Accept": "application/vnd.github+json",
                "User-Agent": f"XMVSF-Hyper-Reborn-Launcher/{current_version}",
            },
        )
        with urllib.request.urlopen(req, timeout=tmo) as resp:
            return resp.read().decode("utf-8", errors="replace")

    try:
        body = (fetcher or _default_fetch)(REPO_RELEASES_API_URL, timeout)
        releases = json.loads(body)
        if not isinstance(releases, list):
            return None
        cur_t = parse_semver_tuple(current_version)
        best: Optional[tuple[tuple[int, int, int, int, int], UpdateInfo]] = None
        for rel in releases:
            if not isinstance(rel, dict) or rel.get("draft"):
                continue
            tag = str(rel.get("tag_name", "")).strip()
            if not tag:
                continue
            rt = parse_semver_tuple(tag)
            if rt > cur_t and (best is None or rt > best[0]):
                url = str(rel.get("html_url") or REPO_RELEASES_PAGE_URL)
                title = str(rel.get("name") or tag)
                best = (rt, UpdateInfo(tag=tag, html_url=url, title=title))
        return best[1] if best is not None else None
    except Exception:
        return None


def export_user_backup_zip(
    paths: LauncherPaths,
    dest_zip: Path,
    *,
    profile_dir: Optional[Path] = None,
) -> list[str]:
    """Export Clean-Room user settings, online profile, and custom palettes to a .zip archive.
    Strictly whitelisted — NEVER includes ROMs, keys, or extracted binary assets.
    """
    prof = _default_user_profile_dir() if profile_dir is None else profile_dir
    dest_zip.parent.mkdir(parents=True, exist_ok=True)
    exported: list[str] = []
    with zipfile.ZipFile(dest_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for fname in BACKUP_ASSETS_WHITELIST:
            src = paths.assets_dir / fname
            if src.is_file():
                arc = f"assets/{fname}"
                zf.write(src, arcname=arc)
                exported.append(arc)
        for fname in BACKUP_PROFILE_WHITELIST:
            src = prof / fname
            if src.is_file():
                arc = f"profile/{fname}"
                zf.write(src, arcname=arc)
                exported.append(arc)
        manifest = {
            "app": "XMVSF: Hyper Reborn",
            "version": detect_app_version(paths.root_dir),
            "created_at": datetime.now().isoformat(timespec="seconds"),
            "files": exported,
        }
        zf.writestr("backup_manifest.json", json.dumps(manifest, indent=2))
    return exported


def restore_user_backup_zip(
    paths: LauncherPaths,
    src_zip: Path,
    *,
    profile_dir: Optional[Path] = None,
) -> list[str]:
    """Safely restore whitelisted Clean-Room settings/profile files from a backup .zip."""
    prof = _default_user_profile_dir() if profile_dir is None else profile_dir
    allowed_assets = {f"assets/{f}": paths.assets_dir / f for f in BACKUP_ASSETS_WHITELIST}
    allowed_profile = {f"profile/{f}": prof / f for f in BACKUP_PROFILE_WHITELIST}
    restored: list[str] = []
    with zipfile.ZipFile(src_zip, "r") as zf:
        for member in zf.infolist():
            name = member.filename.replace("\\", "/")
            if name in allowed_assets:
                dst = allowed_assets[name]
            elif name in allowed_profile:
                dst = allowed_profile[name]
            else:
                continue  # Ignore manifest or any non-whitelisted path safely
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(zf.read(member))
            restored.append(name)
    return restored


def generate_arcade_icon_png(dest_png: Path) -> Path:
    """Generate a crisp 64x64 RGBA PNG emblem for XMVSF: Hyper Reborn using Python stdlib only."""
    W, H = 64, 64
    rows = bytearray()
    for y in range(H):
        rows.append(0)  # PNG filter type 0
        for x in range(W):
            border = (x < 3 or x >= W - 3 or y < 3 or y >= H - 3)
            inner_b = (x == 3 or x == W - 4 or y == 3 or y == H - 4)
            # Bold X-Men diagonal 'X' emblem in gold-fire over electric-blue arcade backdrop
            d1 = abs(x - y)
            d2 = abs((W - 1 - x) - y)
            in_x = (10 <= x < W - 10 and 10 <= y < H - 10) and (d1 <= 6 or d2 <= 6)
            in_x_outline = (9 <= x < W - 9 and 9 <= y < H - 9) and (d1 <= 8 or d2 <= 8)
            if border:
                r, g, b, a = 248, 200, 48, 255
            elif inner_b:
                r, g, b, a = 56, 212, 255, 255
            elif in_x:
                t = (y - 10) / 44.0
                r = 255
                g = int(240 - 110 * t)
                b = int(96 - 72 * t)
                a = 255
            elif in_x_outline:
                r, g, b, a = 12, 16, 32, 255
            else:
                t = y / float(H - 1)
                r = int(14 + 18 * t)
                g = int(28 + 38 * t)
                b = int(78 + 68 * t)
                a = 255
            rows.extend((r, g, b, a))

    def _chunk(ctype: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(ctype + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + ctype + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", W, H, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + _chunk(b"IHDR", ihdr) + _chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + _chunk(b"IEND", b"")
    dest_png.parent.mkdir(parents=True, exist_ok=True)
    dest_png.write_bytes(png)
    return dest_png


def install_desktop_shortcut(
    paths: LauncherPaths,
    *,
    apps_dir: Optional[Path] = None,
    icons_dir: Optional[Path] = None,
    is_windows: Optional[bool] = None,
) -> Path:
    """Install an official desktop application menu shortcut + arcade icon (Linux .desktop / Windows .lnk)."""
    win = (os.name == "nt") if is_windows is None else is_windows
    if not win:
        ic_dir = (Path.home() / ".local" / "share" / "icons" / "hicolor" / "64x64" / "apps") if icons_dir is None else icons_dir
        ap_dir = (Path.home() / ".local" / "share" / "applications") if apps_dir is None else apps_dir
        icon_path = generate_arcade_icon_png(ic_dir / "xmvsf-hyper-reborn.png")
        ap_dir.mkdir(parents=True, exist_ok=True)
        appimage = os.environ.get("APPIMAGE")
        if paths.mode == "appimage" and appimage:
            exec_cmd = f'"{appimage}"'
        else:
            exec_cmd = f'"{sys.executable}" "{Path(__file__).resolve()}"'
        desktop_file = ap_dir / "xmvsf-hyper-reborn.desktop"
        desktop_file.write_text(
            "[Desktop Entry]\n"
            "Type=Application\n"
            "Name=X-Men vs. Street Fighter: Hyper Reborn\n"
            "Comment=Clean-Room Native C++20 PC Port with 3v3 MvC2 & GGPO Rollback\n"
            f"Exec={exec_cmd}\n"
            f"Icon={icon_path}\n"
            "Terminal=false\n"
            "Categories=Game;ArcadeGame;\n",
            encoding="utf-8",
        )
        try:
            os.chmod(desktop_file, 0o755)
        except OSError:
            pass
        return desktop_file

    # Windows Start Menu shortcut (.lnk via PowerShell WScript.Shell, or .cmd fallback)
    start_menu = (Path(os.environ.get("APPDATA", str(Path.home()))) / "Microsoft" / "Windows" / "Start Menu" / "Programs") if apps_dir is None else apps_dir
    start_menu.mkdir(parents=True, exist_ok=True)
    target = str(Path(sys.executable).resolve()) if getattr(sys, "frozen", False) else str(Path(__file__).resolve())
    lnk = start_menu / "XMVSF Hyper Reborn.lnk"
    ps_script = (
        f'$s=(New-Object -COM WScript.Shell).CreateShortcut("{lnk}");'
        f'$s.TargetPath="{target}";'
        f'$s.WorkingDirectory="{paths.root_dir}";'
        "$s.Save()"
    )
    try:
        subprocess.run(["powershell", "-NoProfile", "-Command", ps_script], check=True, timeout=8)
        return lnk
    except Exception:
        cmd_file = start_menu / "XMVSF Hyper Reborn.cmd"
        cmd_file.write_text(f'@echo off\r\nstart "" "{target}"\r\n', encoding="utf-8")
        return cmd_file


def detect_app_version(root_dir: Path) -> str:
    """Read project version from VERSION file (source, AppImage share, or Windows portable dir)."""
    candidates = (
        root_dir / "VERSION",
        root_dir / "usr" / "share" / "xmvsf" / "VERSION",
    )
    for cand in candidates:
        if cand.is_file():
            try:
                v = cand.read_text(encoding="utf-8").strip().splitlines()[0].strip()
                if v:
                    return v
            except OSError:
                pass
    return DEFAULT_VERSION


@dataclass(frozen=True)
class LauncherPaths:
    mode: str           # "source" | "appimage" | "windows_portable"
    root_dir: Path      # Repo root or portable bundle directory (read-only in source/appimage)
    bin_dir: Path       # Directory containing xmvsf_extract / xmvsf_runtime
    assets_dir: Path    # Isolated user-local extracted/ directory (never modifies repo files)
    exe_suffix: str     # ".exe" on Windows, "" on POSIX

    @property
    def extract_bin(self) -> Path:
        return self.bin_dir / f"xmvsf_extract{self.exe_suffix}"

    @property
    def runtime_bin(self) -> Path:
        return self.bin_dir / f"xmvsf_runtime{self.exe_suffix}"

    @property
    def config_ini(self) -> Path:
        return self.assets_dir / "xmvsf_config.ini"

    @property
    def last_log(self) -> Path:
        return self.assets_dir / "last_runtime.log"

    @property
    def flight_log(self) -> Path:
        return self.assets_dir / "debug_flight_recorder.log"

    @property
    def seeds_file(self) -> Path:
        return self.assets_dir / "runtime_new_seeds.txt"

    @property
    def reports_dir(self) -> Path:
        return self.assets_dir / "reports"


def _default_user_assets_dir(env_map: dict[str, str], is_windows: bool) -> Path:
    if is_windows:
        local_app = env_map.get("LOCALAPPDATA", "").strip()
        base = Path(local_app) if local_app else (Path.home() / "AppData" / "Local")
        return base / "xmvsf-hyper-reborn" / "extracted"
    xdg_data = env_map.get("XDG_DATA_HOME", "").strip()
    base = Path(xdg_data) if xdg_data else (Path.home() / ".local" / "share")
    return base / "xmvsf-hyper-reborn" / "extracted"


def _default_user_profile_dir(env_map: dict[str, str], is_windows: bool) -> Path:
    override_dir = env_map.get("XMVSF_PROFILE_DIR", "").strip()
    if override_dir:
        return Path(override_dir)
    if is_windows:
        roaming = env_map.get("APPDATA", "").strip()
        if roaming:
            return Path(roaming) / "xmvsf-hyper-reborn"
        local_app = env_map.get("LOCALAPPDATA", "").strip()
        if local_app:
            return Path(local_app) / "xmvsf-hyper-reborn"
        return Path.home() / "AppData" / "Roaming" / "xmvsf-hyper-reborn"
    xdg_cfg = env_map.get("XDG_CONFIG_HOME", "").strip()
    base = Path(xdg_cfg) if xdg_cfg else (Path.home() / ".config")
    return base / "xmvsf-hyper-reborn"


def resolve_identity_file(
    paths: LauncherPaths,
    *,
    env: Optional[dict[str, str]] = None,
    is_windows: Optional[bool] = None,
) -> Path:
    """Return persistent user identity path, falling back to legacy assets_dir if not yet migrated."""
    env_map = os.environ if env is None else env
    win = (os.name == "nt") if is_windows is None else is_windows
    primary = _default_user_profile_dir(env_map, is_windows=win) / "xmvsf_identity.ini"
    if primary.is_file():
        return primary
    legacy = paths.assets_dir / "xmvsf_identity.ini"
    if legacy.is_file():
        return legacy
    return primary


def resolve_launcher_paths(
    *,
    env: Optional[dict[str, str]] = None,
    frozen: Optional[bool] = None,
    executable: Optional[Path] = None,
    script_file: Optional[Path] = None,
    is_windows: Optional[bool] = None,
) -> LauncherPaths:
    """Resolve binary & isolated writable user asset paths (never mutates repo files)."""
    env_map = os.environ if env is None else env
    is_frozen = bool(getattr(sys, "frozen", False)) if frozen is None else frozen
    win = (os.name == "nt") if is_windows is None else is_windows
    exe_suffix = ".exe" if win else ""

    # 1. Linux AppImage ($APPDIR + $APPIMAGE)
    appdir_str = env_map.get("APPDIR", "").strip()
    appimage_str = env_map.get("APPIMAGE", "").strip()
    if appdir_str:
        appdir = Path(appdir_str)
        appimage_parent = Path(appimage_str).parent if appimage_str else appdir
        if (appimage_parent / "portable.txt").is_file():
            assets_dir = appimage_parent / "extracted"
        else:
            assets_dir = _default_user_assets_dir(env_map, is_windows=False)
        return LauncherPaths(
            mode="appimage",
            root_dir=appdir,
            bin_dir=appdir / "usr" / "bin",
            assets_dir=assets_dir,
            exe_suffix="",
        )

    # 2. Windows Portable .exe (PyInstaller frozen bundle)
    if is_frozen:
        exe_path = Path(sys.executable) if executable is None else executable
        portable_dir = exe_path.resolve().parent
        return LauncherPaths(
            mode="windows_portable",
            root_dir=portable_dir,
            bin_dir=portable_dir,
            assets_dir=portable_dir / "extracted",
            exe_suffix=exe_suffix,
        )

    # 3. Source Checkout: read-only binaries from build/, isolated user data dir for extracted/!
    here = Path(__file__).resolve() if script_file is None else script_file.resolve()
    root_dir = here.parent.parent if here.parent.name == "tools" else here.parent
    build_dir = root_dir / "build"
    bin_dir = build_dir
    if win and (build_dir / "Release" / f"xmvsf_runtime{exe_suffix}").is_file():
        bin_dir = build_dir / "Release"
    return LauncherPaths(
        mode="source",
        root_dir=root_dir,
        bin_dir=bin_dir,
        assets_dir=_default_user_assets_dir(env_map, is_windows=win),
        exe_suffix=exe_suffix,
    )


def has_extracted_assets(paths: LauncherPaths) -> bool:
    """Return True when all required ROM assets are already extracted in assets_dir."""
    return all((paths.assets_dir / f).is_file() for f in REQUIRED_ASSETS)


def check_ready_state(paths: LauncherPaths) -> tuple[bool, str]:
    """Return (is_ready_to_play, human_status_summary)."""
    extracted = has_extracted_assets(paths)
    has_runtime = paths.runtime_bin.is_file()
    if extracted and has_runtime:
        return True, "PRONTO PARA JOGAR! (ROM extraida + runtime pronto)"
    if not has_runtime:
        return False, f"Runtime nao encontrado em {paths.bin_dir.name}/. Compile o projeto primeiro."
    return False, "Selecione a ROM (.zip ou pasta contendo a .key) e clique em Preparar ROM."


def find_key_file(rom_dir: Path) -> Optional[Path]:
    """Recursively auto-detect a 20-byte CPS-2 .key file inside rom_dir."""
    if not rom_dir.is_dir():
        return None
    direct = rom_dir / "xmvsf.key"
    if direct.is_file():
        return direct
    for child in sorted(rom_dir.rglob("*.key")):
        if child.is_file():
            return child
    return None


def safe_extract_zip(zip_path: Path, dest_dir: Path) -> Path:
    """Safely extract a ROM .zip archive into dest_dir, rejecting Zip Slip traversal."""
    dest_resolved = dest_dir.resolve()
    with zipfile.ZipFile(zip_path, "r") as zf:
        for member in zf.infolist():
            member_path = (dest_resolved / member.filename).resolve()
            if not str(member_path).startswith(str(dest_resolved) + os.sep) and member_path != dest_resolved:
                raise ValueError(f"Unsafe path in zip archive: {member.filename}")
        zf.extractall(dest_resolved)

    # If zip contained a single nested folder with ROM files, descend into it
    entries = [p for p in dest_resolved.iterdir() if not p.name.startswith(".")]
    if len(entries) == 1 and entries[0].is_dir():
        return entries[0]
    return dest_resolved


def build_runtime_command(
    paths: LauncherPaths,
    *,
    mode_3v3: bool = True,
    fullscreen: bool = False,
    training: bool = False,
    free_play: bool = False,
    air_dash_mode: str = "off",
    roll_mode: str = "",
    combo_breaker: str = "",
    nickname: str = "",
    country: str = "",
    lobby_addr: str = "",
    accept_challenges: bool = True,
    net_delay: str = "auto",
    replay_path: str = "",
) -> list[str]:
    """Construct argv for launching xmvsf_runtime."""
    cmd = [str(paths.runtime_bin), "--assets", str(paths.assets_dir)]
    cmd.append("--3v3" if mode_3v3 else "--2v2")
    if fullscreen:
        cmd.append("--fullscreen")
    if training:
        cmd.append("--training")
    if free_play:
        cmd.append("--free-play")
    if air_dash_mode in ("off", "8way"):
        cmd.extend(["--air-dash", air_dash_mode])
    if roll_mode in ("off", "classic", "kof"):
        cmd.extend(["--roll", roll_mode])
    if combo_breaker in ("on", "off"):
        cmd.extend(["--combo-breaker", combo_breaker])
    nick_clean = "".join(ch for ch in nickname.strip().upper() if ch.isalnum() or ch in "_-")[:14]
    if len(nick_clean) >= 3:
        cmd.extend(["--nick", nick_clean])
    cc_clean = "".join(ch for ch in country.strip().upper() if ch.isalpha())[:2]
    if len(cc_clean) == 2:
        cmd.extend(["--country", cc_clean])
    if lobby_addr.strip():
        cmd.extend(["--lobby", lobby_addr.strip()])
        cmd.extend(["--accept-challenges", "on" if accept_challenges else "off"])
        delay_clean = net_delay.strip().lower().rstrip("f")
        if delay_clean == "auto" or (delay_clean.isdigit() and 0 <= int(delay_clean) <= 6):
            cmd.extend(["--delay", delay_clean])
    if replay_path.strip():
        cmd.extend(["--replay", replay_path.strip()])
    return cmd


def sanitize_text_paths(text: str) -> str:
    """Redact user home directory paths from bug reports."""
    home = str(Path.home())
    if home and len(home) > 1:
        text = text.replace(home, "~")
    text = re.sub(r"[A-Za-z]:\\Users\\[^\\\s]+", r"C:\\Users\\<user>", text)
    return text


def detect_git_commit(root_dir: Path) -> str:
    if not (root_dir / ".git").exists():
        return "portable-release"
    try:
        out = subprocess.check_output(
            ["git", "rev-parse", "--short", "HEAD"],
            cwd=str(root_dir),
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=3,
        ).strip()
        return out or "unknown"
    except Exception:
        return "unknown"


MAX_GITHUB_URL_BODY_CHARS = 4200
MAX_INLINE_SEEDS_IN_URL = 60
MAX_INLINE_SEEDS_IN_FILE = 1500
MAX_PASTE_UPLOAD_BYTES = 512 * 1024  # 512 KB cap for external paste services
_SEED_HEX_RE = re.compile(r"^(?:0[xX])?([0-9A-Fa-f]{4,8})$")
_ERROR_LINE_RE = re.compile(
    r"(\bERROR\b|\bFATAL\b|\bWARN(?:ING)?\b|\bfailed\b|\bException\b|"
    r"Missing OpenGL|Skipping OpenGL|OpenGL 3\.0\+ unavailable|"
    r"Segmentation fault|Abort|codigo [1-9]|exit code [1-9]|nao encontrado)",
    re.IGNORECASE,
)


def _raw_paste_url(url: str) -> Optional[str]:
    """Return direct raw-text URL for known paste providers (for 1-command harvesting)."""
    clean = url.strip().rstrip("/")
    if clean.startswith("https://dpaste.com/"):
        return f"{clean}.txt"
    if clean.startswith("https://dpaste.org/"):
        return f"{clean}/raw"
    if clean.startswith("https://paste.c-net.org/"):
        return clean
    return None


def upload_clean_text_paste(
    content: str,
    *,
    title: str = "xmvsf-report",
    timeout: float = 8.0,
) -> Optional[str]:
    """Upload sanitized Clean-Room text (seeds or runtime log) to a public paste service.

    Uses a 3-provider HTTPS fallback cascade (dpaste.com -> dpaste.org -> paste.c-net.org)
    with zero API keys and zero external dependencies. Returns the paste URL or None if offline.
    """
    clean_text = sanitize_text_paths(content).strip()
    if not clean_text:
        return None
    raw_bytes = (clean_text + "\n").encode("utf-8", errors="replace")
    if len(raw_bytes) > MAX_PASTE_UPLOAD_BYTES:
        raw_bytes = raw_bytes[:MAX_PASTE_UPLOAD_BYTES]
        clean_text = raw_bytes.decode("utf-8", errors="ignore")

    providers: list[tuple[str, Callable[[], urllib.request.Request]]] = [
        (
            "dpaste.com",
            lambda: urllib.request.Request(
                "https://dpaste.com/api/v2/",
                data=urllib.parse.urlencode({
                    "content": clean_text,
                    "syntax": "text",
                    "title": title[:80],
                    "expiry_days": "30",
                }).encode("utf-8"),
                headers={"User-Agent": "xmvsf-launcher/0.2"},
            ),
        ),
        (
            "dpaste.org",
            lambda: urllib.request.Request(
                "https://dpaste.org/api/",
                data=urllib.parse.urlencode({
                    "content": clean_text,
                    "format": "url",
                    "expires": "2592000",
                }).encode("utf-8"),
                headers={"User-Agent": "Mozilla/5.0"},
            ),
        ),
        (
            "paste.c-net.org",
            lambda: urllib.request.Request(
                "https://paste.c-net.org/",
                data=raw_bytes,
                headers={"User-Agent": "xmvsf-launcher/0.2", "Content-Type": "text/plain; charset=utf-8"},
            ),
        ),
    ]

    for _name, make_req in providers:
        try:
            req = make_req()
            with urllib.request.urlopen(req, timeout=timeout) as resp:
                body = resp.read(512).decode("utf-8", errors="replace").strip()
            first_line = body.splitlines()[0].strip() if body else ""
            if first_line.startswith("https://") and " " not in first_line and "<" not in first_line:
                return first_line
        except Exception:
            continue
    return None


def load_runtime_seeds(seeds_path: Path) -> list[str]:
    """Read, normalize (0xXXXXXX), deduplicate and sort harvested M68k PC seeds.

    Accepts both raw runtime format (e.g. ``0000E2``) and ``0x``-prefixed hex (e.g. ``0x0000E2``).
    """
    if not seeds_path.is_file():
        return []
    try:
        raw = seeds_path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return []
    unique: set[int] = set()
    for line in raw.splitlines():
        token = line.strip()
        if not token or token.startswith("#"):
            continue
        match = _SEED_HEX_RE.match(token)
        if not match:
            continue
        try:
            addr = int(match.group(1), 16)
        except ValueError:
            continue
        if 0 < addr <= 0xFFFFFF and (addr % 2 == 0):
            unique.add(addr)
    return [f"0x{addr:06X}" for addr in sorted(unique)]


def analyze_runtime_log(log_text: str) -> dict[str, object]:
    """Extract structured diagnostic telemetry (video backend, NativeStats, errors) from last_runtime.log."""
    lines = log_text.splitlines()
    video_backend = "Nao detectado (runtime ainda nao executado ou sem log de video)"
    video_fallbacks: list[str] = []
    native_stats = ""
    errors: list[str] = []
    seen_errors: set[str] = set()

    for raw_line in lines:
        line = sanitize_text_paths(raw_line.strip())
        if not line:
            continue
        if "[Video]" in line and "initialized" in line:
            video_backend = line
        elif "[Video]" in line and ("Skipping" in line or "unavailable" in line or "falling back" in line):
            video_fallbacks.append(line)
        if "[NativeStats]" in line and "frames=" in line:
            native_stats = line
        if _ERROR_LINE_RE.search(line):
            if line not in seen_errors and len(errors) < 25:
                seen_errors.add(line)
                errors.append(line)

    tail = "\n".join(sanitize_text_paths(ln) for ln in lines[-45:])
    return {
        "video_backend": video_backend,
        "video_fallbacks": video_fallbacks[:10],
        "native_stats": native_stats,
        "errors": errors,
        "tail": tail,
        "total_lines": len(lines),
    }


def open_folder_in_file_manager(folder: Path) -> bool:
    """Open a local directory in the OS file manager (Linux/Windows/macOS)."""
    try:
        folder.mkdir(parents=True, exist_ok=True)
        if os.name == "nt":
            os.startfile(str(folder))  # type: ignore[attr-defined]
        elif sys.platform == "darwin":
            subprocess.Popen(["open", str(folder)])
        else:
            subprocess.Popen(["xdg-open", str(folder)])
        return True
    except Exception:
        return False


def _format_seeds_section(
    seeds: list[str],
    *,
    max_inline_seeds: int,
    for_url: bool = False,
    seeds_paste_url: Optional[str] = None,
) -> list[str]:
    lines: list[str] = ["### 6. Seeds de Cobertura (`runtime_new_seeds.txt`)"]
    count = len(seeds)
    if count == 0:
        lines.append("- **Status:** Nenhum `runtime_new_seeds.txt` encontrado (ou 0 seeds coletados nesta sessao).")
        lines.append("")
        return lines

    lines.append(f"- **Total de seeds unicos:** `{count}`")
    lines.append(f"- **Faixa de enderecos M68k:** `{seeds[0]}` .. `{seeds[-1]}`")
    if seeds_paste_url:
        raw_url = _raw_paste_url(seeds_paste_url)
        if raw_url and raw_url != seeds_paste_url:
            lines.append(f"- **Arquivo completo (`runtime_new_seeds.txt`):** {seeds_paste_url} ([raw]({raw_url}))")
        else:
            lines.append(f"- **Arquivo completo (`runtime_new_seeds.txt`):** {seeds_paste_url}")
        lines.append("")
        return lines

    if count <= max_inline_seeds:
        lines.append("")
        lines.append(f"<details><summary>Lista completa ({count} seeds)</summary>")
        lines.append("")
        lines.append("```text")
        lines.extend(seeds)
        lines.append("```")
        lines.append("</details>")
    else:
        preview_head = seeds[:15]
        preview_tail = seeds[-5:]
        if for_url:
            lines.append(
                f"- **Upload externo indisponivel (offline):** Lista com `{count}` seeds excede o limite de URL do GitHub. "
                "Arraste e solte o arquivo `runtime_new_seeds.txt` diretamente neste campo do GitHub Issue."
            )
        else:
            lines.append(
                f"- **Anexo local (`runtime_new_seeds.txt`):** `{count}` seeds salvos localmente."
            )
        lines.append("")
        lines.append("<details><summary>Amostra dos seeds (primeiros 15 + ultimos 5)</summary>")
        lines.append("")
        lines.append("```text")
        lines.extend(preview_head)
        lines.append(f"... (+{count - 20} seeds omitidos nesta previa) ...")
        lines.extend(preview_tail)
        lines.append("```")
        lines.append("</details>")
    lines.append("")
    return lines


def find_latest_ppu_dump(assets_dir: Path) -> Optional[Path]:
    """Return the most recently modified F12 PPU frame dump (frame_native_*.json) if present."""
    try:
        candidates = [p for p in assets_dir.glob("frame_native_*.json") if p.is_file()]
    except OSError:
        return None
    if not candidates:
        return None
    return max(candidates, key=lambda p: p.stat().st_mtime)


def build_clean_bug_report(
    paths: LauncherPaths,
    extra_notes: str = "",
    *,
    report_kind: str = "bug",
    include_seeds: bool = True,
    max_inline_seeds: int = MAX_INLINE_SEEDS_IN_URL,
    last_exit_code: Optional[int] = None,
    for_url: bool = False,
    seeds_paste_url: Optional[str] = None,
    log_paste_url: Optional[str] = None,
    flight_paste_url: Optional[str] = None,
    ppu_dump_paste_url: Optional[str] = None,
    ppu_dump_name: Optional[str] = None,
) -> str:
    """Build a 100% Clean-Room diagnostic bug & seeds report (ZERO ROMs, keys, or binary assets)."""
    app_version = detect_app_version(paths.root_dir)
    git_commit = detect_git_commit(paths.root_dir)
    is_seeds_only = (report_kind == "seeds")

    # Asset presence check (booleans only — never reads or leaks asset contents!)
    asset_flags = []
    for fname in ("rom_data.bin", "rom_opcodes.bin", "gfx_4bpp.bin", "qsound_samples.bin"):
        status = "OK" if (paths.assets_dir / fname).is_file() else "MISSING"
        asset_flags.append(f"`{fname}={status}`")

    log_text = ""
    if paths.last_log.is_file():
        try:
            log_text = paths.last_log.read_text(encoding="utf-8", errors="replace")
        except OSError:
            log_text = ""
    diag = analyze_runtime_log(log_text) if log_text else {
        "video_backend": "Sem last_runtime.log disponivel",
        "video_fallbacks": [],
        "native_stats": "",
        "errors": [],
        "tail": "",
        "total_lines": 0,
    }

    lines: list[str] = [
        f"## {'Envio de Seeds de Cobertura (Recompilacao Estatica)' if is_seeds_only else 'Relatorio de Bug & Diagnostico Tecnico'}",
        "",
        "### 1. Ambiente / Environment",
        f"- **Version:** `v{app_version}` (`{git_commit}`)",
        f"- **OS:** {platform.system()} {platform.release()} ({platform.machine()})",
        f"- **Launcher Mode:** `{paths.mode}` | **Python:** `{platform.python_version()}`",
        f"- **Assets Clean-Room Check:** {', '.join(asset_flags)}",
    ]
    if last_exit_code is not None:
        lines.append(f"- **Ultimo Exit Code do Runtime:** `{last_exit_code}`")
    lines.append("")

    # Section 2 (ALWAYS AT TOP so URL truncation NEVER drops paste links or freeze diagnostics!):
    # External Paste Links (Flight Recorder, Seeds, Full Log) + Stalls/Freezes
    seeds = load_runtime_seeds(paths.seeds_file) if include_seeds else []
    fl_lines: list[str] = []
    freeze_lines: list[str] = []
    if paths.flight_log.is_file():
        try:
            fl_lines = paths.flight_log.read_text(encoding="utf-8", errors="replace").splitlines()
            freeze_lines = [sanitize_text_paths(ln) for ln in fl_lines if "[FREEZE]" in ln or "[STALL]" in ln]
        except OSError:
            fl_lines = []

    def _fmt_link(url: str) -> str:
        raw_u = _raw_paste_url(url)
        return f"{url} ([raw]({raw_u}))" if (raw_u and raw_u != url) else url

    if flight_paste_url or seeds_paste_url or log_paste_url or ppu_dump_paste_url or freeze_lines or (include_seeds and seeds):
        lines.append("### 2. Links de Logs, Depuracao & Seeds (Clean-Room)")
        if flight_paste_url:
            lines.append(f"- **Flight Recorder (`debug_flight_recorder.log`, {len(fl_lines)} linhas):** {_fmt_link(flight_paste_url)}")
        elif fl_lines:
            lines.append(f"- **Flight Recorder (`debug_flight_recorder.log`):** `{len(fl_lines)}` linhas (upload externo indisponivel)")
        if ppu_dump_paste_url:
            dump_label = ppu_dump_name or "frame_native.json"
            lines.append(f"- **PPU Frame Dump F12 (`{dump_label}`):** {_fmt_link(ppu_dump_paste_url)}")
        if include_seeds:
            if seeds_paste_url:
                lines.append(f"- **Seeds de Cobertura (`runtime_new_seeds.txt`, {len(seeds)} seeds):** {_fmt_link(seeds_paste_url)}")
            elif seeds:
                lines.append(f"- **Seeds de Cobertura (`runtime_new_seeds.txt`):** `{len(seeds)}` seeds (`{seeds[0]}` .. `{seeds[-1]}`)")
        if log_paste_url:
            lines.append(f"- **Runtime Log completo (`last_runtime.log`):** {_fmt_link(log_paste_url)}")
        if freeze_lines:
            lines.append(f"- **Travadas / Stalls detectados ({len(freeze_lines)}):**")
            lines.append("```text")
            lines.extend(freeze_lines[-8:])
            lines.append("```")
        lines.append("")

    # Section 3: Structured Video + Runtime + Error Diagnostics
    lines.append("### 3. Diagnostico de Video, Telemetria & Erros")
    lines.append(f"- **Video Backend:** `{diag['video_backend']}`")
    fallbacks = diag["video_fallbacks"]
    if isinstance(fallbacks, list) and fallbacks:
        lines.append(f"- **Cascata / Fallback de Video:** `{len(fallbacks)}` tentativas (ex.: `{fallbacks[-1]}`)")
    native_stats = str(diag["native_stats"])
    if native_stats:
        lines.append(f"- **Telemetria Nativa:** `{native_stats}`")
    raw_errors = diag["errors"]
    non_fallback_errors = [
        str(e) for e in (raw_errors if isinstance(raw_errors, list) else [])
        if "[Video] Skipping " not in str(e) and "[Video] OpenGL 3.0+ unavailable" not in str(e)
    ]
    if non_fallback_errors:
        lines.append(f"- **Erros / Avisos Detectados ({len(non_fallback_errors)}):**")
        lines.append("```text")
        lines.extend(non_fallback_errors[:15])
        lines.append("```")
    else:
        lines.append("- **Erros / Avisos Detectados:** Nenhum erro critico detectado automaticamente no log.")
    lines.append("")

    # Section 4: User Description / Steps
    if is_seeds_only:
        lines.append("### 4. Notas da Sessao de Testes")
        lines.append(
            extra_notes.strip()
            if extra_notes.strip()
            else "- Personagens / modos testados (ex.: Arcade 3v3, Training, especiais, finais):"
        )
    else:
        lines.append("### 4. Descricao do Bug / Passos para Reproduzir")
        lines.append(
            extra_notes.strip()
            if extra_notes.strip()
            else "1. Modo / personagens selecionados:\n2. O que aconteceu:\n3. Comportamento esperado:"
        )
    lines.append("")

    # Section 5: Sanitized xmvsf_config.ini (compact for URL, full for local/clipboard)
    if paths.config_ini.is_file():
        try:
            cfg_lines = paths.config_ini.read_text(encoding="utf-8", errors="replace").splitlines()
            if for_url:
                cfg_lines = [
                    ln for ln in cfg_lines
                    if ln.strip() and not ln.startswith(("p1_", "p2_"))
                ]
            cfg_txt = "\n".join(cfg_lines).strip()
            if cfg_txt:
                lines.append("### 5. Configuracao Ativa (`xmvsf_config.ini`)")
                lines.append("<details><summary>Ver xmvsf_config.ini</summary>")
                lines.append("")
                lines.append("```ini")
                lines.append(sanitize_text_paths(cfg_txt[:2000]))
                lines.append("```")
                lines.append("</details>")
                lines.append("")
        except OSError:
            pass

    # Section 6: Runtime Log Tail
    tail = str(diag["tail"]).strip()
    if tail:
        tail_lines = tail.splitlines()
        if for_url and len(tail_lines) > 18:
            tail = "\n".join(tail_lines[-18:])
        total_lines = int(diag["total_lines"])  # type: ignore[arg-type]
        lines.append(f"### 6. Ultimas linhas do Runtime Log (`last_runtime.log` — {total_lines} linhas)")
        lines.append("<details><summary>Ver trecho do log</summary>")
        lines.append("")
        lines.append("```text")
        lines.append(tail)
        lines.append("```")
        lines.append("</details>")
        lines.append("")

    # Offline inline seeds fallback (only when paste URL was NOT available)
    if include_seeds and not seeds_paste_url and seeds:
        lines.extend(
            _format_seeds_section(
                seeds,
                max_inline_seeds=max_inline_seeds,
                for_url=for_url,
                seeds_paste_url=None,
            )
        )

    return "\n".join(lines).strip() + "\n"


@dataclass(frozen=True)
class BugReportBundle:
    title: str
    labels: str
    full_markdown: str
    url_body: str
    github_url: str
    saved_report_path: Optional[Path]
    seeds_path: Optional[Path]
    seeds_count: int
    needs_seed_attachment: bool
    errors_detected: int
    seeds_paste_url: Optional[str] = None
    log_paste_url: Optional[str] = None
    flight_paste_url: Optional[str] = None
    ppu_dump_paste_url: Optional[str] = None
    ppu_dump_name: Optional[str] = None


def prepare_github_report_bundle(
    paths: LauncherPaths,
    *,
    report_kind: str = "bug",
    extra_notes: str = "",
    include_seeds: bool = True,
    last_exit_code: Optional[int] = None,
    save_to_disk: bool = True,
    upload_paste: bool = True,
    paste_uploader: Optional[Callable[[str, str], Optional[str]]] = None,
) -> BugReportBundle:
    """Build full diagnostic report, upload seeds/full log to paste service, save local .md, and build GitHub URL."""
    app_version = detect_app_version(paths.root_dir)
    seeds = load_runtime_seeds(paths.seeds_file) if include_seeds else []
    seeds_count = len(seeds)

    log_text = ""
    if paths.last_log.is_file():
        try:
            log_text = paths.last_log.read_text(encoding="utf-8", errors="replace")
        except OSError:
            log_text = ""
    diag = analyze_runtime_log(log_text) if log_text else {"errors": [], "total_lines": 0}
    errors_detected = len(diag["errors"])  # type: ignore[arg-type]
    total_log_lines = int(diag["total_lines"])  # type: ignore[arg-type]

    seeds_paste_url: Optional[str] = None
    log_paste_url: Optional[str] = None
    flight_paste_url: Optional[str] = None
    ppu_dump_paste_url: Optional[str] = None
    latest_ppu_dump = find_latest_ppu_dump(paths.assets_dir)
    ppu_dump_name: Optional[str] = latest_ppu_dump.name if latest_ppu_dump is not None else None
    if upload_paste:
        uploader = (
            paste_uploader
            if paste_uploader is not None
            else (lambda txt, ttl: upload_clean_text_paste(txt, title=ttl))
        )
        if seeds_count > 0:
            seeds_payload = (
                f"# XMVSF runtime_new_seeds.txt — v{app_version} ({platform.system()}) — {seeds_count} unique seeds\n"
                + "\n".join(seeds)
                + "\n"
            )
            seeds_paste_url = uploader(seeds_payload, f"xmvsf-seeds-v{app_version}")
        if total_log_lines > 45 and log_text.strip():
            log_paste_url = uploader(log_text, f"xmvsf-log-v{app_version}")
        if paths.flight_log.is_file():
            try:
                fl_txt = paths.flight_log.read_text(encoding="utf-8", errors="replace").strip()
                if fl_txt:
                    flight_paste_url = uploader(fl_txt, f"xmvsf-flight-v{app_version}")
            except OSError:
                pass
        if latest_ppu_dump is not None:
            try:
                ppu_txt = latest_ppu_dump.read_text(encoding="utf-8", errors="replace").strip()
                if ppu_txt:
                    ppu_dump_paste_url = uploader(ppu_txt, f"xmvsf-ppu-v{app_version}")
            except OSError:
                pass

    needs_seed_attachment = include_seeds and (seeds_paste_url is None) and (seeds_count > MAX_INLINE_SEEDS_IN_URL)

    full_markdown = build_clean_bug_report(
        paths,
        extra_notes=extra_notes,
        report_kind=report_kind,
        include_seeds=include_seeds,
        max_inline_seeds=MAX_INLINE_SEEDS_IN_FILE,
        last_exit_code=last_exit_code,
        for_url=False,
        seeds_paste_url=seeds_paste_url,
        log_paste_url=log_paste_url,
        flight_paste_url=flight_paste_url,
        ppu_dump_paste_url=ppu_dump_paste_url,
        ppu_dump_name=ppu_dump_name,
    )
    url_markdown = build_clean_bug_report(
        paths,
        extra_notes=extra_notes,
        report_kind=report_kind,
        include_seeds=include_seeds,
        max_inline_seeds=MAX_INLINE_SEEDS_IN_URL,
        last_exit_code=last_exit_code,
        for_url=True,
        seeds_paste_url=seeds_paste_url,
        log_paste_url=log_paste_url,
        flight_paste_url=flight_paste_url,
        ppu_dump_paste_url=ppu_dump_paste_url,
        ppu_dump_name=ppu_dump_name,
    )

    if len(url_markdown) > MAX_GITHUB_URL_BODY_CHARS:
        trunc_notice = (
            "\n\n---\n"
            "> **[Aviso]** Relatorio completo copiado para a area de transferencia (Ctrl+V) "
            "e salvo localmente em `extracted/reports/`.\n"
        )
        budget = max(500, MAX_GITHUB_URL_BODY_CHARS - len(trunc_notice))
        url_body = url_markdown[:budget].rstrip() + trunc_notice
    else:
        url_body = url_markdown

    if report_kind == "seeds":
        title = f"[Seeds] v{app_version} — {seeds_count} seeds coletados ({platform.system()})"
        labels = "seeds"
    else:
        title = f"[Bug] v{app_version} ({platform.system()}) — "
        labels = "bug,seeds" if (include_seeds and seeds_count > 0) else "bug"

    saved_report_path: Optional[Path] = None
    if save_to_disk:
        try:
            paths.reports_dir.mkdir(parents=True, exist_ok=True)
            stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
            prefix = "seeds_report" if report_kind == "seeds" else "bug_report"
            saved_report_path = paths.reports_dir / f"{prefix}_{stamp}.md"
            saved_report_path.write_text(full_markdown, encoding="utf-8")
        except OSError:
            saved_report_path = None

    query = urllib.parse.urlencode({
        "title": title,
        "labels": labels,
        "body": url_body,
    })
    github_url = f"{REPO_ISSUES_URL}?{query}"

    return BugReportBundle(
        title=title,
        labels=labels,
        full_markdown=full_markdown,
        url_body=url_body,
        github_url=github_url,
        saved_report_path=saved_report_path,
        seeds_path=(paths.seeds_file if (include_seeds and paths.seeds_file.is_file()) else None),
        seeds_count=seeds_count,
        needs_seed_attachment=needs_seed_attachment,
        errors_detected=errors_detected,
        seeds_paste_url=seeds_paste_url,
        log_paste_url=log_paste_url,
        flight_paste_url=flight_paste_url,
        ppu_dump_paste_url=ppu_dump_paste_url,
        ppu_dump_name=ppu_dump_name,
    )


def _finalize_bug_report_ui(
    root: object,
    bundle: BugReportBundle,
    paths: LauncherPaths,
    append_log: Callable[[str], None],
    messagebox: object,
) -> None:
    """Copy Clean-Room report, log paste URLs, open GitHub Issue URL, and notify user."""
    root.clipboard_clear()  # type: ignore[attr-defined]
    root.clipboard_append(bundle.full_markdown)  # type: ignore[attr-defined]
    root.update()  # type: ignore[attr-defined]

    append_log("=== Relatorio Clean-Room (Logs + Seeds) copiado para a area de transferencia ===")
    if bundle.seeds_paste_url:
        append_log(f"[Seeds] Upload externo ({bundle.seeds_count} seeds): {bundle.seeds_paste_url}")
    elif bundle.seeds_count > 0:
        append_log(f"[Seeds] {bundle.seeds_count} seeds (modo offline / local)")
    if bundle.log_paste_url:
        append_log(f"[Log] Upload externo do log completo: {bundle.log_paste_url}")
    if bundle.flight_paste_url:
        append_log(f"[Flight] Upload externo do log de depuracao: {bundle.flight_paste_url}")
    if bundle.ppu_dump_paste_url:
        append_log(f"[PPU] Upload externo do dump F12 ({bundle.ppu_dump_name}): {bundle.ppu_dump_paste_url}")
    if bundle.saved_report_path is not None:
        append_log(f"[Report] Backup local salvo em: {sanitize_text_paths(str(bundle.saved_report_path))}")

    webbrowser.open(bundle.github_url)

    msg_parts = [
        "Diagnostico Clean-Room (logs + seeds, sem ROMs ou chaves) pronto e copiado para a area de transferencia!",
        "A pagina de Issues do GitHub foi aberta no navegador.",
    ]
    if bundle.seeds_paste_url:
        msg_parts.append(f"\nSeeds ({bundle.seeds_count}) enviados via servico de paste:\n{bundle.seeds_paste_url}")
    if bundle.log_paste_url:
        msg_parts.append(f"\nLog completo enviado via servico de paste:\n{bundle.log_paste_url}")
    if bundle.needs_seed_attachment and bundle.seeds_path is not None:
        msg_parts.append(
            f"\n[Offline] Nao foi possivel enviar os {bundle.seeds_count} seeds para o servico de paste.\n"
            "Deseja abrir a pasta onde 'runtime_new_seeds.txt' esta salvo para anexar manualmente na Issue?"
        )
        if messagebox.askyesno("Reportar Bug (GitHub)", "\n".join(msg_parts)):  # type: ignore[attr-defined]
            open_folder_in_file_manager(paths.assets_dir)
    else:
        messagebox.showinfo("Reportar Bug (GitHub)", "\n".join(msg_parts))  # type: ignore[attr-defined]


def run_streaming_command(
    cmd: list[str],
    *,
    cwd: Path,
    on_line: Callable[[str], None],
    log_file: Optional[Path] = None,
    env: Optional[dict[str, str]] = None,
) -> int:
    """Execute subprocess streaming stdout+stderr line by line to callback (and optional log file)."""
    on_line(f"$ {' '.join(cmd)}")
    creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" and hasattr(subprocess, "CREATE_NO_WINDOW") else 0
    proc = subprocess.Popen(
        cmd,
        cwd=str(cwd),
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
        creationflags=creationflags,
    )
    collected: list[str] = []
    assert proc.stdout is not None
    for raw_line in proc.stdout:
        line = raw_line.rstrip("\r\n")
        collected.append(line)
        on_line(line)
    rc = proc.wait()
    if log_file is not None:
        try:
            log_file.parent.mkdir(parents=True, exist_ok=True)
            log_file.write_text("\n".join(collected) + "\n", encoding="utf-8")
        except OSError:
            pass
    return rc


def _center_window(win: object, w: int, h: int) -> None:
    """Place a Tk/CustomTkinter top-level window centered on the primary screen."""
    win.update_idletasks()  # type: ignore[attr-defined]
    sw = int(win.winfo_screenwidth())  # type: ignore[attr-defined]
    sh = int(win.winfo_screenheight())  # type: ignore[attr-defined]
    x = max(0, (sw - w) // 2)
    y = max(0, (sh - h) // 2)
    win.geometry(f"{w}x{h}+{x}+{y}")  # type: ignore[attr-defined]


def launch_gui() -> int:
    try:
        import customtkinter as ctk
    except ImportError:
        return _launch_tk_fallback_gui()

    from tkinter import filedialog, messagebox

    paths = resolve_launcher_paths()
    log_queue: queue.Queue[tuple[str, object]] = queue.Queue()
    busy = False
    last_runtime_rc: Optional[int] = None

    ctk.set_appearance_mode("dark")
    ctk.set_default_color_theme("dark-blue")

    BG      = "#0B1020"
    CARD    = "#131C33"
    BORDER  = "#24365E"
    INPUT   = "#090E1C"
    FG      = "#EAF2FF"
    MUTED   = "#8FA6CE"
    ACCENT  = "#38D9FF"
    GOLD    = "#FFD447"
    GREEN   = "#22C55E"
    GREEN_H = "#16A34A"
    BLUE    = "#2563EB"
    BLUE_H  = "#1D4ED8"
    CRIMSON = "#6E2336"
    CRIM_H  = "#8C2D45"

    app_ver = detect_app_version(paths.root_dir)
    root = ctk.CTk(fg_color=BG)
    root.title(f"X-Men vs. Street Fighter: Hyper Reborn v{app_ver} — Launcher")
    _center_window(root, 880, 600)
    root.minsize(840, 540)

    # Top Header Bar
    hdr = ctk.CTkFrame(root, fg_color="transparent")
    hdr.pack(fill="x", padx=20, pady=(16, 8))

    title_col = ctk.CTkFrame(hdr, fg_color="transparent")
    title_col.pack(side="left", fill="x", expand=True)
    ctk.CTkLabel(
        title_col,
        text="X-MEN VS. STREET FIGHTER",
        font=ctk.CTkFont(size=20, weight="bold"),
        text_color=GOLD,
    ).pack(anchor="w")
    ctk.CTkLabel(
        title_col,
        text=f"HYPER REBORN v{app_ver}  •  Clean-Room C++20 PC Port  •  {paths.mode} ({detect_git_commit(paths.root_dir)})",
        font=ctk.CTkFont(size=11, weight="bold"),
        text_color=ACCENT,
    ).pack(anchor="w", pady=(1, 0))

    # Status Pill
    status_pill = ctk.CTkFrame(hdr, fg_color=CARD, corner_radius=20, border_width=1, border_color=BORDER)
    status_pill.pack(side="right", anchor="ne", pady=4)
    status_lbl = ctk.CTkLabel(
        status_pill,
        text="",
        font=ctk.CTkFont(size=11, weight="bold"),
        text_color=GREEN,
        padx=14,
        pady=5,
    )
    status_lbl.pack()

    # 1. ROM Selection Card (Single-field, auto-detects .key inside ROM)
    rom_card = ctk.CTkFrame(root, fg_color=CARD, corner_radius=12, border_width=1, border_color=BORDER)
    rom_card.pack(fill="x", padx=20, pady=(6, 8))

    ctk.CTkLabel(
        rom_card,
        text="ROM CPS-2 Euro 961004  (xmvsf.zip ou pasta com chips + xmvsf.key inclusa)",
        font=ctk.CTkFont(size=12, weight="bold"),
        text_color=FG,
    ).pack(anchor="w", padx=14, pady=(12, 6))

    rom_row = ctk.CTkFrame(rom_card, fg_color="transparent")
    rom_row.pack(fill="x", padx=14, pady=(0, 12))

    rom_entry = ctk.CTkEntry(
        rom_row,
        placeholder_text="Selecione o arquivo xmvsf.zip ou a pasta da ROM...",
        fg_color=INPUT,
        border_color=BORDER,
        text_color=FG,
        placeholder_text_color=MUTED,
        height=36,
        corner_radius=8,
    )
    rom_entry.pack(side="left", fill="x", expand=True, padx=(0, 8))

    def pick_zip() -> None:
        p = filedialog.askopenfilename(
            title="Selecionar ROM (.zip)",
            filetypes=[("CPS-2 ROM Archive", "*.zip"), ("All files", "*.*")],
        )
        if p:
            rom_entry.delete(0, "end")
            rom_entry.insert(0, p)

    def pick_folder() -> None:
        p = filedialog.askdirectory(title="Selecionar Pasta da ROM")
        if p:
            rom_entry.delete(0, "end")
            rom_entry.insert(0, p)

    ctk.CTkButton(
        rom_row,
        text="Arquivo .ZIP",
        command=pick_zip,
        fg_color="#1F325C",
        hover_color="#2B447A",
        text_color=FG,
        width=104,
        height=36,
        corner_radius=8,
        font=ctk.CTkFont(size=12, weight="bold"),
    ).pack(side="left", padx=(0, 6))

    ctk.CTkButton(
        rom_row,
        text="Pasta ROM",
        command=pick_folder,
        fg_color="#1F325C",
        hover_color="#2B447A",
        text_color=FG,
        width=96,
        height=36,
        corner_radius=8,
        font=ctk.CTkFont(size=12, weight="bold"),
    ).pack(side="left")

    # 2. Launch Options Card
    opt_card = ctk.CTkFrame(root, fg_color=CARD, corner_radius=12, border_width=1, border_color=BORDER)
    opt_card.pack(fill="x", padx=20, pady=(0, 10))

    opt_inner = ctk.CTkFrame(opt_card, fg_color="transparent")
    opt_inner.pack(fill="x", padx=14, pady=10)

    ctk.CTkLabel(
        opt_inner,
        text="Modo de Equipe:",
        font=ctk.CTkFont(size=12, weight="bold"),
        text_color=GOLD,
    ).pack(side="left", padx=(0, 10))

    mode_seg = ctk.CTkSegmentedButton(
        opt_inner,
        values=["3v3 MvC2", "2v2 Arcade"],
        fg_color=INPUT,
        selected_color=BLUE,
        selected_hover_color=BLUE_H,
        unselected_color="#1B2847",
        unselected_hover_color="#253761",
        text_color=FG,
        font=ctk.CTkFont(size=12, weight="bold"),
        height=32,
        corner_radius=8,
    )
    mode_seg.set("3v3 MvC2")
    mode_seg.pack(side="left", padx=(0, 20))

    fullscreen_sw = ctk.CTkSwitch(
        opt_inner,
        text="Tela Cheia",
        font=ctk.CTkFont(size=12, weight="bold"),
        text_color=FG,
        progress_color=ACCENT,
        button_color=FG,
        fg_color="#24365E",
    )
    fullscreen_sw.pack(side="left", padx=(0, 14))

    training_sw = ctk.CTkSwitch(
        opt_inner,
        text="Modo Treino",
        font=ctk.CTkFont(size=12, weight="bold"),
        text_color=FG,
        progress_color=ACCENT,
        button_color=FG,
        fg_color="#24365E",
    )
    training_sw.pack(side="left", padx=(0, 14))

    free_play_sw = ctk.CTkSwitch(
        opt_inner,
        text="Free Play",
        font=ctk.CTkFont(size=12, weight="bold"),
        text_color=FG,
        progress_color=ACCENT,
        button_color=FG,
        fg_color="#24365E",
    )
    free_play_sw.pack(side="left", padx=(0, 14))

    combo_breaker_sw = ctk.CTkSwitch(
        opt_inner,
        text="Combo Breaker",
        font=ctk.CTkFont(size=12, weight="bold"),
        text_color=FG,
        progress_color=ACCENT,
        button_color=FG,
        fg_color="#24365E",
    )
    combo_breaker_sw.select()
    combo_breaker_sw.pack(side="left")

    # Online Identity & GGPO Lobby row (persistent Nickname -> unique player_id + Country Flag + Saved Lobby)
    saved_nick = ""
    saved_cc = "BR"
    saved_lobby = ""
    saved_accept = True
    id_file = resolve_identity_file(paths)
    if id_file.is_file():
        try:
            for line in id_file.read_text(encoding="utf-8", errors="ignore").splitlines():
                if "=" in line and not line.lstrip().startswith("#"):
                    k, v = [p.strip() for p in line.split("=", 1)]
                    if k == "nickname":
                        saved_nick = v
                    elif k == "country" and len(v) == 2:
                        saved_cc = v.upper()
                    elif k == "lobby_addr":
                        saved_lobby = v
                    elif k == "accept_challenges":
                        saved_accept = v.lower() not in ("0", "false", "off")
        except Exception:
            pass

    online_row = ctk.CTkFrame(opt_card, fg_color="transparent")
    online_row.pack(fill="x", padx=14, pady=(0, 8))
    ctk.CTkLabel(online_row, text="Online Nick:", font=ctk.CTkFont(size=12, weight="bold"), text_color=GOLD).pack(side="left", padx=(0, 6))
    nick_entry = ctk.CTkEntry(online_row, width=108, placeholder_text="SEU_NICK")
    if saved_nick:
        nick_entry.insert(0, saved_nick)
    nick_entry.pack(side="left", padx=(0, 8))
    ctk.CTkLabel(online_row, text="Pais:", font=ctk.CTkFont(size=12, weight="bold"), text_color=GOLD).pack(side="left", padx=(0, 4))
    country_combo = ctk.CTkComboBox(
        online_row,
        width=68,
        values=["BR", "AR", "CL", "CO", "PE", "UY", "MX", "US", "CA", "PT", "ES", "FR", "UK", "DE", "IT", "JP", "KR", "CN", "AU", "NL", "SE", "PL", "RU", "XX"],
    )
    country_combo.set(saved_cc)
    country_combo.pack(side="left", padx=(0, 8))
    ctk.CTkLabel(online_row, text="Lobby:", font=ctk.CTkFont(size=12, weight="bold"), text_color=GOLD).pack(side="left", padx=(0, 4))
    lobby_entry = ctk.CTkEntry(online_row, width=124, placeholder_text="IP:7777")
    if saved_lobby:
        lobby_entry.insert(0, saved_lobby)
    lobby_entry.pack(side="left", padx=(0, 8))
    ctk.CTkLabel(online_row, text="Delay:", font=ctk.CTkFont(size=12, weight="bold"), text_color=GOLD).pack(side="left", padx=(0, 4))
    delay_combo = ctk.CTkComboBox(
        online_row,
        width=74,
        values=["AUTO", "0f", "1f", "2f", "3f", "4f"],
    )
    delay_combo.set("AUTO")
    delay_combo.pack(side="left", padx=(0, 8))
    accept_chal_sw = ctk.CTkSwitch(
        online_row,
        text="Desafios",
        font=ctk.CTkFont(size=11, weight="bold"),
        text_color=FG,
        progress_color=ACCENT,
        button_color=FG,
        fg_color="#24365E",
    )
    if saved_accept:
        accept_chal_sw.select()
    accept_chal_sw.pack(side="left")

    opt_row2 = ctk.CTkFrame(opt_card, fg_color="transparent")
    opt_row2.pack(fill="x", padx=14, pady=(0, 10))
    ctk.CTkLabel(
        opt_row2,
        text="Dash Aereo Universal:",
        font=ctk.CTkFont(size=12, weight="bold"),
        text_color=GOLD,
    ).pack(side="left", padx=(0, 10))

    air_dash_seg = ctk.CTkSegmentedButton(
        opt_row2,
        values=["Off (Arcade)", "8-Way MvC2"],
        fg_color=INPUT,
        selected_color=BLUE,
        selected_hover_color=BLUE_H,
        unselected_color="#1B2847",
        unselected_hover_color="#253761",
        text_color=FG,
        font=ctk.CTkFont(size=12, weight="bold"),
        height=30,
        corner_radius=8,
    )
    air_dash_seg.set("8-Way MvC2")
    air_dash_seg.pack(side="left")

    ctk.CTkLabel(
        opt_row2,
        text="Esquiva (Roll):",
        font=ctk.CTkFont(size=12, weight="bold"),
        text_color=GOLD,
    ).pack(side="left", padx=(16, 10))

    roll_seg = ctk.CTkSegmentedButton(
        opt_row2,
        values=["Off (Arcade)", "Roll", "KOF+Guard"],
        fg_color=INPUT,
        selected_color=BLUE,
        selected_hover_color=BLUE_H,
        unselected_color="#1B2847",
        unselected_hover_color="#253761",
        text_color=FG,
        font=ctk.CTkFont(size=12, weight="bold"),
        height=30,
        corner_radius=8,
    )
    roll_seg.set("KOF+Guard")
    roll_seg.pack(side="left")

    # 3. Primary Action Buttons
    btn_row = ctk.CTkFrame(root, fg_color="transparent")
    btn_row.pack(fill="x", padx=20, pady=(0, 10))

    prepare_btn = ctk.CTkButton(
        btn_row,
        text="Preparar ROM",
        font=ctk.CTkFont(size=13, weight="bold"),
        fg_color=BLUE,
        hover_color=BLUE_H,
        text_color="#FFFFFF",
        height=42,
        width=155,
        corner_radius=10,
    )
    prepare_btn.pack(side="left", padx=(0, 10))

    play_btn = ctk.CTkButton(
        btn_row,
        text="▶   JOGAR (PLAY)",
        font=ctk.CTkFont(size=14, weight="bold"),
        fg_color=GREEN,
        hover_color=GREEN_H,
        text_color="#07130C",
        height=42,
        width=200,
        corner_radius=10,
    )
    play_btn.pack(side="left", padx=(0, 10))

    replay_btn = ctk.CTkButton(
        btn_row,
        text="Replays / TAS",
        font=ctk.CTkFont(size=12, weight="bold"),
        fg_color=BLUE,
        hover_color=BLUE_H,
        text_color=FG,
        height=42,
        width=120,
        corner_radius=10,
    )
    replay_btn.pack(side="left", padx=(0, 8))

    backup_btn = ctk.CTkButton(
        btn_row,
        text="Backup",
        font=ctk.CTkFont(size=12, weight="bold"),
        fg_color="#1F325C",
        hover_color="#2B447A",
        text_color=FG,
        height=42,
        width=82,
        corner_radius=10,
    )
    backup_btn.pack(side="left", padx=(0, 8))

    shortcut_btn = ctk.CTkButton(
        btn_row,
        text="Atalho",
        font=ctk.CTkFont(size=12, weight="bold"),
        fg_color="#1F325C",
        hover_color="#2B447A",
        text_color=FG,
        height=42,
        width=76,
        corner_radius=10,
    )
    shortcut_btn.pack(side="left", padx=(0, 8))

    update_btn = ctk.CTkButton(
        btn_row,
        text="",
        font=ctk.CTkFont(size=11, weight="bold"),
        fg_color=GOLD,
        hover_color="#FFE27A",
        text_color="#0A1020",
        height=42,
        width=130,
        corner_radius=10,
    )

    bug_btn = ctk.CTkButton(
        btn_row,
        text="Reportar Bug (GitHub)",
        font=ctk.CTkFont(size=12, weight="bold"),
        fg_color=CRIMSON,
        hover_color=CRIM_H,
        text_color=FG,
        height=42,
        width=170,
        corner_radius=10,
    )
    bug_btn.pack(side="right")

    # 4. Progress Bar + Console Log Card
    progress = ctk.CTkProgressBar(
        root,
        fg_color=CARD,
        progress_color=ACCENT,
        height=8,
        corner_radius=4,
    )
    progress.set(0.0)
    progress.pack(fill="x", padx=20, pady=(0, 8))

    console_card = ctk.CTkFrame(root, fg_color=CARD, corner_radius=12, border_width=1, border_color=BORDER)
    console_card.pack(fill="both", expand=True, padx=20, pady=(0, 16))

    console = ctk.CTkTextbox(
        console_card,
        fg_color=INPUT,
        text_color="#C8DCFF",
        font=ctk.CTkFont(family="monospace", size=11),
        corner_radius=8,
        border_width=0,
        state="disabled",
    )
    console.pack(fill="both", expand=True, padx=10, pady=10)

    def append_log(text: str) -> None:
        console.configure(state="normal")
        console.insert("end", text + "\n")
        console.see("end")
        console.configure(state="disabled")

    def refresh_status() -> None:
        ready, _ = check_ready_state(paths)
        extracted = has_extracted_assets(paths)
        if busy:
            status_lbl.configure(text="●  EM EXECUCAO...", text_color=ACCENT)
        elif ready:
            status_lbl.configure(text="●  PRONTO PARA JOGAR", text_color=GREEN)
        else:
            status_lbl.configure(text="●  AGUARDANDO ROM", text_color=GOLD)
        play_btn.configure(state=("normal" if (ready and not busy) else "disabled"))
        replay_btn.configure(state=("normal" if (ready and not busy) else "disabled"))
        if extracted:
            prepare_btn.configure(state="disabled")
            if prepare_btn.winfo_manager():
                prepare_btn.pack_forget()
        else:
            if not prepare_btn.winfo_manager():
                prepare_btn.pack(side="left", padx=(0, 10), before=play_btn)
            prepare_btn.configure(state=("disabled" if busy else "normal"))

    def emit(kind: str, payload: object) -> None:
        log_queue.put((kind, payload))

    def start_prepare_rom() -> None:
        nonlocal busy
        if busy:
            return
        rom_str = rom_entry.get().strip()
        if not rom_str:
            messagebox.showwarning("ROM nao selecionada", "Selecione o arquivo .zip da ROM ou a pasta descompactada primeiro.")
            return
        rom_src = Path(rom_str)
        if not rom_src.exists():
            messagebox.showerror("Caminho invalido", f"Caminho nao encontrado:\n{rom_src}")
            return
        if not paths.extract_bin.is_file():
            messagebox.showerror("Extrator ausente", f"Binario nao encontrado:\n{paths.extract_bin}")
            return

        busy = True
        refresh_status()
        progress.set(0.10)
        append_log("=== Preparando ROM em diretorio isolado do usuario (sem alterar o projeto) ===")

        def worker() -> None:
            tmp_ctx = None
            try:
                rom_dir = rom_src
                if rom_src.is_file() and rom_src.suffix.lower() == ".zip":
                    emit("log", f"[1/3] Descompactando {rom_src.name} em diretorio temporario...")
                    tmp_ctx = tempfile.TemporaryDirectory(prefix="xmvsf_rom_")
                    rom_dir = safe_extract_zip(rom_src, Path(tmp_ctx.name))
                emit("progress", 0.30)

                emit("log", "[2/3] Verificando chave CPS-2 (.key) inclusa na ROM...")
                key_file = find_key_file(rom_dir)
                if key_file is None:
                    emit(
                        "error",
                        "Nenhuma chave CPS-2 (.key) encontrada dentro desta ROM.\n"
                        "Use o dump completo da ROM Euro 961004 (com xmvsf.key inclusa).",
                    )
                    return
                emit("log", f"Chave detectada automaticamente: {key_file.name}")
                emit("progress", 0.50)

                paths.assets_dir.mkdir(parents=True, exist_ok=True)
                emit("log", f"[3/3] Extraindo e decodificando assets em {sanitize_text_paths(str(paths.assets_dir))}...")
                ext_cmd = [
                    str(paths.extract_bin),
                    "--rom-dir",
                    str(rom_dir),
                    "--out-dir",
                    str(paths.assets_dir),
                    "--key",
                    str(key_file),
                ]
                rc = run_streaming_command(ext_cmd, cwd=paths.assets_dir, on_line=lambda s: emit("log", s))
                if rc != 0:
                    emit("error", f"Falha na extracao da ROM (codigo {rc}). Verifique se a ROM e a versao Euro 961004.")
                    return

                emit("progress", 1.0)
                emit("done", "ROM validada e extraida com sucesso! Clique em JOGAR.")
            except Exception as exc:
                emit("error", f"Erro inesperado: {exc}")
            finally:
                if tmp_ctx is not None:
                    tmp_ctx.cleanup()

        threading.Thread(target=worker, daemon=True).start()

    def start_game(replay_file: str = "") -> None:
        nonlocal busy
        if busy:
            return
        ready, msg = check_ready_state(paths)
        if not ready:
            messagebox.showwarning("Nao esta pronto", msg)
            return
        ad_map = {"Off (Arcade)": "off", "8-Way MvC2": "8way"}
        rl_map = {"Off (Arcade)": "off", "Roll": "classic", "KOF+Guard": "kof"}
        cmd = build_runtime_command(
            paths,
            mode_3v3=(mode_seg.get() == "3v3 MvC2"),
            fullscreen=bool(fullscreen_sw.get()),
            training=bool(training_sw.get()),
            free_play=bool(free_play_sw.get()),
            air_dash_mode=ad_map.get(air_dash_seg.get(), "off"),
            roll_mode=rl_map.get(roll_seg.get(), "kof"),
            combo_breaker=("on" if combo_breaker_sw.get() else "off"),
            nickname=nick_entry.get(),
            country=country_combo.get(),
            lobby_addr=lobby_entry.get(),
            accept_challenges=bool(accept_chal_sw.get()),
            net_delay=delay_combo.get(),
            replay_path=replay_file,
        )
        busy = True
        refresh_status()
        append_log("=== Iniciando X-Men vs. Street Fighter: Hyper Reborn ===")

        def worker() -> None:
            nonlocal last_runtime_rc
            paths.assets_dir.mkdir(parents=True, exist_ok=True)
            run_env = os.environ.copy()
            bin_dir = str(paths.runtime_bin.parent)
            run_env["PATH"] = bin_dir + os.pathsep + run_env.get("PATH", "")
            rc = run_streaming_command(cmd, cwd=paths.assets_dir, on_line=lambda s: emit("log", s), log_file=paths.last_log, env=run_env)
            last_runtime_rc = rc
            if rc == 0:
                emit("done", f"Sessao encerrada (codigo {rc}). Log salvo em last_runtime.log.")
            else:
                hex_rc = f" / 0x{rc & 0xFFFFFFFF:08X}" if rc > 255 or rc < 0 else ""
                emit("error", f"Sessao encerrada com erro (codigo {rc}{hex_rc}). Log salvo em last_runtime.log.")

        threading.Thread(target=worker, daemon=True).start()

    def open_bug_report() -> None:
        bug_btn.configure(state="disabled", text="Enviando logs/seeds...")
        append_log("=== Preparando relatorio Clean-Room (logs + runtime_new_seeds.txt)... ===")

        def worker() -> None:
            try:
                bundle = prepare_github_report_bundle(
                    paths,
                    report_kind="bug",
                    include_seeds=True,
                    last_exit_code=last_runtime_rc,
                    save_to_disk=True,
                    upload_paste=True,
                )
                emit("bug_report_ready", bundle)
            except Exception as exc:
                emit("bug_report_error", str(exc))

        threading.Thread(target=worker, daemon=True).start()

    def pick_and_play_replay() -> None:
        if os.name == "nt":
            base = Path(os.environ.get("APPDATA", str(Path.home()))) / "xmvsf-hyper-reborn" / "replays"
        else:
            xdg = os.environ.get("XDG_CONFIG_HOME")
            base = (Path(xdg) if xdg else (Path.home() / ".config")) / "xmvsf-hyper-reborn" / "replays"
        base.mkdir(parents=True, exist_ok=True)
        picked = filedialog.askopenfilename(
            title="Selecionar Replay Deterministico / TAS (.xvsrep)",
            initialdir=str(base),
            filetypes=[("XMVSF Replay / TAS", "*.xvsrep"), ("Todos os arquivos", "*.*")],
        )
        if picked:
            start_game(replay_file=picked)

    def manage_backup() -> None:
        ans = messagebox.askyesnocancel(
            "Backup de Configuracoes & Perfil",
            "Escolha uma acao:\n\n"
            "• SIM = Exportar backup (.zip) com configuracoes, perfil online e paletas\n"
            "• NAO = Restaurar um backup (.zip) existente\n"
            "• CANCELAR = Fechar",
        )
        if ans is True:
            ts = datetime.now().strftime("%Y%m%d_%H%M%S")
            dest = filedialog.asksaveasfilename(
                title="Salvar Backup Clean-Room (.zip)",
                defaultextension=".zip",
                initialfile=f"xmvsf_backup_{ts}.zip",
                filetypes=[("Backup ZIP", "*.zip")],
            )
            if dest:
                files = export_user_backup_zip(paths, Path(dest))
                append_log(f"[Backup] Exportados {len(files)} arquivo(s) -> {sanitize_text_paths(dest)}")
                messagebox.showinfo("Backup Exportado", f"Backup salvo com {len(files)} arquivo(s) de configuracao/perfil!")
        elif ans is False:
            src = filedialog.askopenfilename(
                title="Selecionar Backup (.zip) para Restaurar",
                filetypes=[("Backup ZIP", "*.zip")],
            )
            if src:
                files = restore_user_backup_zip(paths, Path(src))
                append_log(f"[Backup] Restaurados {len(files)} arquivo(s) de {sanitize_text_paths(src)}")
                messagebox.showinfo("Backup Restaurado", f"{len(files)} arquivo(s) restaurados com sucesso!\nReabra o Launcher para ver o perfil atualizado.")

    def create_app_shortcut() -> None:
        try:
            out_p = install_desktop_shortcut(paths)
            append_log(f"[Atalho] Criado atalho + icone oficial em {sanitize_text_paths(str(out_p))}")
            messagebox.showinfo("Atalho Criado", f"Atalho instalado no menu de aplicativos:\n{out_p}")
        except Exception as exc:
            messagebox.showerror("Erro ao Criar Atalho", str(exc))

    prepare_btn.configure(command=start_prepare_rom)
    play_btn.configure(command=start_game)
    replay_btn.configure(command=pick_and_play_replay)
    backup_btn.configure(command=manage_backup)
    shortcut_btn.configure(command=create_app_shortcut)
    bug_btn.configure(command=open_bug_report)

    def start_update_check() -> None:
        cur_v = detect_app_version(paths.root_dir)
        def worker() -> None:
            upd = check_latest_github_release(cur_v)
            if upd is not None:
                emit("update_available", upd)
        threading.Thread(target=worker, daemon=True).start()

    def poll_queue() -> None:
        nonlocal busy
        try:
            while True:
                kind, payload = log_queue.get_nowait()
                if kind == "log":
                    append_log(str(payload))
                elif kind == "progress":
                    progress.set(float(payload))  # type: ignore[arg-type]
                elif kind == "done":
                    busy = False
                    append_log(f"[OK] {payload}")
                    refresh_status()
                elif kind == "error":
                    busy = False
                    append_log(f"[ERRO] {payload}")
                    refresh_status()
                    messagebox.showerror("Erro", str(payload))
                elif kind == "update_available":
                    if isinstance(payload, UpdateInfo):
                        update_btn.configure(
                            text=f"Nova: {payload.tag}",
                            command=lambda url=payload.html_url: webbrowser.open(url),
                        )
                        update_btn.pack(side="left", padx=(0, 8))
                        append_log(f"[Update] Nova versao disponivel no GitHub: {payload.tag} ({payload.html_url})")
                elif kind == "bug_report_ready":
                    bug_btn.configure(state="normal", text="Reportar Bug (GitHub)")
                    if isinstance(payload, BugReportBundle):
                        _finalize_bug_report_ui(root, payload, paths, append_log, messagebox)
                elif kind == "bug_report_error":
                    bug_btn.configure(state="normal", text="Reportar Bug (GitHub)")
                    append_log(f"[ERRO] Falha ao preparar relatorio: {payload}")
                    messagebox.showerror("Erro ao Reportar", f"Falha ao preparar relatorio:\n{payload}")
        except queue.Empty:
            pass
        root.after(80, poll_queue)

    refresh_status()
    append_log("Bem-vindo ao Launcher Clean-Room do X-Men vs. Street Fighter: Hyper Reborn!")
    append_log(f"Pasta isolada de dados do usuario: {sanitize_text_paths(str(paths.assets_dir))}")
    start_update_check()
    poll_queue()
    root.mainloop()
    return 0


def _launch_tk_fallback_gui() -> int:
    import tkinter as tk
    from tkinter import filedialog, messagebox, scrolledtext, ttk

    paths = resolve_launcher_paths()
    log_queue: queue.Queue[tuple[str, object]] = queue.Queue()
    busy = False
    last_runtime_rc: Optional[int] = None

    root = tk.Tk()
    root.title("X-Men vs. Street Fighter: Hyper Reborn — Launcher")
    _center_window(root, 820, 540)
    root.minsize(760, 480)

    # Dark Arcade Theme
    BG = "#0D1324"
    PANEL = "#151F38"
    FG = "#E8F1FF"
    ACCENT = "#38D9FF"
    GOLD = "#FFD447"
    GREEN = "#3BE288"

    root.configure(bg=BG)
    style = ttk.Style(root)
    try:
        style.theme_use("clam")
    except tk.TclError:
        pass
    style.configure("Dark.Horizontal.TProgressbar", troughcolor=PANEL, background=ACCENT, bordercolor=PANEL)

    # Header
    hdr = tk.Frame(root, bg=BG, pady=10, padx=14)
    hdr.pack(fill=tk.X)
    tk.Label(
        hdr,
        text="X-MEN VS. STREET FIGHTER: HYPER REBORN",
        font=("TkDefaultFont", 14, "bold"),
        fg=GOLD,
        bg=BG,
    ).pack(anchor="w")
    tk.Label(
        hdr,
        text=f"Clean-Room Native C++20 PC Port  |  Modo: {paths.mode}  |  Commit: {detect_git_commit(paths.root_dir)}",
        font=("TkDefaultFont", 9),
        fg=ACCENT,
        bg=BG,
    ).pack(anchor="w")

    # Status Banner
    status_var = tk.StringVar()
    status_lbl = tk.Label(
        root,
        textvariable=status_var,
        font=("TkDefaultFont", 10, "bold"),
        fg=GREEN,
        bg=PANEL,
        anchor="w",
        padx=12,
        pady=7,
    )
    status_lbl.pack(fill=tk.X, padx=14, pady=(0, 8))

    # Single-Field ROM Selection Card (key auto-detected inside ROM!)
    rom_card = tk.Frame(root, bg=PANEL, padx=12, pady=10, highlightbackground="#263966", highlightthickness=1)
    rom_card.pack(fill=tk.X, padx=14, pady=4)

    rom_path_var = tk.StringVar()

    tk.Label(
        rom_card,
        text="ROM CPS-2 Euro 961004 (xmvsf.zip / pasta com chips + xmvsf.key inclusa):",
        fg=FG,
        bg=PANEL,
        font=("TkDefaultFont", 9, "bold"),
    ).grid(row=0, column=0, columnspan=3, sticky="w", pady=(0, 5))
    tk.Entry(
        rom_card,
        textvariable=rom_path_var,
        bg="#0A1020",
        fg=FG,
        insertbackground=FG,
        relief=tk.FLAT,
    ).grid(row=1, column=0, sticky="ew", padx=(0, 6), ipady=5)

    def pick_zip() -> None:
        p = filedialog.askopenfilename(
            title="Selecionar ROM (.zip)",
            filetypes=[("CPS-2 ROM Archive", "*.zip"), ("All files", "*.*")],
        )
        if p:
            rom_path_var.set(p)

    def pick_folder() -> None:
        p = filedialog.askdirectory(title="Selecionar Pasta da ROM")
        if p:
            rom_path_var.set(p)

    tk.Button(rom_card, text="Arquivo .ZIP", command=pick_zip, bg="#22345E", fg=FG, relief=tk.FLAT, padx=10, pady=5).grid(row=1, column=1, padx=3)
    tk.Button(rom_card, text="Pasta ROM", command=pick_folder, bg="#22345E", fg=FG, relief=tk.FLAT, padx=10, pady=5).grid(row=1, column=2, padx=(3, 0))
    rom_card.columnconfigure(0, weight=1)

    # Options Card
    opt_card = tk.Frame(root, bg=PANEL, padx=12, pady=10, highlightbackground="#263966", highlightthickness=1)
    opt_card.pack(fill=tk.X, padx=14, pady=6)

    mode_var = tk.StringVar(value="3v3")
    fullscreen_var = tk.BooleanVar(value=False)
    training_var = tk.BooleanVar(value=False)
    free_play_var = tk.BooleanVar(value=False)

    opts_left = tk.Frame(opt_card, bg=PANEL)
    opts_left.pack(side=tk.LEFT, fill=tk.X, expand=True)
    tk.Label(opts_left, text="Modo:", fg=GOLD, bg=PANEL, font=("TkDefaultFont", 9, "bold")).pack(side=tk.LEFT, padx=(0, 6))
    tk.Radiobutton(opts_left, text="3v3 MvC2", variable=mode_var, value="3v3", bg=PANEL, fg=FG, selectcolor="#0A1020", activebackground=PANEL, activeforeground=ACCENT).pack(side=tk.LEFT, padx=4)
    tk.Radiobutton(opts_left, text="2v2 Arcade", variable=mode_var, value="2v2", bg=PANEL, fg=FG, selectcolor="#0A1020", activebackground=PANEL, activeforeground=ACCENT).pack(side=tk.LEFT, padx=4)
    tk.Checkbutton(opts_left, text="Tela Cheia", variable=fullscreen_var, bg=PANEL, fg=FG, selectcolor="#0A1020", activebackground=PANEL, activeforeground=ACCENT).pack(side=tk.LEFT, padx=10)
    tk.Checkbutton(opts_left, text="Treino", variable=training_var, bg=PANEL, fg=FG, selectcolor="#0A1020", activebackground=PANEL, activeforeground=ACCENT).pack(side=tk.LEFT, padx=4)
    tk.Checkbutton(opts_left, text="Free Play", variable=free_play_var, bg=PANEL, fg=FG, selectcolor="#0A1020", activebackground=PANEL, activeforeground=ACCENT).pack(side=tk.LEFT, padx=4)

    # Action Buttons
    btn_row = tk.Frame(root, bg=BG, padx=14, pady=4)
    btn_row.pack(fill=tk.X)

    prepare_btn = tk.Button(
        btn_row,
        text="Preparar ROM",
        font=("TkDefaultFont", 10, "bold"),
        bg="#2654A8",
        fg=FG,
        relief=tk.FLAT,
        padx=16,
        pady=9,
    )
    prepare_btn.pack(side=tk.LEFT, padx=(0, 8))

    play_btn = tk.Button(
        btn_row,
        text="▶  JOGAR (PLAY)",
        font=("TkDefaultFont", 11, "bold"),
        bg="#1F9D55",
        fg="#FFFFFF",
        disabledforeground="#7A9486",
        relief=tk.FLAT,
        padx=24,
        pady=8,
    )
    play_btn.pack(side=tk.LEFT, padx=(0, 8))

    bug_btn = tk.Button(
        btn_row,
        text="Reportar Bug (GitHub)",
        font=("TkDefaultFont", 9, "bold"),
        bg="#5E2938",
        fg=FG,
        relief=tk.FLAT,
        padx=12,
        pady=9,
    )
    bug_btn.pack(side=tk.RIGHT)

    # Progress + Console Log
    progress = ttk.Progressbar(root, style="Dark.Horizontal.TProgressbar", mode="determinate", maximum=100)
    progress.pack(fill=tk.X, padx=14, pady=(6, 4))

    console = scrolledtext.ScrolledText(
        root,
        bg="#080C18",
        fg="#C8DCFF",
        font=("TkFixedFont", 9),
        relief=tk.FLAT,
        state=tk.DISABLED,
        height=13,
    )
    console.pack(fill=tk.BOTH, expand=True, padx=14, pady=(2, 12))

    def append_log(text: str) -> None:
        console.configure(state=tk.NORMAL)
        console.insert(tk.END, text + "\n")
        console.see(tk.END)
        console.configure(state=tk.DISABLED)

    def refresh_status() -> None:
        ready, msg = check_ready_state(paths)
        extracted = has_extracted_assets(paths)
        status_var.set(msg)
        status_lbl.configure(fg=GREEN if ready else GOLD)
        play_btn.configure(state=(tk.NORMAL if (ready and not busy) else tk.DISABLED))
        if extracted:
            prepare_btn.configure(state=tk.DISABLED)
            if prepare_btn.winfo_manager():
                prepare_btn.pack_forget()
        else:
            if not prepare_btn.winfo_manager():
                prepare_btn.pack(side=tk.LEFT, padx=(0, 8), before=play_btn)
            prepare_btn.configure(state=(tk.DISABLED if busy else tk.NORMAL))

    def emit(kind: str, payload: object) -> None:
        log_queue.put((kind, payload))

    def start_prepare_rom() -> None:
        nonlocal busy
        if busy:
            return
        rom_str = rom_path_var.get().strip()
        if not rom_str:
            messagebox.showwarning("ROM nao selecionada", "Selecione o arquivo .zip da ROM ou a pasta descompactada primeiro.")
            return
        rom_src = Path(rom_str)
        if not rom_src.exists():
            messagebox.showerror("Caminho invalido", f"Caminho nao encontrado:\n{rom_src}")
            return
        if not paths.extract_bin.is_file():
            messagebox.showerror("Extrator ausente", f"Binario nao encontrado:\n{paths.extract_bin}")
            return

        busy = True
        refresh_status()
        progress["value"] = 10
        append_log("=== Preparando ROM em diretorio isolado do usuario (sem alterar o projeto) ===")

        def worker() -> None:
            tmp_ctx = None
            try:
                rom_dir = rom_src
                if rom_src.is_file() and rom_src.suffix.lower() == ".zip":
                    emit("log", f"[1/3] Descompactando {rom_src.name} em diretorio temporario...")
                    tmp_ctx = tempfile.TemporaryDirectory(prefix="xmvsf_rom_")
                    rom_dir = safe_extract_zip(rom_src, Path(tmp_ctx.name))
                emit("progress", 30)

                emit("log", "[2/3] Verificando chave CPS-2 (.key) inclusa na ROM...")
                key_file = find_key_file(rom_dir)
                if key_file is None:
                    emit(
                        "error",
                        "Nenhuma chave CPS-2 (.key) encontrada dentro desta ROM.\n"
                        "Use o dump completo da ROM Euro 961004 (com xmvsf.key inclusa).",
                    )
                    return
                emit("log", f"Chave detectada automaticamente: {key_file.name}")
                emit("progress", 50)

                paths.assets_dir.mkdir(parents=True, exist_ok=True)
                emit("log", f"[3/3] Extraindo e decodificando assets em {sanitize_text_paths(str(paths.assets_dir))}...")
                ext_cmd = [
                    str(paths.extract_bin),
                    "--rom-dir",
                    str(rom_dir),
                    "--out-dir",
                    str(paths.assets_dir),
                    "--key",
                    str(key_file),
                ]
                rc = run_streaming_command(ext_cmd, cwd=paths.assets_dir, on_line=lambda s: emit("log", s))
                if rc != 0:
                    emit("error", f"Falha na extracao da ROM (codigo {rc}). Verifique se a ROM e a versao Euro 961004.")
                    return

                emit("progress", 100)
                emit("done", "ROM validada e extraida com sucesso! Clique em JOGAR.")
            except Exception as exc:
                emit("error", f"Erro inesperado: {exc}")
            finally:
                if tmp_ctx is not None:
                    tmp_ctx.cleanup()

        threading.Thread(target=worker, daemon=True).start()

    def start_game() -> None:
        nonlocal busy
        if busy:
            return
        ready, msg = check_ready_state(paths)
        if not ready:
            messagebox.showwarning("Nao esta pronto", msg)
            return
        cmd = build_runtime_command(
            paths,
            mode_3v3=(mode_var.get() == "3v3"),
            fullscreen=fullscreen_var.get(),
            training=training_var.get(),
            free_play=free_play_var.get(),
        )
        busy = True
        refresh_status()
        append_log("=== Iniciando X-Men vs. Street Fighter: Hyper Reborn ===")

        def worker() -> None:
            nonlocal last_runtime_rc
            paths.assets_dir.mkdir(parents=True, exist_ok=True)
            run_env = os.environ.copy()
            bin_dir = str(paths.runtime_bin.parent)
            run_env["PATH"] = bin_dir + os.pathsep + run_env.get("PATH", "")
            rc = run_streaming_command(cmd, cwd=paths.assets_dir, on_line=lambda s: emit("log", s), log_file=paths.last_log, env=run_env)
            last_runtime_rc = rc
            if rc == 0:
                emit("done", f"Sessao encerrada (codigo {rc}). Log salvo em last_runtime.log.")
            else:
                hex_rc = f" / 0x{rc & 0xFFFFFFFF:08X}" if rc > 255 or rc < 0 else ""
                emit("error", f"Sessao encerrada com erro (codigo {rc}{hex_rc}). Log salvo em last_runtime.log.")

        threading.Thread(target=worker, daemon=True).start()

    def open_bug_report() -> None:
        bug_btn.configure(state=tk.DISABLED, text="Enviando logs/seeds...")
        append_log("=== Preparando relatorio Clean-Room (logs + runtime_new_seeds.txt)... ===")

        def worker() -> None:
            try:
                bundle = prepare_github_report_bundle(
                    paths,
                    report_kind="bug",
                    include_seeds=True,
                    last_exit_code=last_runtime_rc,
                    save_to_disk=True,
                    upload_paste=True,
                )
                emit("bug_report_ready", bundle)
            except Exception as exc:
                emit("bug_report_error", str(exc))

        threading.Thread(target=worker, daemon=True).start()

    def pick_and_play_replay() -> None:
        if os.name == "nt":
            base = Path(os.environ.get("APPDATA", str(Path.home()))) / "xmvsf-hyper-reborn" / "replays"
        else:
            xdg = os.environ.get("XDG_CONFIG_HOME")
            base = (Path(xdg) if xdg else (Path.home() / ".config")) / "xmvsf-hyper-reborn" / "replays"
        base.mkdir(parents=True, exist_ok=True)
        picked = filedialog.askopenfilename(
            title="Selecionar Replay Deterministico / TAS (.xvsrep)",
            initialdir=str(base),
            filetypes=[("XMVSF Replay / TAS", "*.xvsrep"), ("Todos os arquivos", "*.*")],
        )
        if picked:
            start_game(replay_file=picked)

    def manage_backup() -> None:
        ans = messagebox.askyesnocancel(
            "Backup de Configuracoes & Perfil",
            "Escolha uma acao:\n\n"
            "• SIM = Exportar backup (.zip) com configuracoes, perfil online e paletas\n"
            "• NAO = Restaurar um backup (.zip) existente\n"
            "• CANCELAR = Fechar",
        )
        if ans is True:
            ts = datetime.now().strftime("%Y%m%d_%H%M%S")
            dest = filedialog.asksaveasfilename(
                title="Salvar Backup Clean-Room (.zip)",
                defaultextension=".zip",
                initialfile=f"xmvsf_backup_{ts}.zip",
                filetypes=[("Backup ZIP", "*.zip")],
            )
            if dest:
                files = export_user_backup_zip(paths, Path(dest))
                append_log(f"[Backup] Exportados {len(files)} arquivo(s) -> {sanitize_text_paths(dest)}")
                messagebox.showinfo("Backup Exportado", f"Backup salvo com {len(files)} arquivo(s) de configuracao/perfil!")
        elif ans is False:
            src = filedialog.askopenfilename(
                title="Selecionar Backup (.zip) para Restaurar",
                filetypes=[("Backup ZIP", "*.zip")],
            )
            if src:
                files = restore_user_backup_zip(paths, Path(src))
                append_log(f"[Backup] Restaurados {len(files)} arquivo(s) de {sanitize_text_paths(src)}")
                messagebox.showinfo("Backup Restaurado", f"{len(files)} arquivo(s) restaurados com sucesso!\nReabra o Launcher para ver o perfil atualizado.")

    def create_app_shortcut() -> None:
        try:
            out_p = install_desktop_shortcut(paths)
            append_log(f"[Atalho] Criado atalho + icone oficial em {sanitize_text_paths(str(out_p))}")
            messagebox.showinfo("Atalho Criado", f"Atalho instalado no menu de aplicativos:\n{out_p}")
        except Exception as exc:
            messagebox.showerror("Erro ao Criar Atalho", str(exc))

    prepare_btn.configure(command=start_prepare_rom)
    play_btn.configure(command=start_game)
    bug_btn.configure(command=open_bug_report)

    def start_update_check() -> None:
        cur_v = detect_app_version(paths.root_dir)
        def worker() -> None:
            upd = check_latest_github_release(cur_v)
            if upd is not None:
                emit("update_available", upd)
        threading.Thread(target=worker, daemon=True).start()

    def poll_queue() -> None:
        nonlocal busy
        try:
            while True:
                kind, payload = log_queue.get_nowait()
                if kind == "log":
                    append_log(str(payload))
                elif kind == "progress":
                    progress["value"] = int(payload)  # type: ignore[arg-type]
                elif kind == "done":
                    busy = False
                    append_log(f"[OK] {payload}")
                    refresh_status()
                elif kind == "error":
                    busy = False
                    append_log(f"[ERRO] {payload}")
                    refresh_status()
                    messagebox.showerror("Erro", str(payload))
                elif kind == "update_available":
                    if isinstance(payload, UpdateInfo):
                        append_log(f"[Update] Nova versao disponivel no GitHub: {payload.tag} ({payload.html_url})")
                elif kind == "bug_report_ready":
                    bug_btn.configure(state=tk.NORMAL, text="Reportar Bug (GitHub)")
                    if isinstance(payload, BugReportBundle):
                        _finalize_bug_report_ui(root, payload, paths, append_log, messagebox)
                elif kind == "bug_report_error":
                    bug_btn.configure(state=tk.NORMAL, text="Reportar Bug (GitHub)")
                    append_log(f"[ERRO] Falha ao preparar relatorio: {payload}")
                    messagebox.showerror("Erro ao Reportar", f"Falha ao preparar relatorio:\n{payload}")
        except queue.Empty:
            pass
        root.after(80, poll_queue)

    refresh_status()
    append_log("Bem-vindo ao Launcher Clean-Room do X-Men vs. Street Fighter: Hyper Reborn!")
    append_log(f"Pasta isolada de dados do usuario: {sanitize_text_paths(str(paths.assets_dir))}")
    start_update_check()
    poll_queue()
    root.mainloop()
    return 0


def main(argv: Optional[list[str]] = None) -> int:
    args = sys.argv[1:] if argv is None else argv
    if "--check-ready" in args:
        paths = resolve_launcher_paths()
        ready, msg = check_ready_state(paths)
        print(msg)
        return 0 if ready else 1
    if "--print-bug-report" in args:
        print(build_clean_bug_report(resolve_launcher_paths()))
        return 0
    if "--print-seeds-report" in args:
        print(build_clean_bug_report(resolve_launcher_paths(), report_kind="seeds", include_seeds=True))
        return 0
    if "--install-shortcut" in args:
        out_p = install_desktop_shortcut(resolve_launcher_paths())
        print(f"Shortcut installed: {out_p}")
        return 0
    if "--check-update" in args:
        paths = resolve_launcher_paths()
        cur_v = detect_app_version(paths.root_dir)
        upd = check_latest_github_release(cur_v)
        if upd:
            print(f"Update available: {upd.tag} -> {upd.html_url}")
            return 0
        print(f"Up to date (v{cur_v})")
        return 0
    return launch_gui()


if __name__ == "__main__":
    raise SystemExit(main())
