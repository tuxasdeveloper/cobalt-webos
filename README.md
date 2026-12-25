# cobalt-webos

The port of [Cobalt](https://github.com/youtube/cobalt), YouTube's browser for TVs, to webOS OSE. It adds a `starboard/webos` platform to Cobalt 27 LTS (Starboard 18). With it, YouTube TV runs as a native webOS app on the Raspberry Pi 5 and on QEMU x86-64.

Cobalt itself is not in this repository. The port builds only the loader. The browser core is Google's prebuilt Evergreen package.

## Screenshots

Taken on webOS OSE in a QEMU virtual machine.

| App list | Account page | Video |
|---|---|---|
| ![webOS app list with YouTube (Cobalt)](docs/images/app-list.jpg) | ![YouTube TV account page](docs/images/account.jpg) | ![A video playing full screen](docs/images/video.jpg) |

The video is [Big Buck Bunny](https://peach.blender.org), © Blender Foundation, CC BY 3.0.

## Contents

| Path | What it is |
|---|---|
| `starboard/webos` | The platform code, copied into Cobalt's source tree |
| `patches` | The changes that register the platform in Cobalt's build and let it use system libraries |
| `app` | App description, icon and launcher |
| `scripts/prepare-cobalt-source.sh` | Optional. Packs a source bundle with `gclient`, for builds that should not fetch from the recipe |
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

YouTube TV is part of the webOS OSE image for `raspberrypi5` and `qemux86-64`. There is nothing to prepare by hand. On an x86-64 Linux computer:

```sh
git clone -b Wrynose https://github.com/tuxasdeveloper/build-webos.git
cd build-webos
sudo scripts/prerequisites.sh
./mcf -p 0 -b 0 raspberrypi5        # or qemux86-64
source oe-init-build-env
MACHINE=raspberrypi5 bitbake webos-image
```

The recipes are in [meta-webosose](https://github.com/tuxasdeveloper/meta-webosose/tree/wrynose/meta-webos/recipes-webos/cobalt). The first build needs the network: it fetches the part of Cobalt 27 LTS that the loader uses from GitHub and from Chromium's Git server, and the Evergreen core from Cobalt's GitHub releases. The source is kept in `DL_DIR`.

To leave YouTube out of the image, add this to `webos-local.conf`:

```bitbake
WEBOS_YOUTUBE_COBALT = "0"
```

To build changes of your own to this repository, point the recipe at your clone and unpack again:

```bitbake
COBALT_WEBOS_DIR:forcevariable = "/path/to/cobalt-webos"
```

```sh
bitbake -C unpack cobalt-starboard
```

## Run

Start **YouTube (Cobalt)** from the app list, or open a video from a shell on the device:

```sh
luna-send -n 1 luna://com.webos.service.applicationmanager/launch \
  '{"id":"com.webos.app.youtube.cobalt","params":{"contentTarget":"https://www.youtube.com/watch?v=aqz-KE-bpKQ"}}'
```

The core is Cobalt's QA build, which suits development. Check its redistribution terms before you ship an image with it.

## Licence

Apache License 2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).
