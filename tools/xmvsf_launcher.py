#!/usr/bin/env python3
"""
X-Men vs. Street Fighter: Hyper Reborn — Clean-Room User Launcher (Spec 015)

Zero-dependency Python 3 + Tkinter GUI launcher supporting:
  - Source checkout (Linux/macOS/Windows)
  - Linux portable AppImage ($APPIMAGE / $APPDIR)
  - Windows portable .exe (PyInstaller sys.frozen)

Strictly Clean-Room: never bundles or transmits Capcom ROMs, keys, or extracted assets.
"""

from __future__ import annotations

import os
import platform
import queue
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import urllib.parse
import webbrowser
import zipfile
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Optional

REPO_ISSUES_URL = "https://github.com/VaGNaroK/X-Men_vs_Street_Fighter_Hyper_Reborn/issues/new"
REQUIRED_ASSETS = ("rom_data.bin", "gfx_4bpp.bin")


@dataclass(frozen=True)
class LauncherPaths:
    mode: str           # "source" | "appimage" | "windows_portable"
    root_dir: Path      # Repo root or portable bundle directory
    bin_dir: Path       # Directory containing xmvsf_extract / xmvsf_recomp / xmvsf_runtime
    assets_dir: Path    # User-local extracted/ directory
    recomp_dir: Path    # Generated C++ recomp_out/ (source mode only)
    build_dir: Path     # CMake build/ (source mode only)
    exe_suffix: str     # ".exe" on Windows, "" on POSIX

    @property
    def extract_bin(self) -> Path:
        return self.bin_dir / f"xmvsf_extract{self.exe_suffix}"

    @property
    def recomp_bin(self) -> Path:
        return self.bin_dir / f"xmvsf_recomp{self.exe_suffix}"

    @property
    def runtime_bin(self) -> Path:
        return self.bin_dir / f"xmvsf_runtime{self.exe_suffix}"

    @property
    def config_ini(self) -> Path:
        return self.assets_dir / "xmvsf_config.ini"

    @property
    def last_log(self) -> Path:
        return self.assets_dir / "last_runtime.log"


def resolve_launcher_paths(
    *,
    env: Optional[dict[str, str]] = None,
    frozen: Optional[bool] = None,
    executable: Optional[Path] = None,
    script_file: Optional[Path] = None,
    is_windows: Optional[bool] = None,
) -> LauncherPaths:
    """Resolve binary & writable asset paths across Source, Linux AppImage, and Windows Portable."""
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
            xdg_data = env_map.get("XDG_DATA_HOME", "").strip()
            base_data = Path(xdg_data) if xdg_data else (Path.home() / ".local" / "share")
            assets_dir = base_data / "xmvsf-hyper-reborn" / "extracted"
        return LauncherPaths(
            mode="appimage",
            root_dir=appdir,
            bin_dir=appdir / "usr" / "bin",
            assets_dir=assets_dir,
            recomp_dir=assets_dir.parent / "recomp_out",
            build_dir=assets_dir.parent / "build",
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
            recomp_dir=portable_dir / "recomp_out",
            build_dir=portable_dir / "build",
            exe_suffix=exe_suffix,
        )

    # 3. Source Checkout (default: tools/xmvsf_launcher.py -> repo root)
    here = Path(__file__).resolve() if script_file is None else script_file.resolve()
    root_dir = here.parent.parent if here.parent.name == "tools" else here.parent
    build_dir = root_dir / "build"
    # Support multi-config Windows generators (build/Release) if present
    bin_dir = build_dir
    if win and (build_dir / "Release" / f"xmvsf_runtime{exe_suffix}").is_file():
        bin_dir = build_dir / "Release"
    return LauncherPaths(
        mode="source",
        root_dir=root_dir,
        bin_dir=bin_dir,
        assets_dir=root_dir / "extracted",
        recomp_dir=root_dir / "recomp_out",
        build_dir=build_dir,
        exe_suffix=exe_suffix,
    )


def check_ready_state(paths: LauncherPaths) -> tuple[bool, str]:
    """Return (is_ready_to_play, human_status_summary)."""
    missing_assets = [f for f in REQUIRED_ASSETS if not (paths.assets_dir / f).is_file()]
    has_runtime = paths.runtime_bin.is_file()
    if not missing_assets and has_runtime:
        return True, "PRONTO PARA JOGAR! (Assets extraidos + runtime pronto)"
    if missing_assets and not has_runtime:
        return False, "Selecione a ROM (.zip ou pasta) e clique em Extrair & Recompilar."
    if missing_assets:
        return False, f"Assets faltando ({', '.join(missing_assets)}). Selecione a ROM e extraia."
    return False, "Runtime ainda nao compilado. Clique em Extrair & Recompilar."


def find_key_file(rom_dir: Path) -> Optional[Path]:
    """Auto-detect a 20-byte CPS-2 .key file inside rom_dir."""
    if not rom_dir.is_dir():
        return None
    direct = rom_dir / "xmvsf.key"
    if direct.is_file():
        return direct
    for child in sorted(rom_dir.iterdir()):
        if child.is_file() and child.suffix.lower() == ".key":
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
) -> list[str]:
    """Construct argv for launching xmvsf_runtime."""
    cmd = [str(paths.runtime_bin), "--assets", str(paths.assets_dir)]
    if mode_3v3:
        cmd.append("--3v3")
    if fullscreen:
        cmd.append("--fullscreen")
    if training:
        cmd.append("--training")
    return cmd


def sanitize_text_paths(text: str) -> str:
    """Redact user home directory paths from bug reports."""
    home = str(Path.home())
    if home and len(home) > 1:
        text = text.replace(home, "~")
    # Also redact any accidental absolute Windows user paths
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


def build_clean_bug_report(paths: LauncherPaths, extra_notes: str = "") -> str:
    """Build a 100% Clean-Room diagnostic bug report (ZERO ROMs, keys, or binary assets)."""
    lines: list[str] = [
        "### Ambiente / Environment",
        f"- **OS:** {platform.system()} {platform.release()} ({platform.machine()})",
        f"- **Launcher Mode:** `{paths.mode}`",
        f"- **Git Commit:** `{detect_git_commit(paths.root_dir)}`",
        f"- **Python:** `{platform.python_version()}`",
        "",
        "### Descricao do Bug / Steps to Reproduce",
        extra_notes.strip() if extra_notes.strip() else "1. \n2. \n3. ",
        "",
    ]

    if paths.config_ini.is_file():
        try:
            cfg_txt = paths.config_ini.read_text(encoding="utf-8", errors="replace").strip()
            if cfg_txt:
                lines.append("### xmvsf_config.ini")
                lines.append("```ini")
                lines.append(sanitize_text_paths(cfg_txt[:2000]))
                lines.append("```")
                lines.append("")
        except OSError:
            pass

    if paths.last_log.is_file():
        try:
            log_lines = paths.last_log.read_text(encoding="utf-8", errors="replace").splitlines()
            tail = "\n".join(log_lines[-40:])
            if tail.strip():
                lines.append("### Ultimas linhas do Runtime Log (`last_runtime.log`)")
                lines.append("```text")
                lines.append(sanitize_text_paths(tail))
                lines.append("```")
        except OSError:
            pass

    return "\n".join(lines).strip() + "\n"


def can_compile_natively(paths: LauncherPaths) -> bool:
    """Return True if running in a source checkout with CMake available."""
    return paths.mode == "source" and (paths.root_dir / "CMakeLists.txt").is_file() and shutil.which("cmake") is not None


def run_streaming_command(
    cmd: list[str],
    *,
    cwd: Path,
    on_line: Callable[[str], None],
    log_file: Optional[Path] = None,
) -> int:
    """Execute subprocess streaming stdout+stderr line by line to callback (and optional log file)."""
    on_line(f"$ {' '.join(cmd)}")
    creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" and hasattr(subprocess, "CREATE_NO_WINDOW") else 0
    proc = subprocess.Popen(
        cmd,
        cwd=str(cwd),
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


def launch_gui() -> int:
    import tkinter as tk
    from tkinter import filedialog, messagebox, scrolledtext, ttk

    paths = resolve_launcher_paths()
    log_queue: queue.Queue[tuple[str, object]] = queue.Queue()
    busy = False

    root = tk.Tk()
    root.title("X-Men vs. Street Fighter: Hyper Reborn — Launcher")
    root.geometry("760x580")
    root.minsize(680, 520)

    # Dark Arcade Theme
    BG = "#0D1324"
    PANEL = "#151F38"
    FG = "#E8F1FF"
    ACCENT = "#38D9FF"
    GOLD = "#FFD447"
    GREEN = "#3BE288"
    RED = "#FF5E6C"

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

    # ROM Selection Card
    rom_card = tk.Frame(root, bg=PANEL, padx=12, pady=10, highlightbackground="#263966", highlightthickness=1)
    rom_card.pack(fill=tk.X, padx=14, pady=4)

    rom_path_var = tk.StringVar()
    key_path_var = tk.StringVar()

    tk.Label(rom_card, text="1. ROM do Jogo (xmvsf.zip / xmvsfe.zip ou pasta descompactada):", fg=FG, bg=PANEL, font=("TkDefaultFont", 9, "bold")).grid(row=0, column=0, columnspan=3, sticky="w", pady=(0, 4))
    tk.Entry(rom_card, textvariable=rom_path_var, bg="#0A1020", fg=FG, insertbackground=FG, relief=tk.FLAT).grid(row=1, column=0, sticky="ew", padx=(0, 6), ipady=4)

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
            auto_key = find_key_file(Path(p))
            if auto_key and not key_path_var.get():
                key_path_var.set(str(auto_key))

    def pick_key() -> None:
        p = filedialog.askopenfilename(
            title="Selecionar xmvsf.key (opcional)",
            filetypes=[("CPS-2 Key", "*.key"), ("All files", "*.*")],
        )
        if p:
            key_path_var.set(p)

    tk.Button(rom_card, text="Arquivo .ZIP", command=pick_zip, bg="#22345E", fg=FG, relief=tk.FLAT, padx=10, pady=4).grid(row=1, column=1, padx=3)
    tk.Button(rom_card, text="Pasta ROM", command=pick_folder, bg="#22345E", fg=FG, relief=tk.FLAT, padx=10, pady=4).grid(row=1, column=2, padx=(3, 0))

    tk.Label(rom_card, text="Chave xmvsf.key (opcional — detectada automaticamente se estiver junto da ROM):", fg="#9FB3D9", bg=PANEL, font=("TkDefaultFont", 8)).grid(row=2, column=0, columnspan=3, sticky="w", pady=(8, 3))
    tk.Entry(rom_card, textvariable=key_path_var, bg="#0A1020", fg=FG, insertbackground=FG, relief=tk.FLAT).grid(row=3, column=0, columnspan=2, sticky="ew", padx=(0, 6), ipady=3)
    tk.Button(rom_card, text="Selecionar .KEY", command=pick_key, bg="#22345E", fg=FG, relief=tk.FLAT, padx=10, pady=3).grid(row=3, column=2)
    rom_card.columnconfigure(0, weight=1)

    # Options & Actions Row
    opt_card = tk.Frame(root, bg=PANEL, padx=12, pady=10, highlightbackground="#263966", highlightthickness=1)
    opt_card.pack(fill=tk.X, padx=14, pady=6)

    mode_var = tk.StringVar(value="3v3")
    fullscreen_var = tk.BooleanVar(value=False)
    training_var = tk.BooleanVar(value=False)

    opts_left = tk.Frame(opt_card, bg=PANEL)
    opts_left.pack(side=tk.LEFT, fill=tk.X, expand=True)
    tk.Label(opts_left, text="Modo:", fg=GOLD, bg=PANEL, font=("TkDefaultFont", 9, "bold")).pack(side=tk.LEFT, padx=(0, 6))
    tk.Radiobutton(opts_left, text="3v3 MvC2", variable=mode_var, value="3v3", bg=PANEL, fg=FG, selectcolor="#0A1020", activebackground=PANEL, activeforeground=ACCENT).pack(side=tk.LEFT, padx=4)
    tk.Radiobutton(opts_left, text="2v2 Arcade", variable=mode_var, value="2v2", bg=PANEL, fg=FG, selectcolor="#0A1020", activebackground=PANEL, activeforeground=ACCENT).pack(side=tk.LEFT, padx=4)
    tk.Checkbutton(opts_left, text="Tela Cheia", variable=fullscreen_var, bg=PANEL, fg=FG, selectcolor="#0A1020", activebackground=PANEL, activeforeground=ACCENT).pack(side=tk.LEFT, padx=10)
    tk.Checkbutton(opts_left, text="Treino", variable=training_var, bg=PANEL, fg=FG, selectcolor="#0A1020", activebackground=PANEL, activeforeground=ACCENT).pack(side=tk.LEFT, padx=4)

    # Action Buttons
    btn_row = tk.Frame(root, bg=BG, padx=14, pady=4)
    btn_row.pack(fill=tk.X)

    recomp_btn = tk.Button(
        btn_row,
        text="Extrair & Recompilar",
        font=("TkDefaultFont", 10, "bold"),
        bg="#2654A8",
        fg=FG,
        relief=tk.FLAT,
        padx=14,
        pady=9,
    )
    recomp_btn.pack(side=tk.LEFT, padx=(0, 8))

    play_btn = tk.Button(
        btn_row,
        text="▶  JOGAR (PLAY)",
        font=("TkDefaultFont", 11, "bold"),
        bg="#1F9D55",
        fg="#FFFFFF",
        disabledforeground="#7A9486",
        relief=tk.FLAT,
        padx=22,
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
        height=14,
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
        recomp_btn.configure(state=(tk.DISABLED if busy else tk.NORMAL))

    def emit(kind: str, payload: object) -> None:
        log_queue.put((kind, payload))

    def start_extract_and_recompile() -> None:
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

        busy = True
        refresh_status()
        progress["value"] = 5
        append_log("=== Iniciando Extracao & Recompilacao Clean-Room ===")

        def worker() -> None:
            tmp_ctx = None
            try:
                rom_dir = rom_src
                if rom_src.is_file() and rom_src.suffix.lower() == ".zip":
                    emit("log", f"[1/4] Descompactando {rom_src.name} em diretorio temporario...")
                    tmp_ctx = tempfile.TemporaryDirectory(prefix="xmvsf_rom_")
                    rom_dir = safe_extract_zip(rom_src, Path(tmp_ctx.name))
                emit("progress", 15)

                # Step 1: Ensure extractor & recompiler exist in source mode
                if can_compile_natively(paths) and (not paths.extract_bin.is_file() or not paths.recomp_bin.is_file()):
                    emit("log", "[1/4] Compilando ferramentas xmvsf_extract & xmvsf_recomp...")
                    gen_args = ["-G", "Ninja"] if shutil.which("ninja") else []
                    rc = run_streaming_command(
                        ["cmake", "-B", str(paths.build_dir), *gen_args, "-DCMAKE_BUILD_TYPE=Release"],
                        cwd=paths.root_dir,
                        on_line=lambda s: emit("log", s),
                    )
                    if rc != 0:
                        emit("error", f"Falha ao configurar CMake (codigo {rc}).")
                        return
                    rc = run_streaming_command(
                        ["cmake", "--build", str(paths.build_dir), "--target", "xmvsf_extract", "xmvsf_recomp"],
                        cwd=paths.root_dir,
                        on_line=lambda s: emit("log", s),
                    )
                    if rc != 0:
                        emit("error", f"Falha ao compilar xmvsf_extract/xmvsf_recomp (codigo {rc}).")
                        return
                emit("progress", 35)

                # Step 2: Run xmvsf_extract
                if not paths.extract_bin.is_file():
                    emit("error", f"Binario nao encontrado: {paths.extract_bin}")
                    return
                paths.assets_dir.mkdir(parents=True, exist_ok=True)
                emit("log", "[2/4] Extraindo e decodificando ROM CPS-2 (xmvsf_extract)...")
                ext_cmd = [str(paths.extract_bin), "--rom-dir", str(rom_dir), "--out-dir", str(paths.assets_dir)]
                key_str = key_path_var.get().strip()
                key_file = Path(key_str) if key_str else find_key_file(rom_dir)
                if key_file and key_file.is_file():
                    ext_cmd.extend(["--key", str(key_file)])
                rc = run_streaming_command(ext_cmd, cwd=paths.root_dir, on_line=lambda s: emit("log", s))
                if rc != 0:
                    emit("error", f"Falha na extracao da ROM (codigo {rc}). Verifique os arquivos da ROM Euro 961023 e a chave xmvsf.key.")
                    return
                emit("progress", 60)

                # Step 3 & 4: Static C++20 Recompilation (when source tree + CMake are present)
                if can_compile_natively(paths) and paths.recomp_bin.is_file():
                    emit("log", "[3/4] Executando Recompilacao Estatica M68k -> C++20 (xmvsf_recomp)...")
                    # Clean any stale recomp_part_*.cpp from prior runs so CMake GLOB never mixes old/new TUs
                    if paths.recomp_dir.is_dir():
                        for old_tu in paths.recomp_dir.glob("recomp_part_*.cpp"):
                            try:
                                old_tu.unlink()
                            except OSError:
                                pass
                    recomp_cmd = [str(paths.recomp_bin), "--assets", str(paths.assets_dir), "--out-dir", str(paths.recomp_dir)]
                    for seed_file in sorted(paths.assets_dir.glob("*seed*.txt")):
                        if seed_file.is_file():
                            recomp_cmd.extend(["--seeds-file", str(seed_file)])
                    rc = run_streaming_command(recomp_cmd, cwd=paths.root_dir, on_line=lambda s: emit("log", s))
                    if rc != 0:
                        emit("error", f"Falha no xmvsf_recomp (codigo {rc}).")
                        return
                    emit("progress", 80)

                    emit("log", "[4/4] Compilando xmvsf_runtime em C++20 nativo...")
                    rc = run_streaming_command(["cmake", "-B", str(paths.build_dir)], cwd=paths.root_dir, on_line=lambda s: emit("log", s))
                    if rc == 0:
                        rc = run_streaming_command(
                            ["cmake", "--build", str(paths.build_dir), "--target", "xmvsf_runtime"],
                            cwd=paths.root_dir,
                            on_line=lambda s: emit("log", s),
                        )
                    if rc != 0:
                        emit("error", f"Falha ao compilar xmvsf_runtime (codigo {rc}).")
                        return
                else:
                    emit("log", "[Modo Portatil] Assets extraidos! Usando xmvsf_runtime embarcado.")

                emit("progress", 100)
                emit("done", "Extracao e recompilacao concluidas com sucesso! Clique em JOGAR.")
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
        )
        busy = True
        refresh_status()
        append_log("=== Iniciando X-Men vs. Street Fighter: Hyper Reborn ===")

        def worker() -> None:
            rc = run_streaming_command(cmd, cwd=paths.root_dir, on_line=lambda s: emit("log", s), log_file=paths.last_log)
            emit("done", f"Sessao encerrada (codigo {rc}). Log salvo em extracted/last_runtime.log.")

        threading.Thread(target=worker, daemon=True).start()

    def open_bug_report() -> None:
        report = build_clean_bug_report(paths)
        root.clipboard_clear()
        root.clipboard_append(report)
        root.update()
        append_log("=== Relatorio Clean-Room copiado para a area de transferencia ===")

        # Open GitHub Issues with title + sanitized body (truncated to safe URL length)
        query = urllib.parse.urlencode({
            "title": "[Bug] ",
            "body": report[:1800],
        })
        webbrowser.open(f"{REPO_ISSUES_URL}?{query}")
        messagebox.showinfo(
            "Reportar Bug (Clean-Room)",
            "Diagnostico limpo (sem ROMs ou chaves) copiado para a area de transferencia!\n"
            "A pagina de Issues do GitHub foi aberta — basta colar (Ctrl+V) se necessario e descrever o bug.",
        )

    recomp_btn.configure(command=start_extract_and_recompile)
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
    append_log(f"Diretorio de assets: {sanitize_text_paths(str(paths.assets_dir))}")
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
    return launch_gui()


if __name__ == "__main__":
    raise SystemExit(main())
