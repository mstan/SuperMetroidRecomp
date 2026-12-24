"""rom_identity.txt: the region a refusal names is the dump's own, both of its
regions (a player with a US cartridge must not be sent looking for another
ROM), and naming it changes nothing the build matches by.

    py -3 tests/rom_identity_test.py <snesrecomp>
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def main(argv):
    engine = Path(argv[1]) if len(argv) > 1 else ROOT / "snesrecomp"
    sys.path.insert(0, str(engine / "tools"))
    from rom_identity import parse
    identity = parse(ROOT / "rom_identity.txt")
    dump = re.match(r"(.*?) \(([^)]*)\)", identity["rom_file"])
    assert dump and dump.group(1) == identity["display_name"], identity["rom_file"]
    assert identity["region"] == dump.group(2) == "Japan, USA", identity["region"]
    assert identity["game_id"] == "supermetroid-jpn"     # what mod packages target
    assert identity["expected_crc32"] == "d63ed5f8"
    assert identity["expected_sha256"] == "12b77c4bc9c1832cee8881244659065ee1d84c70c3d29e6eaf92e6798cc2ca72"
    print("ok: rom identity")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
