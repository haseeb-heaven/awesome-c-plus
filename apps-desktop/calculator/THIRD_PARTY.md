# Third-party licences used by the C+ example apps

Every component below is used through its public API. No upstream source was
modified except the single-implementation translation units that upstream
itself documents.

| Component | Version | Vendored / system | Licence | Evidence |
| --- | --- | --- | --- | --- |
| SDL3 | 3.4.x | system (`pkg-config sdl3`) | zlib | <https://github.com/libsdl-org/SDL/blob/main/LICENSE.txt> |
| Nuklear | vendored | `third_party/nuklear/` | MIT / public domain (choose either) | `third_party/nuklear/LICENSE` |
| miniaudio | vendored | `third_party/miniaudio/` | public domain / MIT-0 | `third_party/miniaudio/LICENSE` |
| stb_image, stb_image_write | v2.34 | `third_party/stb/` | public domain / MIT | `third_party/stb/LICENSE` |
| stb_truetype | v1.28 | `third_party/stb/` | public domain / MIT | `third_party/stb/LICENSE` |
| stb_rect_pack | v1.02 | `third_party/stb/` | public domain / MIT | `third_party/stb/LICENSE` |
| raylib | 6.2 | system (`pkg-config raylib`) | zlib | <https://github.com/raysan5/raylib/blob/master/LICENSE> |
| FFmpeg (libavformat, libavcodec, libavutil) | 9.x | system (`pkg-config`) | LGPL 2.1+ by default; GPL when configured with `--enable-gpl` | <https://ffmpeg.org/legal.html> |

## Attribution notes

- The 3D maze layout, the snake rules and the calculator parser are original
  to this repository.
- The 2048 algorithm, when added, follows mevdschee/2048.c (MIT); attribution
  lives in the source header.
- `maze3d_gui.cp` follows the structure of raylib's official
  `core_3d_camera_free` example (zlib) for camera setup only.
- `snake_gui.cp` uses SDL3 directly through `stdlib/gfx_sdl3.hp`; it does not
  use raylib, so the 2D stack stays first-party + zlib-licensed SDL3.
