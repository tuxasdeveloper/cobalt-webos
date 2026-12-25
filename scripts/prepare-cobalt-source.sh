#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Run on the x86-64 Linux build host, outside BitBake.
set -euo pipefail
root=${1:?usage: prepare-cobalt-source.sh /absolute/workspace}
mkdir -p "$root"
cd "$root"
root=$PWD
revision=bfcce9d91fc7c9da5083a071314d27be49874031
depot_revision=5aa429223a9311d10460e5e96947e68abb591119
checkout() {
    local path=$1 url=$2 sha=$3
    if [[ ! -d $path/.git ]]; then
        git init "$path"
        git -C "$path" remote add origin "$url"
        git -C "$path" fetch --depth=1 origin "$sha"
        git -C "$path" checkout --detach "$sha"
    fi
    [[ $(git -C "$path" rev-parse HEAD) = "$sha" ]] || {
        echo "Expected $path at $sha" >&2
        exit 1
    }
}
checkout depot_tools https://chromium.googlesource.com/chromium/tools/depot_tools.git "$depot_revision"
checkout src https://github.com/youtube/cobalt.git "$revision"
test -f src/DEPS
export PATH="$root/depot_tools:$PATH" DEPOT_TOOLS_UPDATE=0
if [[ ! -f .gclient ]]; then
    gclient config --name=src https://github.com/youtube/cobalt.git
fi
gclient sync --no-history --revision "src@$revision" --jobs=4
test "$(git -C src rev-parse HEAD)" = "$revision"
gclient revinfo -a > cobalt-revisions.txt
test -x src/buildtools/linux64/gn
test -x src/third_party/llvm-build/Release+Asserts/bin/clang
# The recipe builds only the loader and takes its tools from Yocto. That needs
# about 1 GB of the 19 GB checkout. The directories the build uses go in whole,
# so that both architectures and small changes of the recipe are covered. From
# the large ones that GN only reads settings or headers from, single files do.
paths=(
    .gn LICENSE base build build_overrides cobalt copied_base starboard
    third_party/{abseil-cpp,boringssl,crashpad,dav1d,de265_includes}
    third_party/{ffmpeg_includes,icu,jsoncpp,libc++,libc++abi,libfdkaac}
    third_party/{libjpeg_turbo,libvpx,llvm-libc,lss,lz4_lib,modp_b64,nasm,opus}
    third_party/{protobuf,protobuf-javascript,pulseaudio_includes,zlib,zstd}
    buildtools/{checkdeps,third_party} buildtools/deps_revisions.gni
    chrome/VERSION
    testing/gtest testing/libfuzzer/fuzzer_test.gni testing/test.gni
    third_party/angle/dotfile_settings.gni
    third_party/closure_compiler/{closure_args,compile_js}.gni
    third_party/compiler-rt/BUILD.gn
    third_party/compiler-rt/src/lib/builtins/{assembly.h,atomic.c}
    third_party/googletest/src/googletest/include
    third_party/llvm-project/libunwind
    third_party/openh264/include
    third_party/rust/cxx/chromium_integration/rust_cxx.gni
    third_party/rust-toolchain/VERSION
    tools/generate_shim_headers tools/protoc_wrapper
    v8/gni/snapshot_toolchain.gni
)
# Compare the contents with the commit. "git diff" does not show changes in files
# marked "assume unchanged", and the recipe's patch then fails on the bundle.
listed=$(git -C src ls-tree -r HEAD -- "${paths[@]}" | grep '^100')
changed=$(cd src && cut -f2 <<<"$listed" | git hash-object --no-filters --stdin-paths |
    paste - <(awk '{print $3}' <<<"$listed") <(cut -f2 <<<"$listed") |
    awk -F'\t' '$1 != $2 {print $3}')
[[ -z $changed ]] || {
    printf 'Source has local changes:\n%s\n' "$changed" >&2
    exit 1
}
archive="$root/cobalt-loader-$revision.tar"
tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner \
    --exclude=.git --exclude=.cipd --exclude=__pycache__ \
    --exclude='src/build/linux/debian_*-sysroot' \
    --exclude=src/cobalt/demos --exclude=src/cobalt/devinfra \
    -cf "$archive.part" "${paths[@]/#/src/}" cobalt-revisions.txt
mv "$archive.part" "$archive"
digest=$(sha256sum "$archive" | cut -d' ' -f1)
printf 'COBALT_SOURCE_URI = "file://%s"\nCOBALT_SOURCE_SHA256 = "%s"\n' "$archive" "$digest"
