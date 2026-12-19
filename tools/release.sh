#!/usr/bin/env bash
# Build heater_link and publish it as a Gitea release that the boards install by themselves.
#
#   tools/release.sh              build the three release images, publish release heater-v<N>
#   DRY_RUN=1 tools/release.sh    build and check only, publish nothing
#
# Before: bump FW_VERSION in firmware/heater_link/version.h, commit, push. The release must
# match a pushed commit, and boards only install a higher version.
#
# Images: heater_link_listen.bin, heater_link_tap.bin, heater_link_mitm.bin for the original
# ESP32, and heater_link_<mode>_s3.bin for an ESP32-S3 Super Mini (each board fetches the one for
# its own mode and chip). They're built with --release: no home_config.h, so no Wi-Fi
# password or tokens inside; the script checks that before publishing.
#
# Login for publishing: GITEA_TOKEN (a token with repo write access) if set, otherwise the Gitea
# login git already uses for this remote (macOS keychain, via `git credential fill`). Neither is
# printed. Boards download anonymously.
set -euo pipefail

GITEA_URL="${GITEA_URL:-http://gitea.local:3000}"
GITEA_REPO="${GITEA_REPO:-your-user/diesel-heater}"
here="$(cd "$(dirname "$0")/.." && pwd)"   # the repo root
cd "$here"

version="$(sed -n 's/^#define FW_VERSION \([0-9][0-9]*\).*/\1/p' firmware/heater_link/version.h)"
[ -n "$version" ] || { echo "can't read FW_VERSION from firmware/heater_link/version.h" >&2; exit 1; }
tag="heater-v$version"
python3 -I tools/gen_changelog.py --check "$version"  # the changelog must describe this version

if [ -z "${DRY_RUN:-}" ]; then
  [ -z "$(git status --porcelain)" ] || { echo "uncommitted changes: commit them first" >&2; exit 1; }
  branch="$(git rev-parse --abbrev-ref HEAD)"
  git fetch -q origin "$branch"
  [ "$(git rev-parse HEAD)" = "$(git rev-parse "origin/$branch")" ] || {
    echo "HEAD isn't pushed to origin/$branch: push first so the release matches the code" >&2; exit 1; }
fi

out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
for mode in listen tap mitm; do
  flag=""; [ $mode = tap ] && flag=--tap; [ $mode = mitm ] && flag=--mitm
  n=0; [ $mode = tap ] && n=1; [ $mode = mitm ] && n=2
  echo "building $tag ($mode) ..."
  firmware/build.sh link $flag --release >/dev/null
  cp "firmware/heater_link/build-mode$n-release/heater_link.ino.bin" "$out/heater_link_$mode.bin"
  echo "building $tag ($mode, ESP32-S3) ..."
  firmware/build.sh link $flag --s3 --release >/dev/null
  cp "firmware/heater_link/build-mode$n-s3-release/heater_link.ino.bin" "$out/heater_link_${mode}_s3.bin"
done
python3 -I tools/check_no_secrets.py "$out"/heater_link_*.bin
# Signed updates (optional, signing.h): built with update_key.h, so boards accept only signed images.
if [ -f firmware/heater_link/update_key.h ]; then
  python3 tools/update_key.py status >/dev/null || { python3 tools/update_key.py status; exit 1; }
  python3 tools/update_key.py sign "$out"/heater_link_*.bin
  python3 tools/update_key.py verify "$out"/heater_link_*.bin >/dev/null
else
  echo "update signing not set up (no update_key.h): images unsigned"
fi
ls -l "$out"
[ -z "${DRY_RUN:-}" ] || { echo "dry run: nothing published"; exit 0; }

api="$GITEA_URL/api/v1/repos/$GITEA_REPO"
curl_auth=()
if [ -n "${GITEA_TOKEN:-}" ]; then
  curl_auth=(-H "Authorization: token $GITEA_TOKEN")
else
  host="${GITEA_URL#*://}"
  creds="$(printf 'protocol=%s\nhost=%s\n\n' "${GITEA_URL%%://*}" "$host" | git credential fill 2>/dev/null || true)"
  user="$(printf '%s\n' "$creds" | sed -n 's/^username=//p')"
  pass="$(printf '%s\n' "$creds" | sed -n 's/^password=//p')"
  [ -n "$user" ] && [ -n "$pass" ] || { echo "no Gitea login: set GITEA_TOKEN" >&2; exit 1; }
  curl_auth=(-u "$user:$pass")
fi

latest="$(curl -fsS "$api/releases?limit=50" | grep -o '"tag_name":"heater-v[0-9]*' | sed 's/.*heater-v//' | sort -n | tail -1 || true)"
if [ -n "$latest" ] && [ "$latest" -ge "$version" ]; then
  echo "latest release is heater-v$latest: bump FW_VERSION above it first" >&2; exit 1
fi

commit="$(git rev-parse --short HEAD)"
notes="$(python3 -I tools/gen_changelog.py --section "$version")"
payload="$(TAG="$tag" BRANCH="$branch" VERSION="$version" COMMIT="$commit" NOTES="$notes" python3 -I -c '
import json, os
body = os.environ["NOTES"] + "\n\nheater_link firmware v" + os.environ["VERSION"] + ", commit " + os.environ["COMMIT"] + \
  ". Each board installs the image for its mode (listen, tap, mitm) and chip (_s3 for ESP32-S3) while the heater is off."
print(json.dumps({"tag_name": os.environ["TAG"], "target_commitish": os.environ["BRANCH"],
                  "name": "Heater firmware " + os.environ["TAG"], "body": body, "draft": True}))')"
id="$(curl -fsS "${curl_auth[@]}" -H 'Content-Type: application/json' -d "$payload" \
  "$api/releases" | sed -n 's/^{"id":\([0-9][0-9]*\).*/\1/p')"
[ -n "$id" ] || { echo "release creation failed" >&2; exit 1; }
for f in "$out"/heater_link_*.bin; do
  name="$(basename "$f")"
  curl -fsS "${curl_auth[@]}" -F "attachment=@$f;filename=$name" "$api/releases/$id/assets?name=$name" >/dev/null
done
# Created as a draft (boards can't see it) and published only now, with every image attached: a
# board that checked between the two steps used to find the release without its image.
curl -fsS "${curl_auth[@]}" -X PATCH -H 'Content-Type: application/json' -d '{"draft":false}' \
  "$api/releases/$id" >/dev/null || {
  echo "images uploaded, but publishing the draft failed: publish $tag by hand on Gitea's Releases page" >&2; exit 1; }
echo "published $tag: $GITEA_URL/$GITEA_REPO/releases/tag/$tag"
