// termshot — render captured terminal output to a PNG (CoreGraphics + CoreText).
//
// usage: termshot <out.png> <title> [font-size] < captured.txt
//
// Helper for docs/screenshots: the showcase projects are CLI tools on a headless
// device, so the "screenshot" is the real captured stdout/stderr of a run,
// drawn with the macOS system font into a terminal-styled PNG.
#import <Foundation/Foundation.h>
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

static NSColor *color(unsigned rgb) {
    return [NSColor colorWithSRGBRed:((rgb >> 16) & 0xff) / 255.0
                               green:((rgb >> 8) & 0xff) / 255.0
                                blue:(rgb & 0xff) / 255.0
                               alpha:1.0];
}

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc < 3) {
            fprintf(stderr, "usage: termshot <out.png> <title> [font-size] < text\n");
            return 2;
        }
        NSString *outPath = [NSString stringWithUTF8String:argv[1]];
        NSString *title = [NSString stringWithUTF8String:argv[2]];
        CGFloat fontSize = argc > 3 ? atof(argv[3]) : 13.0;

        NSFileHandle *in = [NSFileHandle fileHandleWithStandardInput];
        NSData *data = [in readDataToEndOfFile];
        NSString *text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        if (!text) text = @"";
        if (text.length && [text hasSuffix:@"\n"]) text = [text substringToIndex:text.length - 1];
        NSArray<NSString *> *lines = [text componentsSeparatedByString:@"\n"];
        if (lines.count == 0) lines = @[@""];

        NSFont *font = [NSFont monospacedSystemFontOfSize:fontSize weight:NSFontWeightRegular];
        NSFont *bold = [NSFont monospacedSystemFontOfSize:fontSize weight:NSFontWeightSemibold];
        NSDictionary *attrs = @{ NSFontAttributeName: font, NSForegroundColorAttributeName: color(0xD6DCE6) };
        NSDictionary *titleAttrs = @{ NSFontAttributeName: bold, NSForegroundColorAttributeName: color(0xE8ECF3) };

        NSUInteger maxLen = 0;
        for (NSString *l in lines) {
            NSUInteger n = 0;
            for (NSUInteger i = 0; i < l.length; i++) {
                unichar c = [l characterAtIndex:i];
                if (c == '\t') n += 4; else n++;
            }
            if (n > maxLen) maxLen = n;
        }
        CGFloat cw = [@"M" sizeWithAttributes:attrs].width;
        CGFloat lineH = ceil(fontSize * 1.45);
        CGFloat pad = 20;
        CGFloat barH = 34;
        CGFloat width = MAX(760, pad * 2 + maxLen * cw + 8);
        CGFloat height = barH + pad * 2 + lines.count * lineH;

        size_t w = (size_t)ceil(width), h = (size_t)ceil(height);
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef ctx = CGBitmapContextCreate(NULL, w, h, 8, w * 4, cs, kCGImageAlphaPremultipliedLast);
        if (!ctx) { fprintf(stderr, "termshot: cannot create bitmap\n"); return 1; }

        // background + title bar
        CGContextSetRGBFillColor(ctx, 0x0E / 255.0, 0x11 / 255.0, 0x17 / 255.0, 1.0);
        CGContextFillRect(ctx, CGRectMake(0, 0, w, h));
        CGContextSetRGBFillColor(ctx, 0x1B / 255.0, 0x22 / 255.0, 0x2E / 255.0, 1.0);
        CGContextFillRect(ctx, CGRectMake(0, h - barH, w, barH));
        CGContextSetRGBFillColor(ctx, 0x2A / 255.0, 0x33 / 255.0, 0x42 / 255.0, 1.0);
        CGContextFillRect(ctx, CGRectMake(0, h - barH - 1, w, 1));
        // three window dots
        CGFloat dotColors[3] = { 0xFF5F57, 0xFEBC2E, 0x28C840 };
        for (int i = 0; i < 3; i++) {
            int rgb = (int)dotColors[i];
            CGContextSetRGBFillColor(ctx, ((rgb >> 16) & 0xff) / 255.0, ((rgb >> 8) & 0xff) / 255.0, (rgb & 0xff) / 255.0, 1.0);
            CGContextFillEllipseInRect(ctx, CGRectMake(14 + i * 18, h - barH + 11, 12, 12));
        }

        // CoreText draws with y-up coordinates; draw each line with an explicit position
        #define DRAW(str, attr, x, yTop) do { \
            NSAttributedString *as = [[NSAttributedString alloc] initWithString:(str) attributes:(attr)]; \
            CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)as); \
            CGContextSetTextPosition(ctx, (x), h - (yTop)); \
            CTLineDraw(line, ctx); \
            CFRelease(line); \
        } while (0)

        DRAW(title, titleAttrs, 72, barH - 22);
        CGFloat y = barH + pad + fontSize;
        for (NSString *l in lines) {
            DRAW(l, attrs, pad, y);
            y += lineH;
        }

        CGImageRef img = CGBitmapContextCreateImage(ctx);
        CGImageDestinationRef dest = CGImageDestinationCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:outPath], (__bridge CFStringRef)UTTypePNG.identifier, 1, NULL);
        if (!dest) { fprintf(stderr, "termshot: cannot create %s\n", argv[1]); return 1; }
        CGImageDestinationAddImage(dest, img, NULL);
        BOOL ok = CGImageDestinationFinalize(dest);
        CFRelease(dest);
        CGImageRelease(img);
        CGContextRelease(ctx);
        CGColorSpaceRelease(cs);
        if (!ok) { fprintf(stderr, "termshot: failed to write %s\n", argv[1]); return 1; }
        return 0;
    }
}
