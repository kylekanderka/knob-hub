#!/bin/sh
# Rebuild the Windows esptool runtime embedded in KnobHub.exe.
# Requires network. Does not embed Wi-Fi credentials.
set -e
ROOT=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
PY=${PY:-python3}
WORKDIR=${TMPDIR:-/tmp}/knob-hub-runtime
rm -rf "$WORKDIR"
mkdir -p "$WORKDIR/wheels" "$WORKDIR/rt"
curl -fsSL -o "$WORKDIR/python-embed.zip" https://www.python.org/ftp/python/3.12.8/python-3.12.8-embed-amd64.zip
unzip -q "$WORKDIR/python-embed.zip" -d "$WORKDIR/rt"
pth=$(ls "$WORKDIR/rt"/python*._pth)
printf '%s\n' python312.zip . site-packages 'import site' > "$pth"
"$PY" -m pip download -d "$WORKDIR/wheels" esptool==5.7.0
"$PY" -m pip download -d "$WORKDIR/wheels" --only-binary=:all: --platform win_amd64 --python-version 312 --implementation cp --abi cp312 cryptography cffi pyyaml websockets
rm -f "$WORKDIR"/wheels/*manylinux* "$WORKDIR"/wheels/*macosx*
mkdir -p "$WORKDIR/rt/site-packages"
for w in "$WORKDIR"/wheels/*.whl; do
  unzip -q -o "$w" -d "$WORKDIR/rt/site-packages"
done
mkdir -p "$WORKDIR/src"
tar -xzf "$WORKDIR"/wheels/esptool-5.7.0.tar.gz -C "$WORKDIR/src"
cp -a "$WORKDIR"/src/esptool-5.7.0/esptool "$WORKDIR/rt/site-packages/"
rm -rf "$WORKDIR"/rt/site-packages/*.dist-info
(
  cd "$WORKDIR/rt"
  zip -qr "$ROOT/runtime.zip" .
)
echo "wrote $ROOT/runtime.zip"
echo "GOOS=windows GOARCH=amd64 CGO_ENABLED=0 go build -tags bundle -o KnobHub.exe"
