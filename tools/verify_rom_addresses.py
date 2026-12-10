#!/usr/bin/env python3
"""Verifica os endereços M68k citados em ANALISE_BUGS_E_MELHORIAS.md contra a ROM
xmvsf Euro 961004 já extraída pelo xmvsf_extract.

Lê apenas os assets extraídos (nunca a ROM original):
  - <assets>/rom_opcodes.bin : visão de código (decriptada). Usada para instruções.
  - <assets>/rom_data.bin    : visão de dados (crua). Usada para tabelas e vetores.
  - <assets>/z80_prog.bin    : programa Z80 (opcional). Usado para a tabela de músicas.
  - <assets>/manifest.json   : manifesto gerado pelo extrator (opcional).

Uso:
  python tools/verify_rom_addresses.py --assets extracted [--json <arquivo.json>]

Saída: [OK] confirma o esperado, [FAIL] contradiz, [INFO] só mostra os bytes para
inspeção manual, [SKIP] falta o arquivo. Código de saída 1 se houver [FAIL].

Atenção: a saída contém bytes da ROM. Não commite o relatório (use extracted/, que é ignorado).
Só stdlib, sem dependências.
"""

import argparse
import json
import re
import sys
from pathlib import Path

M68K_SIZE = 0x380000

# DIVS.W <ea>,Dn: 1000 Dn 111 modo reg -> máscara 0xF1C0, valor 0x81C0.
DIVS_W_MASK = 0xF1C0
DIVS_W_VALUE = 0x81C0

CHECKS = [
    # --- BUG-06: RNG e VBlank ---------------------------------------------------
    {"id": "BUG06-divs", "bug": "BUG-06", "view": "code", "addr": 0x001614, "kind": "u16_mask",
     "expect": (DIVS_W_MASK, DIVS_W_VALUE), "note": "Deve ser DIVS.W <ea>,Dn (rotina de RNG)"},
    {"id": "BUG06-rng", "bug": "BUG-06", "view": "code", "addr": 0x001608, "kind": "dump", "n": 24,
     "note": "Início da rotina de RNG (conferir manualmente)"},
    {"id": "BUG06-hook", "bug": "BUG-06", "view": "code", "addr": 0x001618, "kind": "dump", "n": 8,
     "note": "Ponto pós-divs onde a análise propõe checar o IRQ"},
    {"id": "BUG06-vblank", "bug": "BUG-06", "view": "code", "addr": 0x00069A, "kind": "dump", "n": 16,
     "note": "Handler de VBlank"},
    {"id": "BUG06-irq2", "bug": "BUG-06", "view": "data", "addr": 0x68, "kind": "u32_eq",
     "expect": 0x00000538, "note": "Vetor de Level 2 IRQ (VBlank) deve apontar para 0x000538 (961004)"},

    # --- BUG-03 / BUG-04: caixas e frame data -----------------------------------
    {"id": "BUG03-pushtbl", "bug": "BUG-03", "view": "data", "addr": 0x08B022, "kind": "dump", "n": 32,
     "note": "Tabela de ponteiros de pushbox (box_addr = read32(0x08B022 + push_id*2) + char_id2*4)"},
    {"id": "BUG03-pushptr", "bug": "BUG-03", "view": "data", "addr": 0x08B022, "kind": "u32_in_rom",
     "note": "Primeiro ponteiro da tabela de pushbox deve apontar para dentro da ROM"},
    {"id": "BUG03-geom", "bug": "BUG-03", "view": "data", "addr": 0x356000, "kind": "dump", "n": 32,
     "note": "Tabela de geometria de caixas (kOffBoxGeomTbl, 8 bytes por caixa)"},
    {"id": "BUG04-anim", "bug": "BUG-04", "view": "data", "addr": 0x08A918, "kind": "dump", "n": 32,
     "note": "Tabela de animações (conferir manualmente)"},

    # --- BUG-02: câmera fallback ------------------------------------------------
    {"id": "BUG02-cam", "bug": "BUG-02", "view": "data", "addr": 0x01E7EC, "kind": "dump", "n": 32,
     "note": "Tabela de ponteiros de câmera por camada"},
    {"id": "BUG02-camtbl", "bug": "BUG-02", "view": "code", "addr": 0x002182, "kind": "eq_bytes",
     "expect": "00FF51C000FF51C000FF52C000FF524000FF5340",
     "note": "Tabela de câmera por estágio (5 ponteiros de 4 bytes, 961004)"},
    {"id": "BUG02-camptr", "bug": "BUG-02", "view": "data", "addr": 0x01E7EC, "kind": "dump", "n": 16,
     "note": "Ponteiro intermediário lido por MOVEA.L (0,A0),A0; não é a tabela de câmera"},

    # --- Seção 5: hooks de código ----------------------------------------------
    {"id": "HOOK-dmg-155A2", "bug": "SEC5", "view": "code", "addr": 0x0155A2, "kind": "eq_bytes",
     "expect": "9B6E0210", "note": "sub.w d5,0x210(a6): ponto de dano (anti-KO)"},
    {"id": "HOOK-dmg-15B6A", "bug": "SEC5", "view": "code", "addr": 0x015B6A, "kind": "eq_bytes",
     "expect": "9B6E0210", "note": "sub.w d5,0x210(a6): ponto de dano (anti-KO)"},
    {"id": "HOOK-culling-1ED6", "bug": "SEC5", "view": "code", "addr": 0x001ED6, "kind": "dump", "n": 12,
     "note": "Culling horizontal (Wide Play)"},
    {"id": "HOOK-culling-1F40", "bug": "SEC5", "view": "code", "addr": 0x001F40, "kind": "dump", "n": 12,
     "note": "Culling horizontal (Wide Play)"},
    {"id": "HOOK-wall-10806", "bug": "SEC5", "view": "code", "addr": 0x010806, "kind": "dump", "n": 12,
     "note": "Clamp de parede (Wide Play)"},
    {"id": "HOOK-camera-74488", "bug": "SEC5", "view": "code", "addr": 0x074488, "kind": "dump", "n": 12,
     "note": "Clamp de câmera por estágio (kCameraKept)"},
    {"id": "HOOK-timer-FB14", "bug": "SEC5", "view": "code", "addr": 0x00FB14, "kind": "dump", "n": 12,
     "note": "Decremento do timer do round"},
    {"id": "HOOK-framedata-C0D8", "bug": "SEC5", "view": "code", "addr": 0x00C0D8, "kind": "dump", "n": 12,
     "note": "Passo por frame de cada lutador"},
    {"id": "HOOK-stage-BAEA", "bug": "SEC5", "view": "code", "addr": 0x00BAEA, "kind": "dump", "n": 12,
     "note": "Pós-seleção de estágio"},
    {"id": "HOOK-char-B1E8", "bug": "SEC5", "view": "code", "addr": 0x00B1E8, "kind": "dump", "n": 12,
     "note": "Confirmação de personagem"},
    {"id": "HOOK-eeprom-0E26", "bug": "SEC5", "view": "code", "addr": 0x000E26, "kind": "dump", "n": 12,
     "note": "Retorno da leitura da EEPROM (Board Settings)"},
    {"id": "HOOK-title-75BF2", "bug": "SEC5", "view": "code", "addr": 0x075BF2, "kind": "dump", "n": 12,
     "note": "Tela de título (Straight to Title)"},

    # --- Seção 5.5: paletas e música -------------------------------------------
    {"id": "SEC55-pal", "bug": "SEC5", "view": "data", "addr": 0x1145A8, "kind": "dump", "n": 32,
     "note": "Tabela de paletas por variante (3 x 16 cores)"},
    {"id": "SEC55-z80", "bug": "SEC5", "view": "z80", "addr": 0x9006, "kind": "dump", "n": 32,
     "note": "Tabela de músicas do driver QSound (Z80)"},
]


def be16(buf, addr):
    return (buf[addr] << 8) | buf[addr + 1]


def be32(buf, addr):
    return (buf[addr] << 24) | (buf[addr + 1] << 16) | (buf[addr + 2] << 8) | buf[addr + 3]


def hexdump(buf, addr, n):
    return " ".join(f"{b:02X}" for b in buf[addr:addr + n])


def load(path):
    if not path.is_file():
        return None
    return path.read_bytes()


def run_check(check, views):
    result = {"id": check["id"], "bug": check["bug"], "addr": f"0x{check['addr']:06X}",
              "view": check["view"], "note": check["note"]}
    buf = views.get(check["view"])
    if buf is None:
        result.update(status="SKIP", detail=f"arquivo da visão '{check['view']}' não encontrado")
        return result
    addr = check["addr"]
    kind = check["kind"]
    if kind == "u32_eq" or kind == "u32_in_rom" or kind == "u16_mask" or kind == "eq_bytes":
        need = 4 if kind.startswith("u32") else (2 if kind == "u16_mask" else len(check["expect"]) // 2)
        if addr + need > len(buf):
            result.update(status="FAIL", detail="endereço fora do arquivo")
            return result
    if kind == "dump":
        result.update(status="INFO", detail=hexdump(buf, addr, check["n"]) if addr + check["n"] <= len(buf)
                      else "endereço fora do arquivo")
    elif kind == "eq_bytes":
        got = hexdump(buf, addr, len(check["expect"]) // 2).replace(" ", "")
        ok = got == check["expect"]
        result.update(status="OK" if ok else "FAIL", detail=f"esperado {check['expect']}, lido {got}")
    elif kind == "u16_mask":
        mask, value = check["expect"]
        word = be16(buf, addr)
        ok = (word & mask) == value
        result.update(status="OK" if ok else "FAIL", detail=f"lido 0x{word:04X}")
    elif kind == "u32_eq":
        val = be32(buf, addr)
        ok = val == check["expect"]
        result.update(status="OK" if ok else "FAIL", detail=f"esperado 0x{check['expect']:08X}, lido 0x{val:08X}")
    elif kind == "u32_in_rom":
        val = be32(buf, addr)
        ok = 0 < val < M68K_SIZE
        result.update(status="OK" if ok else "FAIL", detail=f"lido 0x{val:08X}")
    else:
        result.update(status="FAIL", detail=f"tipo de check desconhecido: {kind}")
    return result


def manifest_revision(assets):
    path = assets / "manifest.json"
    if not path.is_file():
        return {"id": "BUG08-revision", "bug": "BUG-08", "view": "manifest", "addr": "-",
                "status": "SKIP", "detail": "manifest.json não encontrado",
                "note": "Rótulo de revisão gravado pelo extrator"}
    text = path.read_text(encoding="utf-8", errors="replace")
    match = re.search(r'"revision"\s*:\s*"([^"]*)"', text)
    rev = match.group(1) if match else "(campo ausente)"
    return {"id": "BUG08-revision", "bug": "BUG-08", "view": "manifest", "addr": "-",
            "status": "INFO", "detail": f"revision no manifest.json = {rev}",
            "note": "Esperado Euro 961004 para a ROM do projeto; o extrator pode gravar rótulo antigo"}


def find_hex(buf, hex_pattern):
    needle = bytes.fromhex(hex_pattern)
    hits = []
    start = 0
    while True:
        idx = buf.find(needle, start)
        if idx < 0:
            return hits
        hits.append(idx)
        start = idx + 1


def main(argv=None):
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--assets", default="extracted", help="pasta com os assets extraídos")
    parser.add_argument("--json", dest="json_out", help="grava o relatório em JSON")
    parser.add_argument("--find", metavar="HEX", help="procura uma sequência de bytes em rom_opcodes.bin "
                        "(código) e em rom_data.bin (dados) e lista os endereços; ex.: --find 9B6E0210")
    args = parser.parse_args(argv)

    assets = Path(args.assets)
    views = {
        "code": load(assets / "rom_opcodes.bin"),
        "data": load(assets / "rom_data.bin"),
        "z80": load(assets / "z80_prog.bin"),
    }

    if args.find:
        for name in ("code", "data"):
            buf = views[name]
            if buf is None:
                print(f"[SKIP] visão '{name}' não encontrada")
                continue
            hits = find_hex(buf, args.find)
            listing = ", ".join(f"0x{h:06X}" for h in hits) or "nenhum"
            print(f"[{name}] {args.find.upper()}: {listing}")
        return 0
    for name, buf in views.items():
        if buf is not None and name != "z80" and len(buf) != M68K_SIZE:
            print(f"[WARN] {name}: tamanho {len(buf):#x}, esperado {M68K_SIZE:#x}", file=sys.stderr)

    results = [run_check(c, views) for c in CHECKS]
    results.append(manifest_revision(assets))

    for r in results:
        print(f"[{r['status']:<4}] {r['id']:<18} {r['bug']:<7} {r['addr']:<10} {r.get('detail', '')}")
        print(f"       {r['note']}")

    counts = {}
    for r in results:
        counts[r["status"]] = counts.get(r["status"], 0) + 1
    print("\nResumo: " + ", ".join(f"{k}={v}" for k, v in sorted(counts.items())))

    if args.json_out:
        Path(args.json_out).write_text(json.dumps(results, indent=2, ensure_ascii=False), encoding="utf-8")
        print(f"Relatório: {args.json_out}")

    return 1 if counts.get("FAIL", 0) else 0


if __name__ == "__main__":
    sys.exit(main())
