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
from pathlib import Path
from typing import Callable, Optional

REPO_ISSUES_URL = "https://github.com/VaGNaroK/X-Men_vs_Street_Fighter_Hyper_Reborn/issues/new"
REQUIRED_ASSETS = ("rom_data.bin", "gfx_4bpp.bin")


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
    root.geometry("740x530")
    root.minsize(660, 480)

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
        text="ROM CPS-2 Euro 961023 (xmvsf.zip / pasta com chips + xmvsf.key inclusa):",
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
                        "Use o dump completo da ROM Euro 961023 (com xmvsf.key inclusa).",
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
                    emit("error", f"Falha na extracao da ROM (codigo {rc}). Verifique se a ROM e a versao Euro 961023.")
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
        )
        busy = True
        refresh_status()
        append_log("=== Iniciando X-Men vs. Street Fighter: Hyper Reborn ===")

        def worker() -> None:
            paths.assets_dir.mkdir(parents=True, exist_ok=True)
            rc = run_streaming_command(cmd, cwd=paths.assets_dir, on_line=lambda s: emit("log", s), log_file=paths.last_log)
            emit("done", f"Sessao encerrada (codigo {rc}). Log salvo em last_runtime.log.")

        threading.Thread(target=worker, daemon=True).start()

    def open_bug_report() -> None:
        report = build_clean_bug_report(paths)
        root.clipboard_clear()
        root.clipboard_append(report)
        root.update()
        append_log("=== Relatorio Clean-Room copiado para a area de transferencia ===")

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
    return launch_gui()


if __name__ == "__main__":
    raise SystemExit(main())
