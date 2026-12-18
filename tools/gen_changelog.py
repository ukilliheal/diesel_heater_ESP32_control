#!/usr/bin/env python3
"""Turns CHANGELOG.md into firmware/heater_link/changelog.h for the web page.

    tools/gen_changelog.py              write the header (build.sh runs this before each build)
    tools/gen_changelog.py --section N  print version N's changes (release notes), or fail
    tools/gen_changelog.py --check N    fail unless the newest version in the changelog is N

Only the version sections are kept: lines starting "## vN (date)" and their "- " lines.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
SRC = ROOT / "CHANGELOG.md"
OUT = ROOT / "firmware" / "heater_link" / "changelog.h"
HEAD = re.compile(r"^## v(\d+)\b")


def sections():
    """[(version, [lines])] in file order (newest first), each starting with its ## line."""
    out = []
    for line in SRC.read_text().splitlines():
        line = line.rstrip()
        m = HEAD.match(line)
        if m:
            out.append((int(m.group(1)), [line]))
        elif out and line.startswith("- "):
            out[-1][1].append(line)
    return out


def main():
    secs = sections()
    if not secs:
        sys.exit("CHANGELOG.md has no '## vN' sections")
    args = sys.argv[1:]
    if args[:1] == ["--section"]:
        want = int(args[1])
        for v, lines in secs:
            if v == want:
                print("\n".join(lines[1:]))
                return
        sys.exit(f"CHANGELOG.md has no section for v{want}")
    if args[:1] == ["--check"]:
        want = int(args[1])
        if secs[0][0] != want:
            sys.exit(f"CHANGELOG.md's newest section is v{secs[0][0]}, but FW_VERSION is {want}: add a '## v{want}' section")
        return
    text = "\n".join(line for _, lines in secs for line in lines)
    if ')CL"' in text:
        sys.exit("CHANGELOG.md contains ')CL\"', which would end the raw string")
    header = (
        "// Generated from CHANGELOG.md by tools/gen_changelog.py (build.sh runs it).\n"
        "// Don't edit: edit CHANGELOG.md. Served at /changelog for the page's \"What's new\".\n"
        "#pragma once\n\n"
        f'const char kChangelog[] PROGMEM = R"CL({text}\n)CL";\n'
    )
    if not OUT.exists() or OUT.read_text() != header:
        OUT.write_text(header)


if __name__ == "__main__":
    main()
