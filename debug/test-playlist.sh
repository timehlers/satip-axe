#!/bin/sh
# Run with the path to a native BusyBox built with CONFIG_HTTPD.
set -eu
cd "$(dirname "$0")/.."
bb=$(realpath "$1")
tmp=$(mktemp -d)
export bb tmp
run() { "$bb" ash "$tmp/service" "$@"; }
trap 'run stop; rm -rf "$tmp"' EXIT
sed -e 's@^state=.*@state=$tmp@' -e 's@^src=.*@src=$tmp/list@' \
    -e '/^bb=/d' -e 's/\$2:80"/$2:38120"/' rootfs/sbin/axe-playlist > "$tmp/service"
start() { run start 127.0.0.1 http://127.0.0.1/playlist; }
get() { curl --noproxy '*' -fs --max-time 2 "http://127.0.0.1:38120/$1"; }
if start; then exit 1; fi
echo '#EXTM3U' > "$tmp/list"
if start; then exit 1; fi
printf '#EXTM3U\r\nhttp://example.org/channel\r\n' > "$tmp/config"
ln -s config "$tmp/list.link"
mv "$tmp/list.link" "$tmp/list"
if start; then exit 1; fi
rm "$tmp/list"
cp "$tmp/config" "$tmp/list"
run start 127.0.0.1 http://example.org/playlist
test ! -e "$tmp/http.pid"
start
echo changed > "$tmp/list"
get playlist | cmp - "$tmp/config"
if get config || get ''; then exit 1; fi
run stop
test "$(run status)" = 'playlist: inactive'
if get playlist; then exit 1; fi
echo 'PASS isolated playlist HTTP, snapshot and stop'
