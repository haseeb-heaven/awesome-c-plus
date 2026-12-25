# stb demos in Modern C+

Demos built on the [nothings/stb](https://github.com/nothings/stb) single-file
libraries vendored in `third_party/stb` (public domain / MIT) and wrapped by
this repository's `stdlib/image.hp` and `stdlib/text.hp` headers.

| Demo | stb libraries | Output |
| --- | --- | --- |
| `text_poster.cp` | stb_truetype, stb_image_write | `../../docs/screenshots/stb-demos/stb_text_poster.png` |
| `image_lab.cp` | stb_image, stb_image_write | `../../docs/screenshots/stb-demos/stb_image_plasma.png`, `../../docs/screenshots/stb-demos/stb_image_blurred.png` |

- `text_poster.cp` rasterises a typographic poster (several sizes and
  colours) into an RGB canvas and writes it as a PNG.
- `image_lab.cp` generates a fractal value-noise plasma, encodes it as a
  PNG, decodes the PNG back with stb_image and compares it pixel by pixel,
  then box-blurs the decoded pixels and encodes the result as a second PNG.

Both demos are deterministic: the same font and inputs produce the same
pixels.

## Run

```sh
./build.sh && ./bin/image_lab && ./bin/text_poster
./build.sh && ./bin/text_poster  # one demo
CPLUS_FONT=/path/to/font.ttf ./build.sh && ./bin/text_poster
```

The stb implementation object is compiled once with clang from
`third_party/stb/stb_impl.c`, exactly as upstream documents.
