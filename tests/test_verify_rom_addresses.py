"""Testes da lógica de tools/verify_rom_addresses.py com assets sintéticos (sem ROM real)."""

import importlib.util
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("verify_rom_addresses", ROOT / "tools" / "verify_rom_addresses.py")
vra = importlib.util.module_from_spec(spec)
spec.loader.exec_module(vra)


def blank(size=vra.M68K_SIZE):
    return bytearray(size)


def put(buf, addr, data):
    buf[addr:addr + len(data)] = bytes(data)


def find(results, check_id):
    return next(r for r in results if r["id"] == check_id)


class VerifyRomAddressesTest(unittest.TestCase):
    def setUp(self):
        self.code = blank()
        self.data = blank()
        self.z80 = blank(0x10000)
        # DIVS.W D1,D0 = 0x81C1 em 0x001614 (bits 15-12 = 1000, bits 8-6 = 111 na forma <ea>)
        put(self.code, 0x001614, [0x81, 0xC1])
        # SUB.W D5,0x210(A6) = 9B6E 0210 em 0x0155A2
        put(self.code, 0x0155A2, [0x9B, 0x6E, 0x02, 0x10])
        put(self.code, 0x015B6A, [0x9B, 0x6E, 0x02, 0x10])
        # Vetor Level 2 IRQ (VBlank) = 0x00000538 na 961004
        put(self.data, 0x68, [0x00, 0x00, 0x05, 0x38])
        # Ponteiro válido em 0x08B022 e tabela de câmera por estágio em 0x002182
        put(self.data, 0x08B022, [0x00, 0x01, 0x23, 0x45])
        put(self.data, 0x01E7EC, [0x00, 0x02, 0x00, 0x00])
        put(self.code, 0x002182, [0x00, 0xFF, 0x51, 0xC0, 0x00, 0xFF, 0x51, 0xC0,
                                  0x00, 0xFF, 0x52, 0xC0, 0x00, 0xFF, 0x52, 0x40,
                                  0x00, 0xFF, 0x53, 0x40])

    def run_checks(self):
        views = {"code": bytes(self.code), "data": bytes(self.data), "z80": bytes(self.z80)}
        return [vra.run_check(c, views) for c in vra.CHECKS]

    def test_expected_bytes_are_ok(self):
        results = self.run_checks()
        self.assertEqual(find(results, "BUG06-divs")["status"], "OK")
        self.assertEqual(find(results, "HOOK-dmg-155A2")["status"], "OK")
        self.assertEqual(find(results, "BUG06-irq2")["status"], "OK")
        self.assertEqual(find(results, "BUG03-pushptr")["status"], "OK")
        self.assertEqual(find(results, "BUG02-camtbl")["status"], "OK")

    def test_wrong_opcode_is_fail(self):
        put(self.code, 0x001614, [0x4E, 0x71])  # NOP
        self.assertEqual(find(self.run_checks(), "BUG06-divs")["status"], "FAIL")

    def test_wrong_hook_bytes_is_fail(self):
        put(self.code, 0x0155A2, [0x4E, 0x71, 0x4E, 0x71])
        self.assertEqual(find(self.run_checks(), "HOOK-dmg-155A2")["status"], "FAIL")

    def test_wrong_irq_vector_is_fail(self):
        put(self.data, 0x68, [0x00, 0x00, 0x06, 0x9A])  # valor antigo da análise (961023)
        self.assertEqual(find(self.run_checks(), "BUG06-irq2")["status"], "FAIL")

    def test_camera_table_mismatch_is_fail(self):
        put(self.code, 0x002182, [0xFF, 0xFF, 0xFF, 0xFF])
        self.assertEqual(find(self.run_checks(), "BUG02-camtbl")["status"], "FAIL")

    def test_intermediate_pointer_table_is_info(self):
        self.assertEqual(find(self.run_checks(), "BUG02-camptr")["status"], "INFO")

    def test_dump_checks_are_info(self):
        self.assertEqual(find(self.run_checks(), "BUG03-geom")["status"], "INFO")

    def test_missing_view_is_skip(self):
        results = [vra.run_check(c, {"code": None, "data": None, "z80": None}) for c in vra.CHECKS]
        self.assertTrue(all(r["status"] == "SKIP" for r in results))

    def test_find_hex_lists_all_hits(self):
        buf = bytes([0x9B, 0x6E, 0x02, 0x10, 0x00, 0x9B, 0x6E, 0x02, 0x10])
        self.assertEqual(vra.find_hex(buf, "9B6E0210"), [0, 5])
        self.assertEqual(vra.find_hex(buf, "DEAD"), [])

    def test_main_exit_code_and_json(self):
        with tempfile.TemporaryDirectory() as tmp:
            assets = Path(tmp)
            (assets / "rom_opcodes.bin").write_bytes(bytes(self.code))
            (assets / "rom_data.bin").write_bytes(bytes(self.data))
            (assets / "z80_prog.bin").write_bytes(bytes(self.z80))
            (assets / "manifest.json").write_text('{"revision": "Euro 961023"}', encoding="utf-8")
            out = assets / "report.json"
            code = vra.main(["--assets", str(assets), "--json", str(out)])
            self.assertEqual(code, 0)
            self.assertTrue(out.is_file())

            put(self.code, 0x001614, [0x4E, 0x71])
            (assets / "rom_opcodes.bin").write_bytes(bytes(self.code))
            self.assertEqual(vra.main(["--assets", str(assets)]), 1)


if __name__ == "__main__":
    unittest.main()
