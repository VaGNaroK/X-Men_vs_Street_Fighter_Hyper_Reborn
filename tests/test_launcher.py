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
            self.assertFalse(launcher.has_extracted_assets(p))

            p.assets_dir.mkdir(parents=True)
            p.bin_dir.mkdir(parents=True)
            (p.assets_dir / "rom_data.bin").write_bytes(b"\x00")
            (p.assets_dir / "gfx_4bpp.bin").write_bytes(b"\x00")
            self.assertTrue(launcher.has_extracted_assets(p))
            p.runtime_bin.write_bytes(b"\x00")

            ready2, msg = launcher.check_ready_state(p)
            self.assertTrue(ready2)
            self.assertIn("PRONTO", msg)

            cmd = launcher.build_runtime_command(p, mode_3v3=True, fullscreen=True, training=True, air_dash_mode="8way")
            self.assertEqual(cmd[0], str(p.runtime_bin))
            self.assertIn("--3v3", cmd)
            self.assertNotIn("--2v2", cmd)
            self.assertIn("--fullscreen", cmd)
            self.assertIn("--training", cmd)
            self.assertIn("--air-dash", cmd)
            self.assertIn("8way", cmd)

            cmd_2v2 = launcher.build_runtime_command(p, mode_3v3=False)
            self.assertIn("--2v2", cmd_2v2)
            self.assertNotIn("--3v3", cmd_2v2)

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

    def test_runtime_seeds_loader_dedupes_sorts_and_normalizes(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            seeds_path = Path(td) / "runtime_new_seeds.txt"
            seeds_path.write_text(
                "# comment\r\n0000E2\r\n00013C\r\n0x0012aa\n0x000040\n0x0012AA\n00013D\ninvalid\n0x000000\n0x1FFFFFF\n0x0ABCDE\n",
                encoding="utf-8",
            )
            seeds = launcher.load_runtime_seeds(seeds_path)
            self.assertEqual(seeds, ["0x000040", "0x0000E2", "0x00013C", "0x0012AA", "0x0ABCDE"])

    def test_analyze_runtime_log_extracts_video_stats_and_errors(self) -> None:
        log_text = "\n".join([
            f"[Config] Loaded from {Path.home()}/xmvsf/xmvsf_config.ini",
            "[Video] Skipping OpenGL 3.3 Core: driver returned 1.1.0 (GDI Generic)",
            "[Video] OpenGL 3.0+ unavailable (GDI Generic) — falling back to SDL_Renderer (Direct3D/Software)",
            "[Video] SDL_Renderer fallback initialized (direct3d | accelerated)",
            "Error: audio device busy",
            "[NativeStats] frames=1200  native_calls=9500 (92.50%)  fallbacks=770 (3200 insns)  new_seeds=42",
        ])
        diag = launcher.analyze_runtime_log(log_text)
        self.assertIn("SDL_Renderer fallback initialized", str(diag["video_backend"]))
        self.assertEqual(len(diag["video_fallbacks"]), 2)
        self.assertIn("frames=1200", str(diag["native_stats"]))
        self.assertTrue(any("Error: audio device busy" in e for e in diag["errors"]))
        self.assertNotIn(str(Path.home()), str(diag["tail"]))

    def test_prepare_github_report_bundle_inline_and_large_seeds(self) -> None:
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
            p.last_log.write_text(
                "[Video] OpenGL 3.3 Core initialized (3.3.0 | TestGPU)\n"
                "[NativeStats] frames=500  native_calls=4000 (99.10%)  fallbacks=36 (120 insns)  new_seeds=3\n",
                encoding="utf-8",
            )
            p.seeds_file.write_text("0x001000\n0x002000\n0x003000\n", encoding="utf-8")

            # Small seed count (offline / upload_paste=False): inlined directly, no attachment required
            b_small = launcher.prepare_github_report_bundle(
                p,
                report_kind="bug",
                extra_notes="Teste com Wolverine 3v3",
                include_seeds=True,
                last_exit_code=0,
                save_to_disk=True,
                upload_paste=False,
            )
            self.assertEqual(b_small.seeds_count, 3)
            self.assertFalse(b_small.needs_seed_attachment)
            self.assertEqual(b_small.labels, "bug,seeds")
            self.assertIn("0x002000", b_small.full_markdown)
            self.assertIn("OpenGL 3.3 Core initialized", b_small.full_markdown)
            self.assertIn("Ultimo Exit Code do Runtime:** `0`", b_small.full_markdown)
            self.assertIsNotNone(b_small.saved_report_path)
            assert b_small.saved_report_path is not None
            self.assertTrue(b_small.saved_report_path.is_file())
            self.assertLessEqual(len(b_small.url_body), launcher.MAX_GITHUB_URL_BODY_CHARS + 50)

            # Large seed count + long log + large 70-line INI WITH paste service:
            # Paste links MUST stay near the top of url_body and NEVER get truncated!
            p.config_ini.write_text(
                "team_mode=3v3\nair_dash_mode=8way\n" + "\n".join(f"p1_key_btn{i}=KP{i}" for i in range(60)) + "\n",
                encoding="utf-8",
            )
            many_seeds = "\n".join(f"0x{0x010000 + i * 2:06X}" for i in range(400))
            p.seeds_file.write_text(many_seeds + "\n", encoding="utf-8")
            p.last_log.write_text(
                "\n".join(f"[Line {i}] ok" for i in range(80)) + "\n",
                encoding="utf-8",
            )
            p.flight_log.write_text(
                "=== XMVSF Gameplay Flight Recorder ===\n"
                "[F000100] [INPUT] P1: R+LB\n"
                "[F000200] [FREEZE] SUPER_FREEZE_STUCK (180 frames)\n",
                encoding="utf-8",
            )
            uploaded: list[tuple[str, str]] = []

            def fake_uploader(content: str, title: str) -> str:
                uploaded.append((title, content))
                if "seeds" in title:
                    return "https://dpaste.com/TESTSEEDS"
                if "flight" in title:
                    return "https://dpaste.com/TESTFLIGHT"
                return "https://dpaste.com/TESTLOG99"

            b_paste = launcher.prepare_github_report_bundle(
                p,
                report_kind="bug",
                include_seeds=True,
                save_to_disk=True,
                upload_paste=True,
                paste_uploader=fake_uploader,
            )
            self.assertEqual(len(uploaded), 3)
            self.assertEqual(b_paste.seeds_count, 400)
            self.assertEqual(b_paste.seeds_paste_url, "https://dpaste.com/TESTSEEDS")
            self.assertEqual(b_paste.log_paste_url, "https://dpaste.com/TESTLOG99")
            self.assertEqual(b_paste.flight_paste_url, "https://dpaste.com/TESTFLIGHT")
            self.assertFalse(b_paste.needs_seed_attachment)
            self.assertIn("https://dpaste.com/TESTSEEDS", b_paste.url_body)
            self.assertIn("https://dpaste.com/TESTSEEDS.txt", b_paste.url_body)
            self.assertIn("https://dpaste.com/TESTLOG99", b_paste.url_body)
            self.assertIn("https://dpaste.com/TESTFLIGHT", b_paste.url_body)
            self.assertIn("SUPER_FREEZE_STUCK", b_paste.url_body)
            self.assertNotIn("0x010100", b_paste.url_body)  # Does NOT bloat GitHub Issue with raw hex dump
            self.assertLessEqual(len(b_paste.url_body), launcher.MAX_GITHUB_URL_BODY_CHARS + 50)

            # Large seed count when offline (paste uploader returns None): graceful attachment fallback
            b_offline = launcher.prepare_github_report_bundle(
                p,
                report_kind="bug",
                include_seeds=True,
                save_to_disk=True,
                upload_paste=True,
                paste_uploader=lambda _c, _t: None,
            )
            self.assertTrue(b_offline.needs_seed_attachment)
            self.assertIsNone(b_offline.seeds_paste_url)
            self.assertLessEqual(len(b_offline.url_body), launcher.MAX_GITHUB_URL_BODY_CHARS + 50)
            self.assertIn("runtime_new_seeds.txt", b_offline.url_body)

    def test_online_lobby_nickname_reservation_and_launcher_flags(self) -> None:
        import xmvsf_lobby_server as lobby_mod

        with tempfile.TemporaryDirectory() as td:
            reg_path = Path(td) / "lobby_registry.json"
            srv = lobby_mod.LobbyServer("127.0.0.1", 0, registry_path=reg_path, demo_bots=True)

            pid1 = "A7F391C24B08E21D"
            tok1 = "0123456789ABCDEF0123456789ABCDEF"
            pid2 = "BBBBCCCCDDDDEEEE"
            tok2 = "FEDCBA9876543210FEDCBA9876543210"

            # First registration reserves VAGNAROK for pid1 + tok1
            ok, code = srv.register_player(pid1, tok1, "VAGNAROK", "BR")
            self.assertTrue(ok)
            self.assertEqual(code, "OK")

            # Same owner re-login succeeds
            ok2, _ = srv.register_player(pid1, tok1, "vagnarok", "BR")
            self.assertTrue(ok2)

            # Different player_id trying to steal the same nickname MUST be rejected!
            ok_imp, code_imp = srv.register_player(pid2, tok2, "VAGNAROK", "US")
            self.assertFalse(ok_imp)
            self.assertEqual(code_imp, "NICK_IN_USE")

            # Wrong auth_token with same player_id MUST be rejected!
            ok_badtok, code_badtok = srv.register_player(pid1, tok2, "VAGNAROK", "BR")
            self.assertFalse(ok_badtok)
            self.assertEqual(code_badtok, "NICK_IN_USE")

            # Owner can rename safely, freeing old nick
            ok_ren, _ = srv.register_player(pid1, tok1, "VAGNA_PRO", "BR")
            self.assertTrue(ok_ren)
            ok_now_free, _ = srv.register_player(pid2, tok2, "VAGNAROK", "US")
            self.assertTrue(ok_now_free)

            # Launcher builds online CLI flags cleanly
            p = launcher.LauncherPaths(
                mode="source",
                root_dir=Path(td),
                bin_dir=Path(td) / "build",
                assets_dir=Path(td) / "extracted",
                exe_suffix="",
            )
            cmd = launcher.build_runtime_command(
                p,
                mode_3v3=True,
                nickname="vagnarok",
                country="br",
                lobby_addr="127.0.0.1:7777",
                accept_challenges=True,
            )
            self.assertIn("--nick", cmd)
            self.assertIn("VAGNAROK", cmd)
            self.assertIn("--country", cmd)
            self.assertIn("BR", cmd)
            self.assertIn("--lobby", cmd)
            self.assertIn("127.0.0.1:7777", cmd)
            self.assertIn("--accept-challenges", cmd)
            self.assertIn("--delay", cmd)
            self.assertIn("auto", cmd)

    def test_lobby_cgnat_udp_relay_forwarding(self) -> None:
        import struct
        import xmvsf_lobby_server as lobby_mod

        class FakeSock:
            def __init__(self) -> None:
                self.sent: list[tuple[bytes, tuple[str, int]]] = []

            def sendto(self, data: bytes, addr: tuple[str, int]) -> int:
                self.sent.append((data, addr))
                return len(data)

        srv = lobby_mod.LobbyServer("127.0.0.1", 0, registry_path=None, demo_bots=False)
        fake = FakeSock()
        srv.sock = fake  # type: ignore[assignment]
        srv.relay_rooms[42] = {"peer0": None, "peer1": None, "last_seen": 9999999.0}

        inner_p0 = b"XVNP" + b"\x01\x04\x00\x00\x00\x01\x00\x00\x00\x00"
        inner_p1 = b"XVNP" + b"\x01\x05\x00\x00\x00\x01\x00\x00\x00\x00"
        pkt0 = b"XVRL" + struct.pack(">IB", 42, 0) + inner_p0
        pkt1 = b"XVRL" + struct.pack(">IB", 42, 1) + inner_p1

        # First packet registers peer0 endpoint; nothing forwarded yet
        self.assertTrue(srv.handle_relay_packet(pkt0, ("10.0.0.1", 50001)))
        self.assertEqual(len(fake.sent), 0)

        # Peer1 packet registers peer1 and forwards raw inner NetPacket to peer0!
        self.assertTrue(srv.handle_relay_packet(pkt1, ("10.0.0.2", 50002)))
        self.assertEqual(len(fake.sent), 1)
        self.assertEqual(fake.sent[0], (inner_p1, ("10.0.0.1", 50001)))

        # Peer0 next packet forwards raw inner NetPacket to peer1!
        self.assertTrue(srv.handle_relay_packet(pkt0, ("10.0.0.1", 50001)))
        self.assertEqual(len(fake.sent), 2)
        self.assertEqual(fake.sent[1], (inner_p0, ("10.0.0.2", 50002)))

    def test_persistent_user_profile_dir_and_legacy_fallback(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            legacy_assets = root / "alpha14" / "extracted"
            legacy_assets.mkdir(parents=True)
            profile_cfg = root / "appdata"
            paths = launcher.LauncherPaths(
                mode="windows_portable",
                root_dir=root / "alpha14",
                bin_dir=root / "alpha14",
                assets_dir=legacy_assets,
                exe_suffix=".exe",
            )

            # Windows resolves to %APPDATA%/xmvsf-hyper-reborn
            win_prof = launcher._default_user_profile_dir({"APPDATA": str(profile_cfg)}, is_windows=True)
            self.assertEqual(win_prof, profile_cfg / "xmvsf-hyper-reborn")

            # Linux resolves to $XDG_CONFIG_HOME/xmvsf-hyper-reborn
            lin_prof = launcher._default_user_profile_dir({"XDG_CONFIG_HOME": str(profile_cfg)}, is_windows=False)
            self.assertEqual(lin_prof, profile_cfg / "xmvsf-hyper-reborn")

            # Before migration, resolve_identity_file falls back to legacy assets_dir
            legacy_id = legacy_assets / "xmvsf_identity.ini"
            legacy_id.write_text("nickname=KALLEW\n", encoding="utf-8")
            resolved_before = launcher.resolve_identity_file(
                paths, env={"APPDATA": str(profile_cfg)}, is_windows=True
            )
            self.assertEqual(resolved_before, legacy_id)

            # Once migrated to persistent profile dir, primary path always wins even across new versions
            primary_id = win_prof / "xmvsf_identity.ini"
            primary_id.parent.mkdir(parents=True, exist_ok=True)
            primary_id.write_text("nickname=KALLEW\n", encoding="utf-8")
            resolved_after = launcher.resolve_identity_file(
                paths, env={"APPDATA": str(profile_cfg)}, is_windows=True
            )
            self.assertEqual(resolved_after, primary_id)

    def test_build_runtime_command_with_replay_flag(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            paths = launcher.LauncherPaths(
                mode="source",
                root_dir=root,
                bin_dir=root / "build",
                assets_dir=root / "extracted",
                exe_suffix="",
            )
            cmd = launcher.build_runtime_command(
                paths,
                mode_3v3=True,
                replay_path="/tmp/match_01.xvsrep",
            )
            self.assertIn("--replay", cmd)
            idx = cmd.index("--replay")
            self.assertEqual(cmd[idx + 1], "/tmp/match_01.xvsrep")

    def test_lobby_server_quick_chat_and_spectator_fanout(self) -> None:
        import json
        import struct
        import xmvsf_lobby_server as lobby_mod

        class FakeSock:
            def __init__(self) -> None:
                self.sent: list[tuple[bytes, tuple[str, int]]] = []

            def sendto(self, data: bytes, addr: tuple[str, int]) -> int:
                self.sent.append((data, addr))
                return len(data)

        srv = lobby_mod.LobbyServer("127.0.0.1", 0, None, demo_bots=False)
        fake = FakeSock()
        srv.sock = fake  # type: ignore[assignment]

        p1 = ("0000000000000001", "A" * 32, "VAGNAROK", "BR", ("10.0.0.1", 5001))
        p2 = ("0000000000000002", "B" * 32, "KALLEW",   "BR", ("10.0.0.2", 5002))
        sp = ("0000000000000003", "C" * 32, "WATCHER",  "JP", ("10.0.0.3", 5003))
        for pid, tok, nick, cc, addr in (p1, p2, sp):
            srv.handle_message({"t": "REG", "pid": pid, "tok": tok, "nick": nick, "cc": cc}, addr)
        fake.sent.clear()

        # Quick Chat broadcasts to all online players and rate-limits rapid repeats
        srv.handle_message({"t": "CHAT", "pid": p1[0], "q": 0}, p1[4])
        self.assertEqual(len(fake.sent), 3)
        msg0 = json.loads(fake.sent[0][0].decode("utf-8"))
        self.assertEqual(msg0["t"], "CHAT")
        self.assertEqual(msg0["nick"], "VAGNAROK")
        self.assertEqual(msg0["q"], 0)
        fake.sent.clear()
        srv.handle_message({"t": "CHAT", "pid": p1[0], "q": 1}, p1[4])
        self.assertEqual(len(fake.sent), 0)  # Rate-limited!

        # Start a match between P1 and P2, then P3 joins as Spectator
        srv.handle_message({"t": "CHAL", "pid": p1[0], "target_pid": p2[0], "delay": 2}, p1[4])
        srv.handle_message({"t": "ACC", "pid": p2[0], "from_pid": p1[0], "p2p_port": 6002}, p2[4])
        mid = srv.online[p1[0]].match_id
        self.assertGreater(mid, 0)
        fake.sent.clear()

        srv.handle_message({"t": "SPECTATE", "pid": sp[0], "target_pid": p1[0]}, sp[4])
        self.assertEqual(len(fake.sent), 2)  # SPEC_START to spectator + SPEC_SYNC(need_snap=1) to host
        spec_start = json.loads(fake.sent[0][0].decode("utf-8"))
        host_sync = json.loads(fake.sent[1][0].decode("utf-8"))
        self.assertEqual(spec_start["t"], "SPEC_START")
        self.assertEqual(spec_start["mid"], mid)
        self.assertEqual(host_sync["t"], "SPEC_SYNC")
        self.assertEqual(host_sync["need_snap"], 1)
        fake.sent.clear()

        # Binary XVSP & XVSS fan-out from Host -> Spectator
        xvsp = b"XVSP" + struct.pack(">IIB", mid, 0, 1) + b"\x01\x00\x02\x00"
        xvss = b"XVSS" + struct.pack(">IIHHI", mid, 120, 0, 1, 100) + b"\xAA\xBB"
        self.assertTrue(srv.handle_spectator_packet(xvsp, p1[4]))
        self.assertTrue(srv.handle_spectator_packet(xvss, p1[4]))
        self.assertEqual(len(fake.sent), 2)
        self.assertEqual(fake.sent[0], (xvsp, sp[4]))
        self.assertEqual(fake.sent[1], (xvss, sp[4]))

    def test_update_check_backup_restore_and_shortcut(self) -> None:
        import json
        import zipfile

        # 1. Semver comparison & GitHub Release update checker (mocked offline)
        self.assertLess(
            launcher.parse_semver_tuple("0.2.0-alpha.18"),
            launcher.parse_semver_tuple("v0.2.0-alpha.19"),
        )
        self.assertLess(
            launcher.parse_semver_tuple("0.2.0-alpha.19"),
            launcher.parse_semver_tuple("v0.3.0-beta.1"),
        )
        fake_json = json.dumps([
            {"tag_name": "v0.3.0-beta.1", "name": "Beta 1", "html_url": "https://example.com/b1", "draft": False},
            {"tag_name": "v0.2.0-alpha.18", "name": "Alpha 18", "html_url": "https://example.com/a18", "draft": False},
        ])
        upd = launcher.check_latest_github_release("0.2.0-alpha.18", fetcher=lambda _u, _t: fake_json)
        self.assertIsNotNone(upd)
        assert upd is not None
        self.assertEqual(upd.tag, "v0.3.0-beta.1")
        self.assertIsNone(launcher.check_latest_github_release("0.3.0-beta.1", fetcher=lambda _u, _t: fake_json))

        # 2. Clean-Room Backup & Restore (must NEVER export ROMs/.key, must restore whitelisted files)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            assets = root / "extracted"
            prof = root / "profile"
            assets.mkdir()
            prof.mkdir()
            (assets / "xmvsf_config.ini").write_text("team_mode=3v3\n", encoding="utf-8")
            (assets / "xmvsf_custom_palettes.ini").write_text("[0x00:C4]\n", encoding="utf-8")
            (assets / "rom_data.bin").write_bytes(b"PROPRIETARY_ROM_NEVER_EXPORT")
            (assets / "xmvsf.key").write_bytes(b"0" * 20)
            (prof / "xmvsf_identity.ini").write_text("nickname=VAGNAROK\n", encoding="utf-8")

            paths = launcher.LauncherPaths(
                mode="source", root_dir=root, bin_dir=root / "build", assets_dir=assets, exe_suffix=""
            )
            bzip = root / "backup.zip"
            exported = launcher.export_user_backup_zip(paths, bzip, profile_dir=prof)
            self.assertIn("assets/xmvsf_config.ini", exported)
            self.assertIn("assets/xmvsf_custom_palettes.ini", exported)
            self.assertIn("profile/xmvsf_identity.ini", exported)
            with zipfile.ZipFile(bzip, "r") as zf:
                names = zf.namelist()
                self.assertFalse(any("rom_data" in n or ".key" in n for n in names))

            # Restore into clean directories
            assets2 = root / "extracted2"
            prof2 = root / "profile2"
            paths2 = launcher.LauncherPaths(
                mode="source", root_dir=root, bin_dir=root / "build", assets_dir=assets2, exe_suffix=""
            )
            restored = launcher.restore_user_backup_zip(paths2, bzip, profile_dir=prof2)
            self.assertEqual(len(restored), 3)
            self.assertEqual((assets2 / "xmvsf_config.ini").read_text(encoding="utf-8"), "team_mode=3v3\n")
            self.assertEqual((prof2 / "xmvsf_identity.ini").read_text(encoding="utf-8"), "nickname=VAGNAROK\n")

            # 3. Official PNG Icon + Linux .desktop shortcut generation
            apps_d = root / "apps"
            icons_d = root / "icons"
            desk = launcher.install_desktop_shortcut(
                paths, apps_dir=apps_d, icons_dir=icons_d, is_windows=False
            )
            self.assertTrue(desk.is_file())
            self.assertIn("X-Men vs. Street Fighter: Hyper Reborn", desk.read_text(encoding="utf-8"))
            icon_p = icons_d / "xmvsf-hyper-reborn.png"
            self.assertTrue(icon_p.is_file())
            self.assertTrue(icon_p.read_bytes().startswith(b"\x89PNG\r\n\x1a\n"))


if __name__ == "__main__":
    unittest.main()
