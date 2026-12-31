#!/usr/bin/env python3
"""
XMVSF: Hyper Reborn — Lightweight UDP Online Lobby & Matchmaking Server
Zero external dependencies (Python 3 stdlib only).

Features:
- Persistent Nickname -> player_id reservation with SHA-256 auth_token verification
  (prevents any other player from hijacking or duplicating a reserved nickname/ID).
- Real-time player presence list with country flag code, team mode (2v2/3v3),
  Arcade "Accept Challenges" flag, and live status.
- Arcade "Here Comes a New Challenger!" request / accept / decline routing.
- UDP Hole Punching match handoff: sends each peer's public (ip, port) simultaneously
  so both xmvsf_runtime instances connect directly via GGPO Rollback.
- Optional `--demo-bots` mode to populate international players for instant UI preview.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import socket
import struct
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Optional, Tuple


NICK_RE = re.compile(r"^[A-Z0-9_-]{3,14}$")
CC_RE = re.compile(r"^[A-Z]{2}$")
PID_RE = re.compile(r"^[0-9A-F]{16}$")

HEARTBEAT_TIMEOUT_SEC = 12.0


def hash_token(token: str) -> str:
    return hashlib.sha256(token.encode("utf-8")).hexdigest()


@dataclass
class OnlinePlayer:
    pid: str
    nick: str
    cc: str
    addr: Tuple[str, int]
    mode: int = 1        # 0 = 2v2, 1 = 3v3
    accept: int = 1      # 1 = accepting Arcade challenges
    status: int = 0      # 0 = Lobby/Free, 1 = Arcade (Accepting), 2 = In Match
    p2p_port: int = 0
    p2p_addr: Optional[Tuple[str, int]] = None  # Exact NAT-mapped public (ip, port) from P2P_PROBE
    last_seen: float = field(default_factory=time.monotonic)
    last_chat: float = 0.0
    match_id: int = 0
    is_bot: bool = False
    bot_ping: int = 0


class LobbyServer:
    def __init__(self, host: str, port: int, registry_path: Optional[Path] = None, demo_bots: bool = False) -> None:
        self.host = host
        self.port = port
        self.registry_path = registry_path
        self.nick_registry: Dict[str, Dict[str, str]] = {}  # lower(nick) -> {pid, token_hash, cc}
        self.pid_to_nick: Dict[str, str] = {}               # pid -> lower(nick)
        self.online: Dict[str, OnlinePlayer] = {}           # pid -> OnlinePlayer
        self.pending_challenges: Dict[str, Tuple[str, float, int]] = {}  # target_pid -> (from_pid, ts, delay)
        self.relay_rooms: Dict[int, dict] = {}              # match_id -> {peer0, peer1, last_seen}
        self.match_rooms: Dict[int, dict] = {}              # match_id -> {host_pid, guest_pid, p1/p2, mode, spectators, last_seen}
        self.next_match_id: int = 1
        self.sock: Optional[socket.socket] = None

        self._load_registry()
        if demo_bots:
            self._seed_demo_bots()

    def _load_registry(self) -> None:
        if not self.registry_path or not self.registry_path.exists():
            return
        try:
            data = json.loads(self.registry_path.read_text(encoding="utf-8"))
            nicks = data.get("nicknames", {})
            if isinstance(nicks, dict):
                for k, v in nicks.items():
                    if isinstance(v, dict) and "pid" in v and "token_hash" in v:
                        self.nick_registry[k.lower()] = {
                            "pid": str(v["pid"]),
                            "token_hash": str(v["token_hash"]),
                            "cc": str(v.get("cc", "XX")),
                        }
                        self.pid_to_nick[str(v["pid"])] = k.lower()
        except Exception:
            pass

    def _save_registry(self) -> None:
        if not self.registry_path:
            return
        self.registry_path.parent.mkdir(parents=True, exist_ok=True)
        payload = {"version": 1, "nicknames": self.nick_registry}
        tmp = self.registry_path.with_suffix(".tmp")
        tmp.write_text(json.dumps(payload, indent=2, sort_keys=True), encoding="utf-8")
        os.replace(tmp, self.registry_path)

    def _seed_demo_bots(self) -> None:
        bots = [
            ("B000000000000001", "RYU_BRASIL", "BR", 1, 1, 1, 22),
            ("B000000000000002", "DAIGO_JP",   "JP", 1, 1, 1, 148),
            ("B000000000000003", "JUSTIN_US",  "US", 1, 1, 0, 96),
            ("B000000000000004", "KEN_ARG",    "AR", 0, 1, 1, 44),
            ("B000000000000005", "CHUN_PT",    "PT", 1, 1, 2, 118),
        ]
        now = time.monotonic()
        for pid, nick, cc, mode, acc, st, ping in bots:
            self.online[pid] = OnlinePlayer(
                pid=pid, nick=nick, cc=cc, addr=("127.0.0.1", 0),
                mode=mode, accept=acc, status=st, last_seen=now, is_bot=True, bot_ping=ping,
            )

    def register_player(self, pid: str, token: str, nick: str, cc: str) -> Tuple[bool, str]:
        """Validates and reserves `nick` exclusively for `pid` + `token`."""
        pid = pid.upper()
        nick = nick.upper()
        cc = cc.upper() if CC_RE.match(cc.upper()) else "XX"
        if not PID_RE.match(pid):
            return False, "INVALID_PID"
        if not token or len(token) < 16:
            return False, "INVALID_TOKEN"
        if not NICK_RE.match(nick):
            return False, "INVALID_NICK"

        tok_h = hash_token(token)
        key = nick.lower()
        existing = self.nick_registry.get(key)
        if existing is not None:
            if existing["pid"] != pid or existing["token_hash"] != tok_h:
                return False, "NICK_IN_USE"
            existing["cc"] = cc
            self._save_registry()
            return True, "OK"

        # If this pid already had a different reserved nick, verify token and release old nick
        old_key = self.pid_to_nick.get(pid)
        if old_key and old_key in self.nick_registry:
            if self.nick_registry[old_key]["token_hash"] != tok_h:
                return False, "TOKEN_MISMATCH"
            del self.nick_registry[old_key]

        self.nick_registry[key] = {"pid": pid, "token_hash": tok_h, "cc": cc}
        self.pid_to_nick[pid] = key
        self._save_registry()
        return True, "OK"

    def _send(self, addr: Tuple[str, int], obj: dict) -> None:
        if not self.sock or addr[1] == 0:
            return
        raw = json.dumps(obj, separators=(",", ":")).encode("utf-8")
        if len(raw) <= 1200:
            try:
                self.sock.sendto(raw, addr)
            except OSError:
                pass

    def _prune_stale(self, now: float) -> None:
        stale = [
            pid for pid, pl in self.online.items()
            if not pl.is_bot and (now - pl.last_seen) > HEARTBEAT_TIMEOUT_SEC
        ]
        for pid in stale:
            del self.online[pid]
        stale_rooms = [
            mid for mid, rm in self.relay_rooms.items()
            if (now - rm["last_seen"]) > 1800.0
        ]
        for mid in stale_rooms:
            del self.relay_rooms[mid]
        stale_matches = [
            mid for mid, rm in self.match_rooms.items()
            if (now - rm["last_seen"]) > 1800.0
        ]
        for mid in stale_matches:
            del self.match_rooms[mid]

    def handle_spectator_packet(self, data: bytes, addr: Tuple[str, int]) -> bool:
        """Fast-path binary fan-out for Spectator streams:
        - b'XVSP' + match_id(u32 BE) + ... (confirmed FrameInput batches from Host)
        - b'XVSS' + match_id(u32 BE) + ... (mid-match zero-RLE FullMachineState chunks from Host)
        """
        if len(data) < 12 or data[:4] not in (b"XVSP", b"XVSS"):
            return False
        (match_id,) = struct.unpack(">I", data[4:8])
        room = self.match_rooms.get(match_id)
        if room is None:
            return False
        room["last_seen"] = time.monotonic()
        if self.sock is not None:
            for spec_addr in list(room["spectators"].values()):
                try:
                    self.sock.sendto(data, spec_addr)
                except OSError:
                    pass
        return True

    def _close_match_room(self, match_id: int) -> None:
        room = self.match_rooms.pop(match_id, None)
        if not room:
            return
        for spec_addr in list(room["spectators"].values()):
            self._send(spec_addr, {"t": "SPEC_END", "mid": match_id})

    def handle_relay_packet(self, data: bytes, addr: Tuple[str, int]) -> bool:
        """Fast-path binary UDP Relay for CGNAT / Symmetric NAT fallback.
        Header: b'XVRL' (4B) + match_id (u32 BE) + sender_role (u8: 0 or 1) + inner NetPacket.
        """
        if len(data) < 19 or data[:4] != b"XVRL":
            return False
        match_id, role = struct.unpack(">IB", data[4:9])
        if role not in (0, 1):
            return False
        room = self.relay_rooms.get(match_id)
        if room is None:
            return False
        room["last_seen"] = time.monotonic()
        room[f"peer{role}"] = addr
        other = room.get(f"peer{1 - role}")
        if other is not None and self.sock is not None:
            try:
                self.sock.sendto(data[9:], other)
            except OSError:
                pass
        return True

    def handle_message(self, msg: dict, addr: Tuple[str, int]) -> None:
        now = time.monotonic()
        self._prune_stale(now)
        mtype = str(msg.get("t", ""))

        if mtype == "REG":
            pid = str(msg.get("pid", "")).upper()
            tok = str(msg.get("tok", ""))
            nick = str(msg.get("nick", "")).upper()
            cc = str(msg.get("cc", "XX")).upper()
            ok, code = self.register_player(pid, tok, nick, cc)
            if not ok:
                self._send(addr, {"t": "ERR", "code": code})
                return
            self.online[pid] = OnlinePlayer(
                pid=pid,
                nick=nick,
                cc=cc if CC_RE.match(cc) else "XX",
                addr=addr,
                mode=int(msg.get("mode", 1)) & 1,
                accept=int(msg.get("accept", 1)) & 1,
                status=int(msg.get("status", 0)) & 3,
                p2p_port=int(msg.get("p2p_port", 0)) & 0xFFFF,
                last_seen=now,
            )
            self._send(addr, {
                "t": "OK",
                "pid": pid,
                "nick": nick,
                "cc": self.online[pid].cc,
                "pub_ip": addr[0],
                "pub_port": addr[1],
            })
            return

        if mtype == "P2P_PROBE":
            pid = str(msg.get("pid", "")).upper()
            if pid in self.online:
                self.online[pid].p2p_addr = addr
                self.online[pid].p2p_port = addr[1]
            self._send(addr, {"t": "P2P_OK", "pub_ip": addr[0], "pub_port": addr[1]})
            return

        if mtype == "LIST":
            pid = str(msg.get("pid", "")).upper()
            if pid in self.online:
                pl = self.online[pid]
                pl.addr = addr
                pl.mode = int(msg.get("mode", pl.mode)) & 1
                pl.accept = int(msg.get("accept", pl.accept)) & 1
                pl.status = int(msg.get("status", pl.status)) & 3
                pl.p2p_port = int(msg.get("p2p_port", pl.p2p_port)) & 0xFFFF
                pl.last_seen = now
                if pl.status != 2 and pl.match_id != 0:
                    old_mid = pl.match_id
                    pl.match_id = 0
                    self._close_match_room(old_mid)
            plist: List[dict] = []
            for p in self.online.values():
                if len(plist) >= 16:
                    break
                plist.append({
                    "pid": p.pid,
                    "nick": p.nick,
                    "cc": p.cc,
                    "mode": p.mode,
                    "accept": p.accept,
                    "status": p.status,
                    "mid": p.match_id,
                    "ping": p.bot_ping if p.is_bot else 18,
                })
            self._send(addr, {"t": "PLAYERS", "ts": int(msg.get("ts", 0)), "list": plist})
            return

        if mtype == "CHAT":
            pid = str(msg.get("pid", "")).upper()
            q = int(msg.get("q", -1))
            pl = self.online.get(pid)
            if not pl or q < 0 or q > 5:
                return
            if (now - pl.last_chat) < 1.5:
                return
            pl.last_chat = now
            pl.last_seen = now
            payload = {"t": "CHAT", "nick": pl.nick, "cc": pl.cc, "q": q}
            for other in self.online.values():
                if not other.is_bot:
                    self._send(other.addr, payload)
            return

        if mtype == "SPECTATE":
            pid = str(msg.get("pid", "")).upper()
            target_pid = str(msg.get("target_pid", "")).upper()
            spec = self.online.get(pid)
            target = self.online.get(target_pid)
            if not spec or not target or target.status != 2 or target.match_id == 0:
                self._send(addr, {"t": "ERR", "code": "NOT_IN_MATCH"})
                return
            room = self.match_rooms.get(target.match_id)
            if room is None:
                self._send(addr, {"t": "ERR", "code": "MATCH_NOT_FOUND"})
                return
            if len(room["spectators"]) >= 8 and pid not in room["spectators"]:
                self._send(addr, {"t": "ERR", "code": "SPEC_FULL"})
                return
            spec.addr = addr
            spec.last_seen = now
            room["spectators"][pid] = addr
            room["last_seen"] = now
            self._send(addr, {
                "t": "SPEC_START",
                "mid": target.match_id,
                "p1_nick": room["p1_nick"],
                "p1_cc": room["p1_cc"],
                "p2_nick": room["p2_nick"],
                "p2_cc": room["p2_cc"],
                "mode": room["mode"],
            })
            host = self.online.get(room["host_pid"])
            if host is not None:
                self._send(host.addr, {
                    "t": "SPEC_SYNC",
                    "mid": target.match_id,
                    "count": len(room["spectators"]),
                    "need_snap": 1,
                })
            return

        if mtype == "SPEC_LEAVE":
            pid = str(msg.get("pid", "")).upper()
            mid = int(msg.get("mid", 0))
            room = self.match_rooms.get(mid)
            if room is not None and pid in room["spectators"]:
                del room["spectators"][pid]
                host = self.online.get(room["host_pid"])
                if host is not None:
                    self._send(host.addr, {
                        "t": "SPEC_SYNC",
                        "mid": mid,
                        "count": len(room["spectators"]),
                        "need_snap": 0,
                    })
            return

        if mtype == "SPEC_NACK":
            mid = int(msg.get("mid", 0))
            room = self.match_rooms.get(mid)
            if room is None:
                return
            host = self.online.get(room["host_pid"])
            if host is not None:
                self._send(host.addr, {
                    "t": "SPEC_NACK",
                    "mid": mid,
                    "snap_frame": int(msg.get("snap_frame", 0)),
                    "chunks": list(msg.get("chunks", []))[:16],
                })
            return

        if mtype == "CHAL":
            from_pid = str(msg.get("pid", "")).upper()
            target_pid = str(msg.get("target_pid", "")).upper()
            delay = max(0, min(6, int(msg.get("delay", 2))))
            challenger = self.online.get(from_pid)
            target = self.online.get(target_pid)
            if not challenger or not target or from_pid == target_pid:
                self._send(addr, {"t": "ERR", "code": "TARGET_OFFLINE"})
                return
            if target.is_bot:
                self._send(addr, {"t": "ERR", "code": "DEMO_BOT"})
                return
            if target.status == 2 or target.accept == 0:
                self._send(addr, {"t": "ERR", "code": "TARGET_BUSY"})
                return
            self.pending_challenges[target_pid] = (from_pid, now, delay)
            self._send(target.addr, {
                "t": "INCOMING",
                "from_pid": challenger.pid,
                "from_nick": challenger.nick,
                "from_cc": challenger.cc,
                "mode": challenger.mode,
                "delay": delay,
            })
            self._send(addr, {"t": "CHAL_SENT", "target_nick": target.nick})
            return

        if mtype == "ACC":
            target_pid = str(msg.get("pid", "")).upper()
            from_pid = str(msg.get("from_pid", "")).upper()
            p2p_port = int(msg.get("p2p_port", 0)) & 0xFFFF
            pending = self.pending_challenges.pop(target_pid, None)
            target = self.online.get(target_pid)
            challenger = self.online.get(from_pid)
            if not pending or pending[0] != from_pid or not target or not challenger:
                self._send(addr, {"t": "ERR", "code": "CHAL_EXPIRED"})
                return
            if p2p_port > 0:
                target.p2p_port = p2p_port
            delay = pending[2]
            chal_ip, chal_port = challenger.p2p_addr if challenger.p2p_addr else (
                challenger.addr[0], challenger.p2p_port if challenger.p2p_port > 0 else challenger.addr[1]
            )
            tgt_ip, tgt_port = target.p2p_addr if target.p2p_addr else (
                target.addr[0], target.p2p_port if target.p2p_port > 0 else target.addr[1]
            )
            challenger.status = 2
            target.status = 2
            match_id = self.next_match_id
            self.next_match_id = (self.next_match_id + 1) & 0x7FFFFFFF
            if self.next_match_id == 0:
                self.next_match_id = 1
            challenger.match_id = match_id
            target.match_id = match_id
            self.relay_rooms[match_id] = {"peer0": None, "peer1": None, "last_seen": now}
            self.match_rooms[match_id] = {
                "host_pid": challenger.pid,
                "guest_pid": target.pid,
                "p1_nick": challenger.nick,
                "p1_cc": challenger.cc,
                "p2_nick": target.nick,
                "p2_cc": target.cc,
                "mode": challenger.mode,
                "spectators": {},
                "last_seen": now,
            }
            # Challenger = Host (role 0, P1), Accepter = Guest (role 1, P2)
            self._send(challenger.addr, {
                "t": "MATCH_START",
                "role": 0,
                "match_id": match_id,
                "peer_ip": tgt_ip,
                "peer_port": tgt_port,
                "peer_pid": target.pid,
                "peer_nick": target.nick,
                "peer_cc": target.cc,
                "delay": delay,
            })
            self._send(target.addr, {
                "t": "MATCH_START",
                "role": 1,
                "match_id": match_id,
                "peer_ip": chal_ip,
                "peer_port": chal_port,
                "peer_pid": challenger.pid,
                "peer_nick": challenger.nick,
                "peer_cc": challenger.cc,
                "delay": delay,
            })
            return

        if mtype == "DEC":
            target_pid = str(msg.get("pid", "")).upper()
            from_pid = str(msg.get("from_pid", "")).upper()
            self.pending_challenges.pop(target_pid, None)
            challenger = self.online.get(from_pid)
            target = self.online.get(target_pid)
            if challenger and target:
                self._send(challenger.addr, {"t": "CHAL_DECLINED", "by_nick": target.nick})

    def serve_forever(self) -> None:
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind((self.host, self.port))
        self.sock.settimeout(0.5)
        print(f"[XMVSF Lobby] Listening on UDP {self.host}:{self.port} (registered nicks: {len(self.nick_registry)})", flush=True)
        try:
            while True:
                try:
                    data, addr = self.sock.recvfrom(2048)
                except socket.timeout:
                    self._prune_stale(time.monotonic())
                    continue
                if data.startswith(b"XVRL"):
                    self.handle_relay_packet(data, addr)
                    continue
                if data.startswith(b"XVSP") or data.startswith(b"XVSS"):
                    self.handle_spectator_packet(data, addr)
                    continue
                try:
                    msg = json.loads(data.decode("utf-8"))
                    if isinstance(msg, dict):
                        self.handle_message(msg, addr)
                except Exception:
                    continue
        except KeyboardInterrupt:
            print("\n[XMVSF Lobby] Shutting down.")
        finally:
            self.sock.close()


def main() -> None:
    ap = argparse.ArgumentParser(description="XMVSF: Hyper Reborn UDP Lobby Server")
    ap.add_argument("--host", default="0.0.0.0", help="Bind IP (default 0.0.0.0)")
    ap.add_argument("--port", type=int, default=7777, help="UDP port (default 7777)")
    ap.add_argument("--registry", default="extracted/lobby_registry.json", help="Persistent nickname->ID JSON path")
    ap.add_argument("--demo-bots", action="store_true", help="Populate sample international players for UI preview")
    args = ap.parse_args()
    srv = LobbyServer(args.host, args.port, Path(args.registry), demo_bots=args.demo_bots)
    srv.serve_forever()


if __name__ == "__main__":
    main()
