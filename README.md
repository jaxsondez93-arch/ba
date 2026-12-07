# Bad Apple!! on micro:bit V2 + Retro Arcade

**MakeCode:** In [MakeCode for micro:bit](https://makecode.microbit.org/), choose **Import → Import URL** and paste `https://github.com/jaxsondez93-arch/ba`. Press Download to flash a micro:bit V2. The full clip uses 32×24 monochrome frames and a synthesized melody instead of the original vocals, at volume 255. Press **A** after playback ends to replay it. `main.py` is the launcher; `player.ts` and `media.ts` are editable in the JavaScript file explorer.

The MakeCode encoder caps the music and visuals at 75 KiB each, after reserving space for MakeCode itself; the melody does not need its entire allocation.

**Native firmware:** [Build the C player](firmware/README.md) for 48×36 at 15 fps and the original audio recording, with a 252 KiB flash partition for each stream. This build flashes directly over USB and does not import into MakeCode.

Source clip: [bad-apple-lab mirror](https://github.com/bad-apple-lab/Bad-Apple/blob/main/badapple.mp4). Synthesized arrangement: [Cirno's Lab](https://cirnoslab.me/blog/2023/07/28/bad-apple-on-the-microbit/). The MakeCode assets can be rebuilt with `python3 tools/encode_makecode.py path/to/badapple.mp4 media.ts` using FFmpeg, curl, Python 3 and liblz4.

#### Metadata (used for search, rendering)

* for PXT/microbit
<script src="https://makecode.com/gh-pages-embed.js"></script><script>makeCodeRender("{{ site.makecode.home_url }}", "{{ site.github.owner_name }}/{{ site.github.repository_name }}");</script>
