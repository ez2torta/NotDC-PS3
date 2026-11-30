#!/usr/bin/env python3
"""Build the NotDC AW kit for an Atomiswave game from your own ROM set.

NotDC AW cannot read the encrypted MAME zip. This tool does the conversion on a PC:

    kofxi.zip (MAME set)  ->  verify  ->  decrypt  ->  <out>/aw/<game>/roms/*.dec
                                                   +   <out>/discs/<game>.aw

Then copy <out>/aw and <out>/discs into /dev_hdd0/data/NotDC-AW/ on the PS3.

Needs Python 3.7+ and nothing else. It does not download anything, does not
include any ROM, and does not modify the input files.

    python3 tools/aw/aw_kit.py kofxi.zip -o kit
    python3 tools/aw/aw_kit.py roms/            -o kit      (folder with the 8 files)
    python3 tools/aw/aw_kit.py kofxi.zip --check             (verify only)
    python3 tools/aw/aw_kit.py --verify-kit kit               (verify an existing kit)

Supported games: see GAMES below (today only KOF XI, MAME set "kofxi").

The cipher is the Atomiswave cartridge cipher, ported from Flycast
(awcartridge.cpp), which took it from MAME. BSD-3-Clause, original code by
Olivier Galibert and Andreas Naive.
"""

import argparse
import hashlib
import os
import sys
import zipfile
import zlib
from array import array
from collections import namedtuple

# name, byte offset of the chip in the cartridge address space, size, CRC32 of the
# encrypted file, SHA-256 of the decrypted file.
Chip = namedtuple("Chip", "name offset size crc32 dec_sha256")

# A known, working variant of a chip: (crc32 of the encrypted file, sha256 of the decrypted file, label).
Variant = namedtuple("Variant", "crc32 dec_sha256 label")

Game = namedtuple("Game", "id title key fmem1 chips variants")

KOFXI_CHIPS = (
    Chip("ax3201p01.fmem1", 0x00000000, 0x0800000, 0x6DBDD71B,
         "6374d8cf90ff81c6c93475b1a24a27fa1e1be6460ba21337bd4f182de5cc9657"),
    Chip("ax3201m01.mrom1", 0x02000000, 0x2000000, 0x7F9D6AF9,
         "b01f6c9aa008857e8ec61d3946e3381f6d061d76f5981b202daff834f531abbc"),
    Chip("ax3202m01.mrom2", 0x04000000, 0x2000000, 0x1AE40AFA,
         "e35fa0be1be86bae932d8c97e035e27b9940dd9e7305284666e167d1f1ad7abd"),
    Chip("ax3203m01.mrom3", 0x06000000, 0x2000000, 0x8C5E3BFD,
         "a757f2673f36da7ee1b5a9ab5437d4e998b6b4108811df5f7cf958bd29a11696"),
    Chip("ax3204m01.mrom4", 0x0A000000, 0x2000000, 0xBA97F80C,
         "0e0d7dd02d1582faf277f9446197b9f748145aec3f783d061d3d65a4e41dc03f"),
    Chip("ax3205m01.mrom5", 0x0C000000, 0x2000000, 0x3C747067,
         "aea526fb086e863674908e6a2cc16d61b537f71395f8203ebd5ef210584b698e"),
    Chip("ax3206m01.mrom6", 0x0E000000, 0x2000000, 0xCB81E5F5,
         "8564eefe87826b31fb5c683daeadca9664f356e9ea21bfd3c2cec34d026d7497"),
    Chip("ax3207m01.mrom7", 0x12000000, 0x2000000, 0x164F6329,
         "12f4d36453fb73acb80bdc9dedf8a7bdb113ec449c8605d50c786ed09e1e1f92"),
)

# Other known dumps of a chip, by chip name. They are accepted with a warning.
KOFXI_VARIANTS = {
    "ax3201p01.fmem1": Variant(
        0x4C8AB03C, "e45be83c83f53444bfad6acb63c64265a32cc624f00cb3236f4101846cae2559",
        "community 'bilinear' fmem1 (modified program, not the original dump)"),
}

GAMES = {
    "kofxi": Game("kofxi", "THE KING OF FIGHTERS XI", 0xD3, "ax3201p01.fmem1", KOFXI_CHIPS, KOFXI_VARIANTS),
}

# ---------------------------------------------------------------------------
# Atomiswave cartridge cipher (decrypt only)
# ---------------------------------------------------------------------------

_PERMUTATION = (
    (14, 1, 11, 15, 7, 3, 8, 13, 0, 4, 2, 12, 6, 10, 5, 9),
    (8, 10, 1, 3, 7, 4, 11, 2, 5, 15, 6, 0, 12, 13, 9, 14),
    (4, 5, 9, 6, 1, 13, 7, 11, 10, 0, 14, 12, 8, 15, 2, 3),
    (12, 7, 11, 2, 0, 5, 15, 6, 1, 8, 14, 4, 9, 13, 3, 10),
)

_SBOXES = (
    ((11, 8, 6, 25, 2, 7, 23, 28, 5, 10, 21, 20, 1, 26, 17, 19, 14, 27, 22, 30, 15, 4, 9, 24, 31, 3, 16, 12, 0, 18, 29, 13),
     (13, 5, 9, 6, 4, 2, 11, 10, 12, 0, 8, 1, 3, 14, 15, 7),
     (1, 13, 11, 3, 8, 7, 9, 10, 12, 15, 4, 14, 0, 5, 6, 2),
     (3, 0, 5, 6, 2, 4, 1, 7)),
    ((9, 15, 28, 7, 13, 24, 2, 23, 21, 1, 22, 16, 18, 8, 17, 31, 27, 6, 30, 12, 4, 20, 5, 19, 0, 25, 3, 29, 10, 14, 11, 26),
     (5, 2, 13, 11, 8, 6, 12, 1, 4, 3, 0, 10, 14, 15, 7, 9),
     (11, 6, 10, 0, 12, 1, 8, 14, 2, 9, 13, 3, 7, 4, 15, 5),
     (1, 5, 6, 2, 4, 7, 3, 0)),
    ((17, 25, 29, 27, 5, 11, 10, 21, 2, 8, 13, 0, 30, 3, 14, 16, 22, 1, 7, 15, 31, 18, 4, 20, 9, 19, 26, 24, 23, 28, 12, 6),
     (15, 3, 2, 11, 7, 14, 6, 12, 1, 13, 0, 8, 9, 4, 10, 5),
     (6, 12, 5, 7, 4, 8, 2, 3, 1, 14, 13, 11, 9, 10, 0, 15),
     (5, 1, 0, 3, 4, 6, 2, 7)),
    ((7, 21, 9, 20, 10, 28, 31, 11, 16, 15, 14, 30, 27, 23, 5, 25, 0, 22, 24, 2, 6, 17, 3, 18, 4, 12, 13, 19, 26, 1, 29, 8),
     (10, 6, 5, 1, 13, 0, 9, 2, 15, 14, 7, 11, 8, 3, 12, 4),
     (8, 6, 15, 13, 2, 7, 1, 3, 11, 0, 14, 10, 4, 5, 12, 9),
     (6, 5, 4, 1, 0, 2, 3, 7)),
)

_XOR = (0x0000, 0x0000, 0x97CF, 0x4BE3, 0x2255, 0x8DD6, 0x0000, 0xC6A2,
        0xA1E8, 0xB3BF, 0x3B1A, 0x547A, 0x0000, 0x935F, 0x0000, 0x0000)

_ADDR_SWAP = (13, 5, 2, 14, 10, 9, 4, 15, 11, 6, 1, 12, 8, 7, 3, 0)


def _bitswap16(val, vec):
    out = 0
    for i in range(16):
        out |= ((val >> vec[i]) & 1) << (15 - i)
    return out


class Cipher:
    """Decrypts a chip image. The cipher depends on the word address, with a
    period of 65536 words (128 KB), so three 64K-entry tables are enough."""

    def __init__(self, key):
        pbox = _PERMUTATION[(key >> 6) & 3]
        s0, s1, s2, s3 = _SBOXES[(key >> 4) & 3]
        xor_val = _XOR[key & 0xF]
        text_vec = [pbox[15 - i] for i in range(16)]
        self.text = [_bitswap16(v, text_vec) for v in range(65536)]
        self.addr = [_bitswap16(a, _ADDR_SWAP) for a in range(65536)]
        # final stage (S-boxes + xor) as one table indexed by `aux`
        self.fin = array("H", (
            ((s3[a >> 13] << 13) | (s2[(a >> 9) & 15] << 9) | (s1[(a >> 5) & 15] << 5) | s0[a & 31]) ^ xor_val
            for a in range(65536)))

    def decrypt(self, data, base_byte_offset):
        """data: encrypted bytes (little-endian words). Returns decrypted bytes."""
        if len(data) & 1:
            raise ValueError("odd chip size")
        words = array("H")
        words.frombytes(data)
        if sys.byteorder == "big":
            words.byteswap()
        n = len(words)
        text, addr, fin = self.text, self.addr, self.fin
        out = array("H")
        start = (base_byte_offset // 2) & 0xFFFF
        step = 1 << 16
        pos = 0
        while pos < n:
            end = min(n, pos + step - ((start + pos) & 0xFFFF))
            a0 = (start + pos) & 0xFFFF
            seg = words[pos:end]
            ad = addr[a0:a0 + (end - pos)]
            out.extend([fin[text[w] ^ a] for w, a in zip(seg, ad)])
            pos = end
        if sys.byteorder == "big":
            out.byteswap()
        return out.tobytes()


# ---------------------------------------------------------------------------
# Input / output
# ---------------------------------------------------------------------------

def crc32(data):
    return zlib.crc32(data) & 0xFFFFFFFF


def read_chip(src, name):
    """Return the bytes of a chip from a zip or a folder, or None."""
    if isinstance(src, zipfile.ZipFile):
        for info in src.infolist():
            if os.path.basename(info.filename) == name:
                return src.read(info)
        return None
    path = os.path.join(src, name)
    if not os.path.isfile(path):
        return None
    with open(path, "rb") as f:
        return f.read()


def open_source(path):
    if os.path.isdir(path):
        return path
    if zipfile.is_zipfile(path):
        return zipfile.ZipFile(path)
    raise SystemExit("not a zip or a folder: %s" % path)


def detect_game(src, forced):
    if forced:
        return GAMES[forced]
    for game in GAMES.values():
        if read_chip(src, game.fmem1) is not None:
            return game
    names = ", ".join(sorted(GAMES))
    raise SystemExit("no supported game found in the input (supported: %s). "
                     "Is this the MAME set with the original file names?" % names)


def fail(msg):
    print("error: " + msg, file=sys.stderr)
    return 1


def convert(src_path, out_dir, game_id, ps3_root, check_only):
    src = open_source(src_path)
    game = detect_game(src, game_id)
    print("game: %s (%s)" % (game.title, game.id))

    # 1. read and verify every chip before doing any slow work
    chips = []
    bad = False
    for chip in game.chips:
        data = read_chip(src, chip.name)
        if data is None:
            print("  %-18s MISSING" % chip.name)
            bad = True
            continue
        problems = []
        note = ""
        want_sha = chip.dec_sha256
        if len(data) != chip.size:
            problems.append("size %d, expected %d" % (len(data), chip.size))
        elif crc32(data) != chip.crc32:
            var = game.variants.get(chip.name)
            if var and crc32(data) == var.crc32:
                note = " (WARNING: %s)" % var.label
                want_sha = var.dec_sha256
            else:
                problems.append("CRC32 %08x, expected %08x" % (crc32(data), chip.crc32))
        print("  %-18s %s%s" % (chip.name, "OK" if not problems else "BAD (" + "; ".join(problems) + ")", note))
        bad = bad or bool(problems)
        chips.append((chip._replace(dec_sha256=want_sha), data))
    if bad:
        return fail("the set does not match the original %s dump. Use the unmodified MAME set "
                    "(see the CRC32 in the list above)." % game.id)
    if check_only:
        print("input OK")
        return 0

    # 2. decrypt
    roms = os.path.join(out_dir, "aw", game.id, "roms")
    os.makedirs(roms, exist_ok=True)
    cipher = Cipher(game.key)
    for chip, data in chips:
        sys.stdout.write("  decrypting %-18s " % chip.name)
        sys.stdout.flush()
        dec = cipher.decrypt(data, chip.offset)
        if hashlib.sha256(dec).hexdigest() != chip.dec_sha256:
            print("FAILED")
            return fail("%s decrypted to unexpected data" % chip.name)
        with open(os.path.join(roms, chip.name + ".dec"), "wb") as f:
            f.write(dec)
        print("OK")
    if isinstance(src, zipfile.ZipFile):
        src.close()

    # 3. descriptor
    root = ps3_root.rstrip("/")
    discs = os.path.join(out_dir, "discs")
    os.makedirs(discs, exist_ok=True)
    desc = os.path.join(discs, game.id + ".aw")
    with open(desc, "w", newline="\n") as f:
        f.write("# %s Atomiswave (packed)\n"
                "mode=packed\n"
                "title=%s\n"
                "fmem1=%s/aw/%s/roms/%s.dec\n"
                "rom_dir=%s/aw/%s/roms\n"
                "flash=%s/aw/%s/aw_flash.bin\n"
                % (game.title, game.title, root, game.id, game.fmem1, root, game.id, root, game.id))
    print("wrote " + desc)
    print("")
    print("Copy these two folders to the PS3:")
    print("  %s  ->  %s/aw/" % (os.path.join(out_dir, "aw", game.id), root))
    print("  %s  ->  %s/discs/" % (desc, root))
    return 0


def verify_kit(kit_dir):
    bad = False
    found = False
    for game in GAMES.values():
        roms = os.path.join(kit_dir, "aw", game.id, "roms")
        if not os.path.isdir(roms):
            continue
        found = True
        print("game: %s" % game.id)
        for chip in game.chips:
            path = os.path.join(roms, chip.name + ".dec")
            if not os.path.isfile(path):
                print("  %-18s MISSING" % (chip.name + ".dec"))
                bad = True
                continue
            h = hashlib.sha256()
            with open(path, "rb") as f:
                for block in iter(lambda: f.read(1 << 20), b""):
                    h.update(block)
            ok = h.hexdigest() == chip.dec_sha256
            print("  %-18s %s" % (chip.name + ".dec", "OK" if ok else "BAD"))
            bad = bad or not ok
    if not found:
        return fail("no kit found under %s/aw/" % kit_dir)
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser(description="Build the NotDC AW kit from your own Atomiswave ROM set.")
    ap.add_argument("input", nargs="?", help="MAME zip, or a folder with the unzipped chips")
    ap.add_argument("-o", "--out", default="notdc_aw_kit", help="output folder (default: notdc_aw_kit)")
    ap.add_argument("-g", "--game", choices=sorted(GAMES), help="force the game (default: detect)")
    ap.add_argument("--ps3-root", default="/dev_hdd0/data/NotDC-AW",
                    help="data folder on the PS3, written into the .aw descriptor")
    ap.add_argument("--check", action="store_true", help="only verify the input, write nothing")
    ap.add_argument("--verify-kit", metavar="KIT", help="verify an existing kit folder and exit")
    args = ap.parse_args()

    if args.verify_kit:
        return verify_kit(args.verify_kit)
    if not args.input:
        ap.error("input is required")
    return convert(args.input, args.out, args.game, args.ps3_root, args.check)


if __name__ == "__main__":
    sys.exit(main())
