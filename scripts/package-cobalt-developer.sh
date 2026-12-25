#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Package the installed loader and core together for a webOS OSE Developer Mode device.
set -euo pipefail
loader=$(realpath "${1:?usage: package-cobalt-developer.sh LOADER_DIR CORE_DIR [VERSION]}")
core=$(realpath "${2:?expected the directory containing manifest.json and lib/libcobalt.so}")
version=${3:-1.0.1}
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
assets=$(realpath "$(dirname "$0")/../app")
id=com.sample.youtube.cobalt
machine() { LC_ALL=C readelf -h "$1" | awk -F: '/Machine:/ {print $2}'; }
cpu=$(machine "$loader/loader_app")
[[ $cpu = "$(machine "$core/lib/libcobalt.so")" && $cpu = "$(machine "$loader/native_target/crashpad_handler")" ]] || {
    echo "Mismatched Cobalt binaries" >&2
    exit 1
}
case "$cpu" in
  *AArch64*) arch=aarch64 ;;
  *X86-64*) arch=x86_64 ;;
  *) echo "Unsupported machine $cpu" >&2; exit 1 ;;
esac
output="$PWD/${id}_${version}_${arch}.ipk"
stage=$(mktemp -d "$PWD/.cobalt-ipk.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
cd "$stage"
app=usr/palm/applications/$id
package=usr/palm/packages/$id
mkdir -p "$app/native_target" "$app/app" "$package"
install -m 755 "$loader/loader_app" "$app/"
install -m 755 "$loader/native_target/crashpad_handler" "$app/native_target/"
cp -R "$loader/fonts" "$app/"
cp -R "$core" "$app/app/cobalt"
install -m 644 "$assets/youtube-cobalt-icon.png" "$app/icon.png"
python3 - "$assets/youtube-cobalt-appinfo.json" "$id" "$version" "$app" "$package" <<'PY'
import json
from pathlib import Path
import sys
source, app_id, version, app, package = sys.argv[1:]
metadata = json.loads(Path(source).read_text())
metadata.update(id=app_id, main='loader_app', version=version)
(Path(app) / 'appinfo.json').write_text(json.dumps(metadata, indent=2))
(Path(package) / 'packageinfo.json').write_text(json.dumps(dict(id=app_id, app=app_id, version=version)))
PY
printf '2.0\n' > debian-binary
cat > control <<CONTROL
Package: $id
Version: $version
Section: misc
Priority: optional
Architecture: $arch
Installed-Size: $(du -sk usr | cut -f1)
Maintainer: webOS OSE
Description: YouTube (Cobalt)
webOS-Package-Format-Version: 2
CONTROL
tar --owner=0 --group=0 -czf control.tar.gz control
tar --owner=0 --group=0 -cf - usr | gzip -1 > data.tar.gz
ar rcs app.ipk debian-binary control.tar.gz data.tar.gz
mv app.ipk "$output"
echo "$output"
