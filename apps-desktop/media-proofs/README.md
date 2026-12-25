# media-proofs — image, text, audio and video bridges in C+

Four small self-contained apps that exercise the C+ media stack and print a
machine-readable proof line:

| App | C+ libraries exercised | Proof line |
| --- | --- | --- |
| `image_proof` | `stdlib/image.hp` (stb_image) | `IMAGE_PROOF ... mismatches=0` |
| `text_proof` | `stdlib/text.hp` (stb_truetype) | `TEXT_PROOF ... ink=3589` |
| `audio_proof` | `stdlib/audio.hp` (miniaudio) | `AUDIO_PROOF ... decoded=22050` |
| `video_proof` | `stdlib/video.hp` (FFmpeg) | `VIDEO_PROOF ... frames=25` |

![TrueType text](../../docs/screenshots/media-proofs/text_proof.png)
![image round-trip](../../docs/screenshots/media-proofs/image_proof.png)

## Build

```sh
./build.sh     # -> bin/image_proof, bin/text_proof, bin/audio_proof, bin/video_proof
```

The stb and miniaudio implementation objects are compiled once with clang from
the C+ SDK's `third_party/` sources. FFmpeg is discovered with `pkg-config`;
a missing package skips `video_proof` instead of passing silently.

## Tests and benchmark

```sh
python3 -m unittest tests/media-proofs/test_media_proofs.py -v
python3 benchmarks/media-proofs/bench.py
```

Licences for the third-party components are listed in `THIRD_PARTY.md`.
