#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/../.."
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
app="$dir/usr/lib/bloodym"
mkdir -p "$app/bin"
sed "s|^FEED = .*|FEED = \"file://$dir/latest.json\"|" linux/bloodym-update >"$app/bin/bloodym-update"
chmod +x "$app/bin/bloodym-update"
echo 1.0.9 >"$app/version"

both='{"name":"Bloodym-amd64.deb"},{"name":"Bloodym-arm64.deb"}'
announce() { printf '{"tag_name":"%s","assets":[%s]}' "$1" "$2" >"$dir/latest.json"; }
expect() {
  local got
  got="$("$app/bin/bloodym-update" check 2>"$dir/why" || true)"
  [ "$got" = "$1" ] || { echo "$2: said '$got', not '$1'"; exit 1; }
  [ -n "$got" ] || [ "$(wc -l <"$dir/why")" = 1 ] || { echo "$2: not refused in one line"; exit 1; }
}

expect "" "no feed"
announce v1.0.10 "$both"
expect "manual 1.0.10" "newer version"
announce v1.1 "$both"
expect "manual 1.1" "shorter version"
announce v1.0.9 "$both"
expect none "same version"
announce v1.0.3 "$both"
expect none "older version"
announce v1.0.10 '{"name":"Bloodym.dmg"}'
expect none "a release without a package"
touch "$dir/AppRun"
announce v1.0.10 "$both"
expect none "an AppImage offered only a .deb"
announce v1.0.10 '{"name":"Bloodym-amd64.AppImage"},{"name":"Bloodym-arm64.AppImage"}'
expect "manual 1.0.10" "newer AppImage"
rm "$dir/AppRun"
expect none "a .deb offered only an AppImage"
announce 'v1.0.10 x' "$both"
expect "" "odd version"
echo '[]' >"$dir/latest.json"
expect "" "odd feed"
announce v1.0.10 "$both"
rm "$app/version"
expect "" "own version unknown"

printf '#!/bin/sh\necho "$1" >"%s/opened"\nexec sleep 8\n' "$dir" >"$app/bin/xdg-open"
chmod +x "$app/bin/xdg-open"
start=$SECONDS
[ -z "$(PATH="$app/bin:$PATH" "$app/bin/bloodym-update" page)" ]
[ $((SECONDS - start)) -lt 5 ] || { echo "page: waited for the browser"; exit 1; }
for _ in $(seq 50); do [ -s "$dir/opened" ] && break; sleep 0.1; done
[ "$(cat "$dir/opened")" = https://github.com/gusquadri/bloodym/releases/latest ]
echo "checked linux update notice: versions, missing packages, broken feeds and the release page"
