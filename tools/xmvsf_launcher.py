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

import os
import platform
import queue
import re
import subprocess
import sys
import tempfile
import threading
import urllib.parse
import webbrowser
import zipfile
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path
from typing import Callable, Optional

REPO_ISSUES_URL = "https://github.com/VaGNaroK/X-Men_vs_Street_Fighter_Hyper_Reborn/issues/new"
REQUIRED_ASSETS = ("rom_data.bin", "gfx_4bpp.bin")
DEFAULT_VERSION = "0.2.0-alpha.5"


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


def check_ready_state(paths: LauncherPaths) -> tuple[bool, str]:
    """Return (is_ready_to_play, human_status_summary)."""
    missing_assets = [f for f in REQUIRED_ASSETS if not (paths.assets_dir / f).is_file()]
    has_runtime = paths.runtime_bin.is_file()
    if not missing_assets and has_runtime:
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
) -> list[str]:
    """Construct argv for launching xmvsf_runtime."""
    cmd = [str(paths.runtime_bin), "--assets", str(paths.assets_dir)]
    if mode_3v3:
        cmd.append("--3v3")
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
MAX_INLINE_SEEDS_IN_URL = 120
MAX_INLINE_SEEDS_IN_FILE = 1500
_SEED_HEX_RE = re.compile(r"\b0x([0-9A-Fa-f]{1,8})\b")
_ERROR_LINE_RE = re.compile(
    r"(\bERROR\b|\bFATAL\b|\bWARN(?:ING)?\b|\bfailed\b|\bException\b|"
    r"Missing OpenGL|Skipping OpenGL|OpenGL 3\.0\+ unavailable|"
    r"Segmentation fault|Abort|codigo [1-9]|exit code [1-9]|nao encontrado)",
    re.IGNORECASE,
)


def load_runtime_seeds(seeds_path: Path) -> list[str]:
    """Read, normalize (0xXXXXXX), deduplicate and sort harvested M68k PC seeds."""
    if not seeds_path.is_file():
        return []
    try:
        raw = seeds_path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return []
    unique: set[int] = set()
    for match in _SEED_HEX_RE.finditer(raw):
        try:
            addr = int(match.group(1), 16)
        except ValueError:
            continue
        if 0 < addr <= 0xFFFFFF:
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
) -> list[str]:
    lines: list[str] = ["### 6. Seeds de Cobertura (`runtime_new_seeds.txt`)"]
    count = len(seeds)
    if count == 0:
        lines.append("- **Status:** Nenhum `runtime_new_seeds.txt` encontrado (ou 0 seeds coletados nesta sessao).")
        lines.append("")
        return lines

    lines.append(f"- **Total de seeds unicos:** `{count}`")
    lines.append(f"- **Faixa de enderecos M68k:** `{seeds[0]}` .. `{seeds[-1]}`")
    if count <= max_inline_seeds:
        lines.append("")
        lines.append(f"<details><summary>Lista completa ({count} seeds)</summary>")
        lines.append("")
        lines.append("```text")
        lines.extend(seeds)
        lines.append("```")
        lines.append("</details>")
    else:
        preview_head = seeds[:20]
        preview_tail = seeds[-5:]
        if for_url:
            lines.append(
                f"- **Anexo necessario:** Lista com `{count}` seeds excede o limite de URL do GitHub. "
                "Arraste e solte o arquivo `runtime_new_seeds.txt` (ou o relatorio `.md` salvo) diretamente neste campo do GitHub Issue!"
            )
        else:
            lines.append(
                f"- **Anexo recomendado:** Lista com `{count}` seeds. "
                "Arraste e solte o arquivo `runtime_new_seeds.txt` diretamente na Issue do GitHub para alimentacao completa da recompilacao."
            )
        lines.append("")
        lines.append("<details><summary>Amostra dos seeds (primeiros 20 + ultimos 5)</summary>")
        lines.append("")
        lines.append("```text")
        lines.extend(preview_head)
        lines.append(f"... (+{count - 25} seeds omitidos nesta previa — anexar runtime_new_seeds.txt) ...")
        lines.extend(preview_tail)
        lines.append("```")
        lines.append("</details>")
    lines.append("")
    return lines


def build_clean_bug_report(
    paths: LauncherPaths,
    extra_notes: str = "",
    *,
    report_kind: str = "bug",
    include_seeds: bool = True,
    max_inline_seeds: int = MAX_INLINE_SEEDS_IN_URL,
    last_exit_code: Optional[int] = None,
    for_url: bool = False,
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

    # Section 2: Structured Video + Runtime + Error Diagnostics
    lines.append("### 2. Diagnostico de Video, Telemetria & Erros")
    lines.append(f"- **Video Backend:** `{diag['video_backend']}`")
    fallbacks = diag["video_fallbacks"]
    if isinstance(fallbacks, list) and fallbacks:
        lines.append("- **Cascata / Fallback de Video:**")
        for fb in fallbacks:
            lines.append(f"  - `{fb}`")
    native_stats = str(diag["native_stats"])
    if native_stats:
        lines.append(f"- **Telemetria Nativa:** `{native_stats}`")
    errors = diag["errors"]
    if isinstance(errors, list) and errors:
        lines.append(f"- **Erros / Avisos Detectados ({len(errors)}):**")
        lines.append("```text")
        lines.extend(str(e) for e in errors)
        lines.append("```")
    else:
        lines.append("- **Erros / Avisos Detectados:** Nenhum erro critico detectado automaticamente no log.")
    lines.append("")

    # Section 3: User Description / Steps
    if is_seeds_only:
        lines.append("### 3. Notas da Sessao de Testes")
        lines.append(
            extra_notes.strip()
            if extra_notes.strip()
            else "- Personagens / modos testados (ex.: Arcade 3v3, Training, especiais, finais):"
        )
    else:
        lines.append("### 3. Descricao do Bug / Passos para Reproduzir")
        lines.append(
            extra_notes.strip()
            if extra_notes.strip()
            else "1. Modo / personagens selecionados:\n2. O que aconteceu:\n3. Comportamento esperado:"
        )
    lines.append("")

    # Section 4: Sanitized xmvsf_config.ini
    if paths.config_ini.is_file():
        try:
            cfg_txt = paths.config_ini.read_text(encoding="utf-8", errors="replace").strip()
            if cfg_txt:
                lines.append("### 4. Configuracao Ativa (`xmvsf_config.ini`)")
                lines.append("<details><summary>Ver xmvsf_config.ini</summary>")
                lines.append("")
                lines.append("```ini")
                lines.append(sanitize_text_paths(cfg_txt[:2000]))
                lines.append("```")
                lines.append("</details>")
                lines.append("")
        except OSError:
            pass

    # Section 5: Runtime Log Tail
    tail = str(diag["tail"]).strip()
    if tail:
        total_lines = int(diag["total_lines"])  # type: ignore[arg-type]
        lines.append(f"### 5. Ultimas linhas do Runtime Log (`last_runtime.log` — {total_lines} linhas)")
        lines.append("<details><summary>Ver trecho do log</summary>")
        lines.append("")
        lines.append("```text")
        lines.append(tail)
        lines.append("```")
        lines.append("</details>")
        lines.append("")

    # Section 6: Runtime Seeds
    if include_seeds:
        seeds = load_runtime_seeds(paths.seeds_file)
        lines.extend(_format_seeds_section(seeds, max_inline_seeds=max_inline_seeds, for_url=for_url))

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


def prepare_github_report_bundle(
    paths: LauncherPaths,
    *,
    report_kind: str = "bug",
    extra_notes: str = "",
    include_seeds: bool = True,
    last_exit_code: Optional[int] = None,
    save_to_disk: bool = True,
) -> BugReportBundle:
    """Build full diagnostic report, save a local Clean-Room .md bundle, and build a safe GitHub Issues URL."""
    app_version = detect_app_version(paths.root_dir)
    seeds = load_runtime_seeds(paths.seeds_file) if include_seeds else []
    seeds_count = len(seeds)
    needs_seed_attachment = include_seeds and (seeds_count > MAX_INLINE_SEEDS_IN_URL)

    log_text = ""
    if paths.last_log.is_file():
        try:
            log_text = paths.last_log.read_text(encoding="utf-8", errors="replace")
        except OSError:
            log_text = ""
    errors_detected = len(analyze_runtime_log(log_text)["errors"]) if log_text else 0  # type: ignore[arg-type]

    full_markdown = build_clean_bug_report(
        paths,
        extra_notes=extra_notes,
        report_kind=report_kind,
        include_seeds=include_seeds,
        max_inline_seeds=MAX_INLINE_SEEDS_IN_FILE,
        last_exit_code=last_exit_code,
        for_url=False,
    )
    url_markdown = build_clean_bug_report(
        paths,
        extra_notes=extra_notes,
        report_kind=report_kind,
        include_seeds=include_seeds,
        max_inline_seeds=MAX_INLINE_SEEDS_IN_URL,
        last_exit_code=last_exit_code,
        for_url=True,
    )

    if len(url_markdown) > MAX_GITHUB_URL_BODY_CHARS:
        trunc_notice = (
            "\n\n---\n"
            "> **[Aviso]** Relatorio completo copiado para a area de transferencia (Ctrl+V) "
            "e salvo localmente em `extracted/reports/`. Cole aqui ou anexe o arquivo `runtime_new_seeds.txt`.\n"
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
    )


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
        values=["Off", "Classic", "KOF+Guard"],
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

    bug_btn = ctk.CTkButton(
        btn_row,
        text="Reportar Bug / Seeds (GitHub)",
        font=ctk.CTkFont(size=12, weight="bold"),
        fg_color=CRIMSON,
        hover_color=CRIM_H,
        text_color=FG,
        height=42,
        width=215,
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
        if busy:
            status_lbl.configure(text="●  EM EXECUCAO...", text_color=ACCENT)
        elif ready:
            status_lbl.configure(text="●  PRONTO PARA JOGAR", text_color=GREEN)
        else:
            status_lbl.configure(text="●  AGUARDANDO ROM", text_color=GOLD)
        play_btn.configure(state=("normal" if (ready and not busy) else "disabled"))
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

    def start_game() -> None:
        nonlocal busy
        if busy:
            return
        ready, msg = check_ready_state(paths)
        if not ready:
            messagebox.showwarning("Nao esta pronto", msg)
            return
        ad_map = {"Off (Arcade)": "off", "8-Way MvC2": "8way"}
        rl_map = {"Off": "off", "Classic": "classic", "KOF+Guard": "kof"}
        cmd = build_runtime_command(
            paths,
            mode_3v3=(mode_seg.get() == "3v3 MvC2"),
            fullscreen=bool(fullscreen_sw.get()),
            training=bool(training_sw.get()),
            free_play=bool(free_play_sw.get()),
            air_dash_mode=ad_map.get(air_dash_seg.get(), "off"),
            roll_mode=rl_map.get(roll_seg.get(), "kof"),
            combo_breaker=("on" if combo_breaker_sw.get() else "off"),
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
            emit("done", f"Sessao encerrada (codigo {rc}). Log salvo em last_runtime.log.")

        threading.Thread(target=worker, daemon=True).start()

    def open_bug_report() -> None:
        seeds = load_runtime_seeds(paths.seeds_file)
        seeds_count = len(seeds)
        log_txt = ""
        if paths.last_log.is_file():
            try:
                log_txt = paths.last_log.read_text(encoding="utf-8", errors="replace")
            except OSError:
                log_txt = ""
        diag = analyze_runtime_log(log_txt) if log_txt else {
            "video_backend": "Sem last_runtime.log ainda",
            "errors": [],
        }
        err_count = len(diag["errors"])  # type: ignore[arg-type]

        dlg = ctk.CTkToplevel(root)
        dlg.title("Reportar Bug / Enviar Seeds (GitHub)")
        dlg.configure(fg_color=BG)
        dlg.resizable(False, False)
        dlg.transient(root)
        _center_window(dlg, 620, 500)
        dlg.grab_set()

        ctk.CTkLabel(
            dlg,
            text="DIAGNOSTICO CLEAN-ROOM & ENVIO DE SEEDS (GITHUB)",
            font=ctk.CTkFont(size=15, weight="bold"),
            text_color=ACCENT,
        ).pack(anchor="w", padx=18, pady=(16, 4))

        ctk.CTkLabel(
            dlg,
            text="100% Clean-Room: nenhuma ROM, chave (.key) ou caminho pessoal e incluido.",
            font=ctk.CTkFont(size=11),
            text_color=MUTED,
        ).pack(anchor="w", padx=18, pady=(0, 10))

        # Diagnostic summary box
        summary_card = ctk.CTkFrame(dlg, fg_color=CARD, corner_radius=10, border_width=1, border_color=BORDER)
        summary_card.pack(fill="x", padx=18, pady=(0, 10))

        backend_txt = str(diag["video_backend"])
        if len(backend_txt) > 84:
            backend_txt = backend_txt[:81] + "..."
        ctk.CTkLabel(
            summary_card,
            text=f"Video: {backend_txt}",
            font=ctk.CTkFont(size=11),
            text_color=FG,
        ).pack(anchor="w", padx=12, pady=(8, 2))
        ctk.CTkLabel(
            summary_card,
            text=f"Erros/Avisos no log: {err_count}   |   Seeds coletados (runtime_new_seeds.txt): {seeds_count}",
            font=ctk.CTkFont(size=11, weight="bold"),
            text_color=(GREEN if seeds_count > 0 else GOLD),
        ).pack(anchor="w", padx=12, pady=(0, 8))

        # Report kind selector
        kind_row = ctk.CTkFrame(dlg, fg_color="transparent")
        kind_row.pack(fill="x", padx=18, pady=(0, 8))
        ctk.CTkLabel(
            kind_row,
            text="Tipo de Envio:",
            font=ctk.CTkFont(size=12, weight="bold"),
            text_color=FG,
        ).pack(side="left", padx=(0, 10))

        kind_seg = ctk.CTkSegmentedButton(
            kind_row,
            values=["Bug / Erro", "Enviar Seeds (Cobertura)"],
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
        kind_seg.set("Bug / Erro")
        kind_seg.pack(side="left")

        # Include seeds checkbox
        include_seeds_var = ctk.BooleanVar(value=(seeds_count > 0))
        seeds_lbl = (
            f"Incluir runtime_new_seeds.txt ({seeds_count} seeds unicos detectados)"
            if seeds_count > 0
            else "Incluir runtime_new_seeds.txt (nenhum seed coletado ainda)"
        )
        seeds_cb = ctk.CTkCheckBox(
            dlg,
            text=seeds_lbl,
            variable=include_seeds_var,
            fg_color=GREEN,
            hover_color=GREEN_H,
            border_color=BORDER,
            text_color=FG,
            font=ctk.CTkFont(size=12),
        )
        seeds_cb.pack(anchor="w", padx=18, pady=(0, 10))

        ctk.CTkLabel(
            dlg,
            text="Descricao do bug ou notas da sessao de testes (opcional):",
            font=ctk.CTkFont(size=12, weight="bold"),
            text_color=MUTED,
        ).pack(anchor="w", padx=18, pady=(0, 4))

        notes_box = ctk.CTkTextbox(
            dlg,
            fg_color=INPUT,
            text_color=FG,
            border_color=BORDER,
            border_width=1,
            corner_radius=8,
            height=130,
            font=ctk.CTkFont(size=12),
        )
        notes_box.pack(fill="both", expand=True, padx=18, pady=(0, 12))

        action_row = ctk.CTkFrame(dlg, fg_color="transparent")
        action_row.pack(fill="x", padx=18, pady=(0, 16))

        def do_send() -> None:
            report_kind = "seeds" if kind_seg.get() == "Enviar Seeds (Cobertura)" else "bug"
            inc_seeds = True if report_kind == "seeds" else bool(include_seeds_var.get())
            notes = notes_box.get("1.0", "end").strip()

            bundle = prepare_github_report_bundle(
                paths,
                report_kind=report_kind,
                extra_notes=notes,
                include_seeds=inc_seeds,
                last_exit_code=last_runtime_rc,
                save_to_disk=True,
            )
            root.clipboard_clear()
            root.clipboard_append(bundle.full_markdown)
            root.update()

            append_log(f"=== Relatorio Clean-Room ({report_kind}) copiado para a area de transferencia ===")
            if bundle.saved_report_path is not None:
                append_log(f"[Report] Salvo em: {sanitize_text_paths(str(bundle.saved_report_path))}")
            if bundle.seeds_path is not None:
                append_log(f"[Seeds] {bundle.seeds_count} seeds prontos em: {sanitize_text_paths(str(bundle.seeds_path))}")

            webbrowser.open(bundle.github_url)

            msg_parts = [
                "Diagnostico detalhado Clean-Room copiado para a area de transferencia (Ctrl+V)!",
                "A pagina de Issues do GitHub foi aberta no navegador.",
            ]
            if bundle.saved_report_path is not None:
                msg_parts.append(f"\nRelatorio completo salvo em:\n{bundle.saved_report_path.name}")
            if bundle.needs_seed_attachment and bundle.seeds_path is not None:
                msg_parts.append(
                    f"\nIMPORTANTE ({bundle.seeds_count} seeds):\n"
                    "Como a lista de seeds e grande para a URL do GitHub, arraste e solte o arquivo "
                    "'runtime_new_seeds.txt' diretamente na caixa da Issue do GitHub.\n"
                    "Deseja abrir a pasta onde o arquivo esta salvo agora?"
                )
                if messagebox.askyesno("Reportar no GitHub (Anexar Seeds)", "\n".join(msg_parts), parent=dlg):
                    open_folder_in_file_manager(paths.assets_dir)
            else:
                messagebox.showinfo("Reportar no GitHub (Clean-Room)", "\n".join(msg_parts), parent=dlg)
            dlg.destroy()

        ctk.CTkButton(
            action_row,
            text="Abrir no GitHub + Copiar Relatorio",
            font=ctk.CTkFont(size=12, weight="bold"),
            fg_color=GREEN,
            hover_color=GREEN_H,
            text_color="#07130C",
            height=38,
            width=245,
            corner_radius=8,
            command=do_send,
        ).pack(side="left", padx=(0, 8))

        ctk.CTkButton(
            action_row,
            text="Abrir Pasta dos Arquivos",
            font=ctk.CTkFont(size=12, weight="bold"),
            fg_color=BLUE,
            hover_color=BLUE_H,
            text_color="#FFFFFF",
            height=38,
            width=185,
            corner_radius=8,
            command=lambda: open_folder_in_file_manager(paths.assets_dir),
        ).pack(side="left", padx=(0, 8))

        ctk.CTkButton(
            action_row,
            text="Fechar",
            font=ctk.CTkFont(size=12),
            fg_color="#2A3550",
            hover_color="#38476B",
            text_color=FG,
            height=38,
            width=90,
            corner_radius=8,
            command=dlg.destroy,
        ).pack(side="right")

    prepare_btn.configure(command=start_prepare_rom)
    play_btn.configure(command=start_game)
    bug_btn.configure(command=open_bug_report)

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
        except queue.Empty:
            pass
        root.after(80, poll_queue)

    refresh_status()
    append_log("Bem-vindo ao Launcher Clean-Room do X-Men vs. Street Fighter: Hyper Reborn!")
    append_log(f"Pasta isolada de dados do usuario: {sanitize_text_paths(str(paths.assets_dir))}")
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
        text="Reportar Bug / Seeds (GitHub)",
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
        status_var.set(msg)
        status_lbl.configure(fg=GREEN if ready else GOLD)
        play_btn.configure(state=(tk.NORMAL if (ready and not busy) else tk.DISABLED))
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
            emit("done", f"Sessao encerrada (codigo {rc}). Log salvo em last_runtime.log.")

        threading.Thread(target=worker, daemon=True).start()

    def open_bug_report() -> None:
        seeds = load_runtime_seeds(paths.seeds_file)
        seeds_count = len(seeds)
        log_txt = ""
        if paths.last_log.is_file():
            try:
                log_txt = paths.last_log.read_text(encoding="utf-8", errors="replace")
            except OSError:
                log_txt = ""
        diag = analyze_runtime_log(log_txt) if log_txt else {
            "video_backend": "Sem last_runtime.log ainda",
            "errors": [],
        }
        err_count = len(diag["errors"])  # type: ignore[arg-type]

        dlg = tk.Toplevel(root)
        dlg.title("Reportar Bug / Enviar Seeds (GitHub)")
        dlg.configure(bg=BG)
        dlg.resizable(False, False)
        dlg.transient(root)
        _center_window(dlg, 600, 480)
        dlg.grab_set()

        tk.Label(
            dlg,
            text="DIAGNOSTICO CLEAN-ROOM & ENVIO DE SEEDS (GITHUB)",
            font=("TkDefaultFont", 11, "bold"),
            bg=BG,
            fg=ACCENT,
        ).pack(anchor=tk.W, padx=16, pady=(14, 2))

        tk.Label(
            dlg,
            text="100% Clean-Room: nenhuma ROM, chave (.key) ou caminho pessoal e incluido.",
            font=("TkDefaultFont", 9),
            bg=BG,
            fg=MUTED,
        ).pack(anchor=tk.W, padx=16, pady=(0, 8))

        summary = tk.Frame(dlg, bg=PANEL, padx=10, pady=8)
        summary.pack(fill=tk.X, padx=16, pady=(0, 10))
        backend_txt = str(diag["video_backend"])
        if len(backend_txt) > 80:
            backend_txt = backend_txt[:77] + "..."
        tk.Label(summary, text=f"Video: {backend_txt}", bg=PANEL, fg=FG, font=("TkDefaultFont", 9)).pack(anchor=tk.W)
        tk.Label(
            summary,
            text=f"Erros/Avisos no log: {err_count}  |  Seeds coletados: {seeds_count}",
            bg=PANEL,
            fg=(GREEN if seeds_count > 0 else GOLD),
            font=("TkDefaultFont", 9, "bold"),
        ).pack(anchor=tk.W, pady=(2, 0))

        kind_var = tk.StringVar(value="bug")
        kind_row = tk.Frame(dlg, bg=BG)
        kind_row.pack(fill=tk.X, padx=16, pady=(0, 6))
        tk.Label(kind_row, text="Tipo de Envio:", bg=BG, fg=FG, font=("TkDefaultFont", 9, "bold")).pack(side=tk.LEFT, padx=(0, 8))
        tk.Radiobutton(
            kind_row, text="Bug / Erro", variable=kind_var, value="bug",
            bg=BG, fg=FG, selectcolor=PANEL, activebackground=BG, activeforeground=FG,
        ).pack(side=tk.LEFT, padx=(0, 10))
        tk.Radiobutton(
            kind_row, text="Enviar Seeds (Cobertura)", variable=kind_var, value="seeds",
            bg=BG, fg=FG, selectcolor=PANEL, activebackground=BG, activeforeground=FG,
        ).pack(side=tk.LEFT)

        include_seeds_var = tk.BooleanVar(value=(seeds_count > 0))
        seeds_lbl = (
            f"Incluir runtime_new_seeds.txt ({seeds_count} seeds unicos detectados)"
            if seeds_count > 0
            else "Incluir runtime_new_seeds.txt (nenhum seed coletado ainda)"
        )
        tk.Checkbutton(
            dlg,
            text=seeds_lbl,
            variable=include_seeds_var,
            bg=BG,
            fg=FG,
            selectcolor=PANEL,
            activebackground=BG,
            activeforeground=FG,
        ).pack(anchor=tk.W, padx=16, pady=(0, 8))

        tk.Label(
            dlg,
            text="Descricao do bug ou notas da sessao de testes (opcional):",
            bg=BG,
            fg=MUTED,
            font=("TkDefaultFont", 9, "bold"),
        ).pack(anchor=tk.W, padx=16, pady=(0, 4))

        notes_box = scrolledtext.ScrolledText(
            dlg,
            bg="#0D1326",
            fg=FG,
            insertbackground=FG,
            relief=tk.FLAT,
            height=8,
            font=("TkDefaultFont", 9),
        )
        notes_box.pack(fill=tk.BOTH, expand=True, padx=16, pady=(0, 10))

        action_row = tk.Frame(dlg, bg=BG)
        action_row.pack(fill=tk.X, padx=16, pady=(0, 14))

        def do_send() -> None:
            report_kind = kind_var.get()
            inc_seeds = True if report_kind == "seeds" else bool(include_seeds_var.get())
            notes = notes_box.get("1.0", tk.END).strip()

            bundle = prepare_github_report_bundle(
                paths,
                report_kind=report_kind,
                extra_notes=notes,
                include_seeds=inc_seeds,
                last_exit_code=last_runtime_rc,
                save_to_disk=True,
            )
            root.clipboard_clear()
            root.clipboard_append(bundle.full_markdown)
            root.update()

            append_log(f"=== Relatorio Clean-Room ({report_kind}) copiado para a area de transferencia ===")
            if bundle.saved_report_path is not None:
                append_log(f"[Report] Salvo em: {sanitize_text_paths(str(bundle.saved_report_path))}")
            if bundle.seeds_path is not None:
                append_log(f"[Seeds] {bundle.seeds_count} seeds prontos em: {sanitize_text_paths(str(bundle.seeds_path))}")

            webbrowser.open(bundle.github_url)

            msg_parts = [
                "Diagnostico detalhado Clean-Room copiado para a area de transferencia (Ctrl+V)!",
                "A pagina de Issues do GitHub foi aberta no navegador.",
            ]
            if bundle.saved_report_path is not None:
                msg_parts.append(f"\nRelatorio completo salvo em:\n{bundle.saved_report_path.name}")
            if bundle.needs_seed_attachment and bundle.seeds_path is not None:
                msg_parts.append(
                    f"\nIMPORTANTE ({bundle.seeds_count} seeds):\n"
                    "Como a lista de seeds e grande para a URL do GitHub, arraste e solte o arquivo "
                    "'runtime_new_seeds.txt' diretamente na caixa da Issue do GitHub.\n"
                    "Deseja abrir a pasta onde o arquivo esta salvo agora?"
                )
                if messagebox.askyesno("Reportar no GitHub (Anexar Seeds)", "\n".join(msg_parts), parent=dlg):
                    open_folder_in_file_manager(paths.assets_dir)
            else:
                messagebox.showinfo("Reportar no GitHub (Clean-Room)", "\n".join(msg_parts), parent=dlg)
            dlg.destroy()

        tk.Button(
            action_row,
            text="Abrir no GitHub + Copiar Relatorio",
            font=("TkDefaultFont", 9, "bold"),
            bg="#1F9D55",
            fg="#FFFFFF",
            relief=tk.FLAT,
            padx=12,
            pady=7,
            command=do_send,
        ).pack(side=tk.LEFT, padx=(0, 8))

        tk.Button(
            action_row,
            text="Abrir Pasta dos Arquivos",
            font=("TkDefaultFont", 9, "bold"),
            bg="#2654A8",
            fg=FG,
            relief=tk.FLAT,
            padx=12,
            pady=7,
            command=lambda: open_folder_in_file_manager(paths.assets_dir),
        ).pack(side=tk.LEFT, padx=(0, 8))

        tk.Button(
            action_row,
            text="Fechar",
            font=("TkDefaultFont", 9),
            bg="#2A3550",
            fg=FG,
            relief=tk.FLAT,
            padx=12,
            pady=7,
            command=dlg.destroy,
        ).pack(side=tk.RIGHT)

    prepare_btn.configure(command=start_prepare_rom)
    play_btn.configure(command=start_game)
    bug_btn.configure(command=open_bug_report)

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
        except queue.Empty:
            pass
        root.after(80, poll_queue)

    refresh_status()
    append_log("Bem-vindo ao Launcher Clean-Room do X-Men vs. Street Fighter: Hyper Reborn!")
    append_log(f"Pasta isolada de dados do usuario: {sanitize_text_paths(str(paths.assets_dir))}")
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
    return launch_gui()


if __name__ == "__main__":
    raise SystemExit(main())
