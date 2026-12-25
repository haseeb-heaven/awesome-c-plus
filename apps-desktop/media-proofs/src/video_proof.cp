/* C+ media proof: video demux/decode through stdlib/video.hp.
 *
 * Library: FFmpeg (LGPL 2.1+ by default, GPL if built with --enable-gpl),
 * linked through pkg-config and wrapped by stdlib/video.hp.  The C+ side only
 * owns RAII handles; every codec is FFmpeg's.
 *
 * Proof: generate a 1-second 160x120 test clip with the ffmpeg CLI when the
 * file is missing, then open it, report its streams/duration and decode every
 * frame.  Frames are counted, not displayed, so the check is headless.
 *
 *   sh examples/apps/build.sh video_proof
 *   ./out/video_proof
 */
#include <stdio.h>
#include <stdlib.h>
#include "stdlib/error.hp"
#include "stdlib/video.hp"

#define CLIP "out/video_proof.mp4"

static int clip_exists(void) {
    FILE *probe = fopen(CLIP, "rb");
    if (probe == NULL)
        return 0;
    fclose(probe);
    return 1;
}

static int make_clip(void) {
    const char *command =
        "ffmpeg -loglevel error -y -f lavfi -i testsrc=size=160x120:rate=25 "
        "-t 1 -pix_fmt yuv420p " CLIP;
    int status;
    if (system(command) != 0)
        return 0;
    status = clip_exists();
    return status;
}

int main(void) {
    error err = error();
    int decoded = 0;
    int status = STDLIB_OK;
    int generated = 0;
    int last_w = 0;
    int last_h = 0;

    if (!clip_exists()) {
        generated = make_clip();
        if (!generated) {
            print("VIDEO_PROOF fail=no-clip (ffmpeg CLI missing)");
            return 1;
        }
    }

    media clip = media(CLIP, &err);
    if (!clip.valid()) {
        print("VIDEO_PROOF fail=open", err.what());
        return 2;
    }

    decoder dec = clip.open_decoder(&err);
    if (!dec.valid()) {
        print("VIDEO_PROOF fail=decoder", err.what());
        return 3;
    }

    frame picture = frame(&err);
    if (!picture.valid()) {
        print("VIDEO_PROOF fail=frame", err.what());
        return 4;
    }

    while (status == STDLIB_OK && decoded < 1000) {
        status = dec.next_frame(&picture, &err);
        if (status == STDLIB_OK) {
            decoded++;
            last_w = picture.width();
            last_h = picture.height();
        }
    }

    print("VIDEO_PROOF streams=", clip.stream_count(),
          " codec=", clip.video_codec(), " w=", clip.video_width(),
          " h=", clip.video_height());
    print("VIDEO_PROOF duration_ms=", clip.duration_ms(), " frames=", decoded,
          " generated=", generated);
    {
        int clip_w = clip.video_width();
        int clip_h = clip.video_height();
        print("VIDEO_PROOF last_w=", last_w, " last_h=", last_h);
        picture.drop();
        dec.drop();
        clip.drop();
        return (decoded > 0 && clip_w == 160 && clip_h == 120) ? 0 : 5;
    }
}
