# Bad Apple!! for micro:bit V2.21 + Retro Arcade

This is a standalone build for the ELECFREAKS Retro Arcade simple SPI screen add-on. It does not require or run RetroArch. The firmware plays the full clip with monochrome visuals on the arcade screen and low-fi mono audio on the micro:bit's built-in speaker at full output.

1. Insert the micro:bit into the shield and connect the micro:bit by USB.
2. Copy `bad-apple-microbit-v2-retro-arcade.hex` to the `MICROBIT` drive. This replaces the current micro:bit program.
3. Playback starts after the board reboots. After the video ends, press **A on the micro:bit** to play it again. Power cycling also restarts it.

The nRF52833 has 512 KiB of flash. The player is budgeted one 4 KiB page, and the last 4 KiB storage page is excluded from the image. The remaining 504 KiB is split into two independent 252 KiB partitions; unused space in either partition is not transferred to the other.

| Region | Start | Exclusive end | Capacity |
|---|---:|---:|---:|
| Player | `0x00000` | `0x01000` | 4,096 bytes |
| Audio | `0x01000` | `0x40000` | 258,048 bytes |
| Visuals | `0x40000` | `0x7F000` | 258,048 bytes |

For an editable MakeCode version with a synthesized melody, see the [project README](../README.md).

## Rebuild and check

On Linux, install Zig 0.13, Python 3, the LZ4 shared library, curl, and FFmpeg with ffprobe. Run `bash build.sh verify`. The build downloads and checksums the source clip, encodes it, cross-compiles the player, and checks the resulting Intel HEX and the media decoders. `build/media.json` records the actual payload sizes and render mode; `build/preview.png` shows four frames rendered by the firmware's display code on the host. These checks do not exercise the physical speaker or screen.

Source clip: [Bad Apple!! encode mirrored by bad-apple-lab](https://github.com/bad-apple-lab/Bad-Apple/blob/main/badapple.mp4). Shield interface: [Microsoft’s micro:bit Arcade Shield specification](https://github.com/microsoft/pxt-arcade-hardware-designs/tree/master/microbit-shield).



> Open this page at [https://jaxsondez93-arch.github.io/ba/](https://jaxsondez93-arch.github.io/ba/)

## Use as Extension

This repository can be added as an **extension** in MakeCode.

* open [https://makecode.microbit.org/](https://makecode.microbit.org/)
* click on **New Project**
* click on **Extensions** under the gearwheel menu
* search for **https://github.com/jaxsondez93-arch/ba/firmware** and import

## Edit this project

To edit this repository in MakeCode.

* open [https://makecode.microbit.org/](https://makecode.microbit.org/)
* click on **Import** then click on **Import URL**
* paste **https://github.com/jaxsondez93-arch/ba/firmware** and click import

#### Metadata (used for search, rendering)

* for PXT/microbit
<script src="https://makecode.com/gh-pages-embed.js"></script><script>makeCodeRender("{{ site.makecode.home_url }}", "{{ site.github.owner_name }}/{{ site.github.repository_name }}");</script>
