#!/usr/bin/env python3
"""Optional signed updates (firmware v11): the key pair, signing images, checking them.

  python3 tools/update_key.py new             # make a key pair (once); writes update_key.h
  python3 tools/update_key.py header          # write update_key.h again from the private key
  python3 tools/update_key.py status          # set up? do the private key and update_key.h match?
  python3 tools/update_key.py sign A.bin ...  # sign images in place (release.sh, build.sh --ota)
  python3 tools/update_key.py verify A.bin    # is this image signed with our key?

Run from the repo root. With firmware/heater_link/update_key.h present, builds accept only
updates signed with the matching private key (see heater_link/signing.h). Without it, nothing
changes: unsigned updates, as before.

The private key lives outside the repo: $UPDATE_SIGNING_KEY, or by default
~/.config/diesel-heater/update_signing_key.pem. BACK IT UP (a password manager will do): lose it
and boards can only be updated over USB again; leak it and someone else can sign firmware.
update_key.h holds only the public key (not secret), but is gitignored so each owner has their own.

Format: the ESP32 Arduino core's (tools/bin_signing.py): ECDSA P-256 over SHA-256, the DER
signature zero-padded to 512 bytes and appended to the image.

Needs Python's `cryptography` package; without it, this re-runs itself through `uv run --with
cryptography` (https://docs.astral.sh/uv/).
"""
import os
import pathlib
import shutil
import sys

try:
    from cryptography.exceptions import InvalidSignature
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
except ImportError:
    if os.environ.get("UPDATE_KEY_REEXEC") or not shutil.which("uv"):
        sys.exit("needs the Python package `cryptography` (pip install cryptography, or install uv)")
    os.environ["UPDATE_KEY_REEXEC"] = "1"
    os.execvp("uv", ["uv", "run", "--quiet", "--with", "cryptography", "python3", __file__, *sys.argv[1:]])

HERE = pathlib.Path(__file__).resolve().parents[1]
HEADER = HERE / "firmware" / "heater_link" / "update_key.h"
KEY = pathlib.Path(os.environ.get("UPDATE_SIGNING_KEY", pathlib.Path.home() / ".config" / "diesel-heater" / "update_signing_key.pem"))
SIG_SIZE = 512


def load_private():
    if not KEY.exists():
        sys.exit(f"no private key at {KEY} (set UPDATE_SIGNING_KEY, or run: update_key.py new)")
    key = serialization.load_pem_private_key(KEY.read_bytes(), password=None)
    if not isinstance(key, ec.EllipticCurvePrivateKey) or key.curve.name != "secp256r1":
        sys.exit(f"{KEY} isn't an ECDSA P-256 key")
    return key


def public_pem(key):
    return key.public_key().public_bytes(serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo)


def header_text(pem):
    data = pem + b"\x00"  # mbedtls's PEM parser wants the terminating NUL
    lines = ["// Public key for signed updates (tools/update_key.py; see signing.h). Not secret, but",
             "// gitignored: each owner makes their own. With this file present, the board installs only",
             "// images signed with the matching private key.",
             "#pragma once", "",
             "const uint8_t PUBLIC_KEY[] PROGMEM = {"]
    for i in range(0, len(data), 16):
        lines.append("  " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
    lines += ["};", f"const size_t PUBLIC_KEY_LEN = {len(data)};", ""]
    return "\n".join(lines)


def header_pem():
    """The PEM inside update_key.h, or None."""
    if not HEADER.exists():
        return None
    nums = []
    body = HEADER.read_text().split("{", 1)[1].split("}", 1)[0]
    for tok in body.replace("\n", " ").split(","):
        tok = tok.strip()
        if tok:
            nums.append(int(tok, 16))
    return bytes(nums).rstrip(b"\x00")


def cmd_new():
    if KEY.exists():
        sys.exit(f"{KEY} already exists: not replacing it (boards with its public key would refuse "
                 "every update signed with a new one). Use `header` to rewrite update_key.h from it.")
    KEY.parent.mkdir(parents=True, exist_ok=True)
    key = ec.generate_private_key(ec.SECP256R1())
    pem = key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption())
    fd = os.open(KEY, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, "wb") as f:
        f.write(pem)
    HEADER.write_text(header_text(public_pem(key)))
    print(f"private key: {KEY} (readable by you only)")
    print(f"public key:  {HEADER.relative_to(HERE)}")
    print("BACK UP the private key now (a password manager will do). Lose it and boards can only be")
    print("updated over USB; leak it and someone else can sign firmware for your boards.")
    print("Next: flash each board once over USB with a build that has update_key.h; from then on it")
    print("accepts only signed updates, and release.sh / build.sh --ota sign for you.")


def cmd_header():
    HEADER.write_text(header_text(public_pem(load_private())))
    print(f"wrote {HEADER.relative_to(HERE)} from {KEY}")


def cmd_status():
    hp = header_pem()
    if hp is None:
        print("signed updates: OFF (no firmware/heater_link/update_key.h): builds accept unsigned updates")
        if KEY.exists():
            print(f"  (a private key exists at {KEY}; `update_key.py header` would switch signing on)")
        return 0
    if not KEY.exists():
        print(f"signed updates: ON in builds, but no private key at {KEY}: can't sign. Releases would fail.")
        return 1
    if public_pem(load_private()) != hp:
        print("signed updates: ON, but update_key.h and the private key DON'T MATCH: boards would refuse")
        print("everything signed with it. Fix before releasing.")
        return 1
    print(f"signed updates: ON; private key {KEY} matches update_key.h")
    return 0


def split_signed(data):
    if len(data) <= SIG_SIZE:
        return None, None
    return data[:-SIG_SIZE], data[-SIG_SIZE:]


def is_signed_by(pub, data):
    body, pad = split_signed(data)
    if body is None or pad[0] != 0x30:  # a DER SEQUENCE starts with 0x30
        return False
    sig = pad[:2 + pad[1]] if pad[1] < 0x80 else pad
    try:
        pub.verify(sig, body, ec.ECDSA(hashes.SHA256()))
        return True
    except (InvalidSignature, ValueError):
        return False


def cmd_sign(files):
    if not files:
        sys.exit("sign: no images given")
    key = load_private()
    hp = header_pem()
    if hp is not None and public_pem(key) != hp:
        sys.exit("update_key.h and the private key don't match: boards built with this update_key.h "
                 "would refuse these images. Not signing.")
    pub = key.public_key()
    for f in map(pathlib.Path, files):
        data = f.read_bytes()
        if data[:1] != b"\xe9":
            sys.exit(f"{f}: not an ESP32 app image")
        if is_signed_by(pub, data):
            print(f"{f.name}: already signed")
            continue
        sig = key.sign(data, ec.ECDSA(hashes.SHA256()))
        f.write_bytes(data + sig + b"\x00" * (SIG_SIZE - len(sig)))
        if not is_signed_by(pub, f.read_bytes()):
            sys.exit(f"{f}: signature didn't verify after signing")
        print(f"{f.name}: signed")


def cmd_verify(files):
    hp = header_pem()
    pub = serialization.load_pem_public_key(hp) if hp else load_private().public_key()
    bad = 0
    for f in map(pathlib.Path, files):
        ok = is_signed_by(pub, f.read_bytes())
        print(f"{f.name}: {'signed with our key' if ok else 'NOT signed with our key'}")
        bad += not ok
    return 1 if bad else 0


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    cmd, rest = sys.argv[1], sys.argv[2:]
    if cmd == "new":
        cmd_new()
    elif cmd == "header":
        cmd_header()
    elif cmd == "status":
        sys.exit(cmd_status())
    elif cmd == "sign":
        cmd_sign(rest)
    elif cmd == "verify":
        sys.exit(cmd_verify(rest))
    else:
        sys.exit(__doc__)


main()
