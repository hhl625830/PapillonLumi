# libhelix_mp3 (vendored)

Pure C fixed-point MP3 decoder (Helix DNA code, RPSL 1.0 license).

- Source: https://github.com/chmorgan/libhelix-mp3 (master branch, mirrored
  via jsdelivr on 2026-08-30). Same code is used by the `esp-libhelix-mp3`
  managed component and by chmorgan/esp-audio-player.
- Public API: `mp3dec.h` (`MP3InitDecoder` / `MP3Decode` / `MP3GetLastFrameInfo`).
- Vendored because the project builds with the component manager disabled
  (`IDF_COMPONENT_MANAGER=0`), so managed components cannot be fetched.

Do not hand-edit these sources; treat them like the vendored LVGL tree.
