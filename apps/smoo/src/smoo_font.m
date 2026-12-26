/*
 * smoo_font.m — CoreText glyph-atlas rasteriser for smoo (macOS only).
 *
 * Builds a 95-glyph ASCII atlas of the system monospaced font as white ink
 * on transparent, laid out in a 16-column grid, and reports per-glyph ink
 * boxes so the SDL renderer can blit individual characters.
 */
#import <Cocoa/Cocoa.h>
#import <CoreText/CoreText.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "smoo_font.h"

int smoo_native_supported(void) { return 1; }

static void smoo_copy_nsurl(NSURL *url, char *out, int cap) {
    if (url == nil || out == NULL || cap <= 0) {
        if (out != NULL && cap > 0) out[0] = '\0';
        return;
    }
    const char *p = url.path.fileSystemRepresentation;
    snprintf(out, (size_t)cap, "%s", p != NULL ? p : "");
}

int smoo_native_pick_file(char *out, int cap, int dir_only, const char *start_dir) {
    if (out == NULL || cap <= 0) return 0;
    out[0] = '\0';
    @autoreleasepool {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = dir_only ? NO : YES;
        panel.canChooseDirectories = dir_only ? YES : NO;
        panel.allowsMultipleSelection = NO;
        panel.canCreateDirectories = dir_only ? YES : NO;
        panel.message = dir_only ? @"Choose a folder to open as the workspace"
                                 : @"Choose a file to open";
        panel.prompt = dir_only ? @"Open Folder" : @"Open";
        if (start_dir != NULL && start_dir[0] != '\0') {
            panel.directoryURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:start_dir] isDirectory:YES];
        }
        [NSApp activateIgnoringOtherApps:YES];
        if ([panel runModal] != NSModalResponseOK) return 0;
        smoo_copy_nsurl(panel.URL, out, cap);
        return out[0] != '\0';
    }
}

int smoo_native_pick_save(char *out, int cap, const char *suggested_path, const char *start_dir) {
    if (out == NULL || cap <= 0) return 0;
    out[0] = '\0';
    @autoreleasepool {
        NSSavePanel *panel = [NSSavePanel savePanel];
        panel.canCreateDirectories = YES;
        panel.message = @"Save file";
        panel.prompt = @"Save";
        if (suggested_path != NULL && suggested_path[0] != '\0') {
            NSString *s = [NSString stringWithUTF8String:suggested_path];
            panel.nameFieldStringValue = s.lastPathComponent;
            NSString *dir = s.stringByDeletingLastPathComponent;
            if (dir.length > 0) panel.directoryURL = [NSURL fileURLWithPath:dir isDirectory:YES];
        } else if (start_dir != NULL && start_dir[0] != '\0') {
            panel.directoryURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:start_dir] isDirectory:YES];
        }
        [NSApp activateIgnoringOtherApps:YES];
        if ([panel runModal] != NSModalResponseOK) return 0;
        smoo_copy_nsurl(panel.URL, out, cap);
        return out[0] != '\0';
    }
}

int smoo_font_build(int px, int bold, SmooFontMetrics *m, unsigned char *rgba, int cap) {
    if (m == NULL || rgba == NULL || px < 6 || px > 200) return 0;
    @autoreleasepool {
        NSFont *font = [NSFont monospacedSystemFontOfSize:(CGFloat)px
                                                   weight:bold ? NSFontWeightSemibold : NSFontWeightRegular];
        if (font == nil) font = [NSFont userFixedPitchFontOfSize:(CGFloat)px];
        if (font == nil) return 0;
        CTFontRef ct = (__bridge CTFontRef)font;

        CGFloat asc = CTFontGetAscent(ct);
        CGFloat desc = CTFontGetDescent(ct);
        CGFloat lead = CTFontGetLeading(ct);
        int ascent = (int)ceilf((float)asc);
        int line_h = (int)ceilf((float)(asc + desc + lead));
        if (line_h < px) line_h = px + 2;

        int cell_w = 0;
        for (int i = 0; i < SMOO_FONT_GLYPHS; i++) {
            UniChar uc = (UniChar)(SMOO_FONT_FIRST + i);
            CGGlyph glyph = 0;
            if (!CTFontGetGlyphsForCharacters(ct, &uc, &glyph, 1)) continue;
            CGSize adv;
            CTFontGetAdvancesForGlyphs(ct, kCTFontOrientationHorizontal, &glyph, &adv, 1);
            int w = (int)ceilf((float)adv.width);
            if (w > cell_w) cell_w = w;
        }
        if (cell_w <= 0) return 0;

        int pad = 2;
        int gw = cell_w + pad * 2;
        int gh = line_h;
        int cols = 16;
        int rows = (SMOO_FONT_GLYPHS + cols - 1) / cols;
        int aw = cols * gw;
        int ah = rows * gh;
        int bytes = aw * ah * 4;
        if (bytes > cap) {
            m->atlas_w = aw;
            m->atlas_h = ah;
            return 0;
        }
        memset(rgba, 0, (size_t)bytes);

        CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
        CGContextRef ctx = CGBitmapContextCreate(rgba, (size_t)aw, (size_t)ah, 8, (size_t)aw * 4, cs,
                                                 kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        CGColorSpaceRelease(cs);
        if (ctx == NULL) return 0;
        CGContextSetRGBFillColor(ctx, 1.0f, 1.0f, 1.0f, 1.0f);
        CGContextSetTextMatrix(ctx, CGAffineTransformIdentity);

        for (int i = 0; i < SMOO_FONT_GLYPHS; i++) {
            UniChar uc = (UniChar)(SMOO_FONT_FIRST + i);
            CGGlyph glyph = 0;
            if (!CTFontGetGlyphsForCharacters(ct, &uc, &glyph, 1)) continue;
            CGPathRef path = CTFontCreatePathForGlyph(ct, glyph, NULL);
            if (path == NULL) continue;
            int col = i % cols;
            int row = i / cols;
            CGContextSaveGState(ctx);
            /* CG's origin is bottom-left; memory row 0 is the top row. */
            CGContextTranslateCTM(ctx, (CGFloat)(col * gw + pad), (CGFloat)(ah - row * gh - ascent));
            CGContextAddPath(ctx, path);
            CGContextFillPath(ctx);
            CGContextRestoreGState(ctx);
            CGPathRelease(path);
        }
        CGContextFlush(ctx);
        CGContextRelease(ctx);

        m->px = px;
        m->ascent = ascent;
        m->line_h = line_h;
        m->cell_w = cell_w;
        m->atlas_w = aw;
        m->atlas_h = ah;

        /* turn premultiplied white into opaque white with coverage alpha and
         * record each glyph's ink box */
        for (int y = 0; y < ah; y++) {
            for (int x = 0; x < aw; x++) {
                unsigned char *p = rgba + ((size_t)y * (size_t)aw + (size_t)x) * 4u;
                unsigned char a = p[3];
                if (a != 0) {
                    p[0] = 255;
                    p[1] = 255;
                    p[2] = 255;
                }
            }
        }
        for (int i = 0; i < SMOO_FONT_GLYPHS; i++) {
            int col = i % cols;
            int row = i / cols;
            int x0 = col * gw, y0 = row * gh;
            int minx = gw, miny = gh, maxx = -1, maxy = -1;
            for (int y = 0; y < gh; y++) {
                for (int x = 0; x < gw; x++) {
                    unsigned char a = rgba[((size_t)(y0 + y) * (size_t)aw + (size_t)(x0 + x)) * 4u + 3u];
                    if (a == 0) continue;
                    if (x < minx) minx = x;
                    if (x > maxx) maxx = x;
                    if (y < miny) miny = y;
                    if (y > maxy) maxy = y;
                }
            }
            if (maxx < 0) {
                m->gx[i] = 0;
                m->gy[i] = 0;
                m->gw[i] = 0;
                m->gh[i] = 0;
                m->gdx[i] = 0;
                m->gdy[i] = 0;
                continue;
            }
            m->gx[i] = x0 + minx;
            m->gy[i] = y0 + miny;
            m->gw[i] = maxx - minx + 1;
            m->gh[i] = maxy - miny + 1;
            m->gdx[i] = minx - pad;
            m->gdy[i] = miny;
        }
        return bytes;
    }
}
