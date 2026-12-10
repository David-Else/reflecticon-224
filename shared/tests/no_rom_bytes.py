#!/usr/bin/env python3
"""Fail if a machine's folder holds anything that looks like ROM bytes: a binary file, a hex string
longer than a SHA-256 (64 digits), a run of 32 or more byte literals (0x00-0xff), a run of 64 or more
small integers (0-255), or a base64-like run of 200+ characters. The plugins hold only sizes, hashes,
short hash prefixes and repair masks.

    python3 shared/tests/no_rom_bytes.py [folder ...]

Run from the repository root. With no folders: every kit machine's folder (one with core/ and
plugin/), ensoniq/ (the cores the DP/4 and DP/2 share), shared/ and web/. Only files git tracks are
read, so build output does not count. Runs on every pull request (.github/workflows/checks.yml).
"""
import hashlib
import os
import re
import subprocess
import sys

# Files that trip a rule and are not ROM bytes, each with the reason. Keep it short: a new entry is a
# claim someone has to be able to check.
ALLOW = {
    "dn780/core/ic44_hypothesis.bin": "our own inferred table for the undumped IC44 (dn780/core/SOURCE.md), not a dump",
    "shared/chips/z80/z80.h": "the vendored Z80 core's flag lookup table (floooh, zlib licence)",
    "ensoniq/cpu6303/hd6303.hpp": "the 6303 core's cycles per opcode, from MAME's m6801 core (BSD-3)",
    "dppro/core/musashi/m68kcpu.c": "Musashi's shift and rotate masks (Karl Stenerud, MIT licence)",
    "dppro/core/musashi/softfloat/softfloat-macros": "SoftFloat's leading-zero count table (John R. Hauser, its own licence)",
}

# The panel fonts (shared/fonts) are binary: one passes when its SHA1 is in shared/fonts/README.md's table, next to
# the URL it was downloaded from.
FONTS = "shared/fonts/"


def listed_font(path):
    if not (path.startswith(FONTS) and path.endswith(".ttf")):
        return False
    readme = open(FONTS + "README.md", encoding="utf-8").read()
    return hashlib.sha1(open(path, "rb").read()).hexdigest() in readme


LONG_HEX = re.compile(r"[0-9a-fA-F]{65,}")
BYTE_RUN = re.compile(r"(?:\b0x[0-9a-fA-F]{1,2}\b\s*,\s*){32,}")
INT_RUN = re.compile(r"(?:\b(?:25[0-5]|2[0-4]\d|1?\d?\d)\b\s*,\s*){64,}")
BASE64 = re.compile(r"[A-Za-z0-9+/]{200,}")


def check(path):
    data = open(path, "rb").read()
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError:
        return "not text (%d bytes)" % len(data)
    if "\0" in text:
        return "binary (%d bytes)" % len(data)
    for name, rx in (("a hex string over 64 digits", LONG_HEX), ("32+ byte literals in a row", BYTE_RUN),
                     ("64+ small integers in a row", INT_RUN), ("a base64-like run", BASE64)):
        m = rx.search(text)
        if m:
            line = text.count("\n", 0, m.start()) + 1
            return "%s at line %d" % (name, line)
    return None


def machines():
    return sorted(d for d in os.listdir(".") if os.path.isdir(os.path.join(d, "core")) and os.path.isdir(os.path.join(d, "plugin")))


def main():
    roots = sys.argv[1:] or machines() + ["ensoniq", "shared", "web"]
    bad = 0
    used = set()
    for root in roots:
        tracked = subprocess.run(["git", "ls-files", "-z", "--", root], capture_output=True, check=True).stdout
        for p in filter(None, tracked.decode().split("\0")):
            if not os.path.isfile(p):
                continue
            why = check(p)
            if why and listed_font(p):
                print("%s: %s; allowed: a font listed with its source and SHA1 in %sREADME.md" % (p, why, FONTS))
            elif why and p in ALLOW:
                used.add(p)
                print("%s: %s; allowed: %s" % (p, why, ALLOW[p]))
            elif why:
                print("%s: %s" % (p, why))
                bad += 1
    for p in sorted(set(ALLOW) - used):
        if any(p == r or p.startswith(r.rstrip("/") + "/") for r in roots):
            print("%s: on the allow list but trips no rule now: take it off" % p)
            bad += 1
    print("%s: %s" % (", ".join(roots), "%d file(s) look like ROM bytes" % bad if bad else "no ROM bytes"))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
