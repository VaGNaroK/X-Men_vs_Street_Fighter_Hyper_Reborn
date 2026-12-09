#!/usr/bin/env python3
"""Unit tests for tools/xmvsf_launcher.py (Spec 015 Phase 1)."""

from __future__ import annotations

import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))

import xmvsf_launcher as launcher  # noqa: E402


class TestLauncherPaths(unittest.TestCase):
    def test_source_checkout_uses_isolated_user_dir(self) -> None:
        p = launcher.resolve_launcher_paths(
            env={"XDG_DATA_HOME": "/tmp/xmvsf_xdg_test"},
            frozen=False,
            script_file=Path("/opt/xmvsf/tools/xmvsf_launcher.py"),
            is_windows=False,
        )
        self.assertEqual(p.mode, "source")
        self.assertEqual(p.root_dir, Path("/opt/xmvsf"))
        self.assertEqual(p.runtime_bin, Path("/opt/xmvsf/build/xmvsf_runtime"))
        # Must NEVER write into /opt/xmvsf (repo stays 100% untouched!)
        self.assertEqual(p.assets_dir, Path("/tmp/xmvsf_xdg_test/xmvsf-hyper-reborn/extracted"))
        self.assertNotIn("/opt/xmvsf", str(p.assets_dir))

    def test_linux_appimage_xdg_and_portable_marker(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            appdir = Path(td) / "AppDir"
            appimg = Path(td) / "XMVSF.AppImage"
            p = launcher.resolve_launcher_paths(
                env={
                    "APPDIR": str(appdir),
                    "APPIMAGE": str(appimg),
                    "XDG_DATA_HOME": str(Path(td) / "xdg"),
                },
                frozen=False,
                is_windows=False,
            )
            self.assertEqual(p.mode, "appimage")
            self.assertEqual(p.bin_dir, appdir / "usr" / "bin")
            self.assertEqual(p.assets_dir, Path(td) / "xdg" / "xmvsf-hyper-reborn" / "extracted")

            # With portable.txt beside AppImage, assets stay portable right next to it
            (Path(td) / "portable.txt").write_text("1", encoding="utf-8")
            p2 = launcher.resolve_launcher_paths(
                env={"APPDIR": str(appdir), "APPIMAGE": str(appimg)},
                frozen=False,
                is_windows=False,
            )
            self.assertEqual(p2.assets_dir, Path(td) / "extracted")

    def test_windows_portable_exe_paths(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            fake_exe = Path(td) / "xmvsf_launcher.exe"
            p = launcher.resolve_launcher_paths(
                env={},
                frozen=True,
                executable=fake_exe,
                is_windows=True,
            )
            self.assertEqual(p.mode, "windows_portable")
            self.assertEqual(p.bin_dir, Path(td).resolve())
            self.assertEqual(p.assets_dir, Path(td).resolve() / "extracted")
            self.assertEqual(p.runtime_bin.name, "xmvsf_runtime.exe")
            self.assertEqual(p.extract_bin.name, "xmvsf_extract.exe")


class TestLauncherRomAndReady(unittest.TestCase):
    def test_ready_state_and_runtime_cmd(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            p = launcher.LauncherPaths(
                mode="source",
                root_dir=root,
                bin_dir=root / "build",
                assets_dir=root / "user_data" / "extracted",
                exe_suffix="",
            )
            ready, _ = launcher.check_ready_state(p)
            self.assertFalse(ready)

            p.assets_dir.mkdir(parents=True)
            p.bin_dir.mkdir(parents=True)
            (p.assets_dir / "rom_data.bin").write_bytes(b"\x00")
            (p.assets_dir / "gfx_4bpp.bin").write_bytes(b"\x00")
            p.runtime_bin.write_bytes(b"\x00")

            ready2, msg = launcher.check_ready_state(p)
            self.assertTrue(ready2)
            self.assertIn("PRONTO", msg)

            cmd = launcher.build_runtime_command(p, mode_3v3=True, fullscreen=True, training=True, air_dash_mode="8way")
            self.assertEqual(cmd[0], str(p.runtime_bin))
            self.assertIn("--3v3", cmd)
            self.assertIn("--fullscreen", cmd)
            self.assertIn("--training", cmd)
            self.assertIn("--air-dash", cmd)
            self.assertIn("8way", cmd)

    def test_safe_zip_extract_auto_key_and_zip_slip_rejection(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            base = Path(td)
            good_zip = base / "good.zip"
            with zipfile.ZipFile(good_zip, "w") as zf:
                zf.writestr("xmvsf/xvse.03", b"dummy")
                zf.writestr("xmvsf/keys/xmvsf.key", b"\x00" * 20)

            out_dir = base / "out_good"
            out_dir.mkdir()
            rom_dir = launcher.safe_extract_zip(good_zip, out_dir)
            self.assertEqual(rom_dir.name, "xmvsf")
            # Auto-detects .key even in nested subfolder inside zip!
            key = launcher.find_key_file(rom_dir)
            self.assertIsNotNone(key)
            assert key is not None
            self.assertEqual(key.name, "xmvsf.key")

            evil_zip = base / "evil.zip"
            with zipfile.ZipFile(evil_zip, "w") as zf:
                zf.writestr("../escape.txt", b"boom")
            out_evil = base / "out_evil"
            out_evil.mkdir()
            with self.assertRaises(ValueError):
                launcher.safe_extract_zip(evil_zip, out_evil)

    def test_clean_bug_report_sanitizes_paths(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            p = launcher.LauncherPaths(
                mode="source",
                root_dir=root,
                bin_dir=root / "build",
                assets_dir=root / "user_data" / "extracted",
                exe_suffix="",
            )
            p.assets_dir.mkdir(parents=True)
            p.config_ini.write_text("team_mode=3v3\nair_dash_mode=8way\n", encoding="utf-8")
            p.last_log.write_text(f"Loaded from {Path.home()}/secret\n[NativeStats] frames=100\n", encoding="utf-8")

            report = launcher.build_clean_bug_report(p)
            self.assertIn("air_dash_mode=8way", report)
            self.assertIn("[NativeStats] frames=100", report)
            self.assertNotIn(str(Path.home()), report)
            self.assertIn("~/secret", report)


if __name__ == "__main__":
    unittest.main()
