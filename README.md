# cobalt-webos

The port of [Cobalt](https://github.com/youtube/cobalt), YouTube's browser for TVs, to webOS OSE. It adds a `starboard/webos` platform to Cobalt 27 LTS (Starboard 18). With it, YouTube TV runs as a native webOS app on the Raspberry Pi 5 and on QEMU x86-64.

Cobalt itself is not in this repository. The port builds only the loader. The browser core is Google's prebuilt Evergreen package.

## Contents

| Path | What it is |
|---|---|
| `starboard/webos` | The platform code, copied into Cobalt's source tree |
| `patches` | The changes that register the platform in Cobalt's build and let it use system libraries |
| `app` | App description, icon and launcher |
| `scripts/prepare-cobalt-source.sh` | Downloads the pinned Cobalt revision and packs the part that the loader needs |
| `scripts/package-cobalt-developer.sh` | Makes a developer mode package from a built loader and core |

## What the port connects to webOS

- Window and input: Wayland, with the webOS shell extension
- Playback: g-media-pipeline, or PulseAudio with Cobalt's own decoders
- Luna services: application manager, audio focus, media controller, memory manager, connection manager, settings and speech

With g-media-pipeline, the default, the port plays:

- Video: H.264, VP8 and VP9, 8-bit SDR
- Sound: AAC and Opus

With PulseAudio and Cobalt's own decoders it plays only VP9 and Opus.

Video goes up to 1080p at 60 fps on the Raspberry Pi 5 and 720p at 30 fps on x86-64. All of it is decoded on the CPU. There is no DRM.

## Build

The recipes are in [meta-webosose](https://github.com/tuxasdeveloper/meta-webosose), under `meta-webos/recipes-webos/cobalt`. YouTube is not in the image unless you ask for it.

1. On an x86-64 Linux computer with about 40 GB free, prepare the source:

   ```sh
   scripts/prepare-cobalt-source.sh "$HOME/cobalt-source"
   ```

2. Add the two `COBALT_SOURCE_` lines that it prints to `webos-local.conf`, and this line:

   ```bitbake
   WEBOS_YOUTUBE_COBALT = "1"
   ```

3. Build `webos-image` for `raspberrypi5` or `qemux86-64`.

## Licence

Apache License 2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).
