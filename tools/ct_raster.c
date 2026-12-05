/*  SPDX-License-Identifier: GPL-3.0-only
 *  Copyright (C) 2026 Jack Glass  */
/*  ct_raster - rasterise a TTF with macOS CoreText, for gen_font.py.

    fm1-base's tools/gen_font.py renders the device's faces with Pillow. Pillow
    is a pip install, and the first flash is not the moment to start installing
    things, so this stands in for it: CoreText and CoreGraphics are already on
    the Mac, and `cc` is already here. tools/pil_shim/ is the thin PIL that
    calls it. Nothing in fm1-base changes, and a machine with Pillow can ignore
    both.

      cc -O2 -o ct_raster ct_raster.c \
         -framework CoreText -framework CoreGraphics -framework CoreFoundation
      ct_raster FONT.ttf PX FIRST LAST PAD [wght=600,wdth=100] > blob
      ct_raster FONT.ttf --axes                      a variable font's axes, one a line

    The blob, little-endian: magic 'CTR1', ascent, descent, first, last, height
    (= ascent + descent), then per codepoint an advance, a bitmap width and
    width*height bytes of alpha, rows top to bottom. Each glyph is drawn with
    the pen PAD pixels in from the left and the baseline at row `ascent`, which
    is gen_font.py's own convention (FONT_PAD).
*/
#include <CoreText/CoreText.h>
#include <CoreGraphics/CoreGraphics.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void w32(int32_t v) { fwrite(&v, 4, 1, stdout); }

int main(int argc, char **argv)
{
    if (argc < 3 || (argc != 6 && argc != 7 && strcmp(argv[2], "--axes"))) {
        fprintf(stderr, "ct_raster FONT.ttf PX FIRST LAST PAD [axis=value,...]\n"
                        "ct_raster FONT.ttf --axes\n");
        return 2;
    }
    const char *path = argv[1];
    int axes_only = !strcmp(argv[2], "--axes");
    double px = axes_only ? 64.0 : atof(argv[2]);
    int first = axes_only ? 32 : atoi(argv[3]);
    int last = axes_only ? 32 : atoi(argv[4]);
    int pad = axes_only ? 0 : atoi(argv[5]);
    const char *vars = argc == 7 ? argv[6] : NULL;

    CFStringRef s = CFStringCreateWithCString(NULL, path, kCFStringEncodingUTF8);
    CFURLRef url = CFURLCreateWithFileSystemPath(NULL, s, kCFURLPOSIXPathStyle, false);
    CGDataProviderRef dp = CGDataProviderCreateWithURL(url);
    if (!dp) { fprintf(stderr, "ct_raster: cannot read %s\n", path); return 1; }
    CGFontRef cg = CGFontCreateWithDataProvider(dp);
    if (!cg) { fprintf(stderr, "ct_raster: %s is not a font\n", path); return 1; }
    CTFontRef font = CTFontCreateWithGraphicsFont(cg, px, NULL, NULL);

    /*  A variable font's axes. Archivo is one: Google Fonts ships only
        Archivo[wdth,wght].ttf, so an instance has to be asked for by axis. The axis
        identifier is its four-character tag packed into a number, which is also the
        name this prints, because that is the name gen_font.py matches "@wght=600"
        against. */
    CFArrayRef axes = CTFontCopyVariationAxes(font);
    if (axes_only) {
        CFIndex i, n = axes ? CFArrayGetCount(axes) : 0;
        for (i = 0; i < n; i++) {
            CFDictionaryRef a = CFArrayGetValueAtIndex(axes, i);
            uint32_t id = 0;
            double lo = 0, hi = 0, def = 0;
            CFNumberGetValue(CFDictionaryGetValue(a, kCTFontVariationAxisIdentifierKey),
                             kCFNumberSInt32Type, &id);
            CFNumberGetValue(CFDictionaryGetValue(a, kCTFontVariationAxisMinimumValueKey),
                             kCFNumberDoubleType, &lo);
            CFNumberGetValue(CFDictionaryGetValue(a, kCTFontVariationAxisMaximumValueKey),
                             kCFNumberDoubleType, &hi);
            CFNumberGetValue(CFDictionaryGetValue(a, kCTFontVariationAxisDefaultValueKey),
                             kCFNumberDoubleType, &def);
            printf("%c%c%c%c %g %g %g\n", (char)(id >> 24), (char)(id >> 16),
                   (char)(id >> 8), (char)id, lo, def, hi);
        }
        return 0;
    }
    if (vars && axes) {
        CFMutableDictionaryRef set = CFDictionaryCreateMutable(NULL, 0,
            &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        const char *p = vars;
        while (*p) {
            char tag[5] = {0};
            double v = 0;
            int k = 0;
            while (*p && *p != '=' && k < 4) tag[k++] = *p++;
            while (*p && *p != '=') p++;
            if (*p == '=') v = atof(++p);
            while (*p && *p != ',') p++;
            if (*p == ',') p++;
            uint32_t id = ((uint32_t)(unsigned char)tag[0] << 24) | ((uint32_t)(unsigned char)tag[1] << 16)
                        | ((uint32_t)(unsigned char)tag[2] << 8) | (uint32_t)(unsigned char)tag[3];
            CFNumberRef kk = CFNumberCreate(NULL, kCFNumberSInt32Type, &id);
            CFNumberRef vv = CFNumberCreate(NULL, kCFNumberDoubleType, &v);
            CFDictionarySetValue(set, kk, vv);
            CFRelease(kk); CFRelease(vv);
        }
        CFStringRef key = kCTFontVariationAttribute;
        CFDictionaryRef attrs = CFDictionaryCreate(NULL, (const void **)&key,
                                                   (const void **)&set, 1,
                                                   &kCFTypeDictionaryKeyCallBacks,
                                                   &kCFTypeDictionaryValueCallBacks);
        CTFontDescriptorRef desc = CTFontDescriptorCreateWithAttributes(attrs);
        CTFontRef inst = CTFontCreateCopyWithAttributes(font, px, NULL, desc);
        if (inst) { CFRelease(font); font = inst; }
        CFRelease(desc); CFRelease(attrs); CFRelease(set);
    }

    int ascent = (int)ceil(CTFontGetAscent(font));
    int descent = (int)ceil(CTFontGetDescent(font));
    int height = ascent + descent;

    w32(0x31525443); w32(ascent); w32(descent); w32(first); w32(last); w32(height);

    for (int c = first; c <= last; c++) {
        UniChar ch = (UniChar)c;
        CGGlyph g = 0;
        if (!CTFontGetGlyphsForCharacters(font, &ch, &g, 1))
            g = 0;                                  /* .notdef: blank, advance kept */
        CGSize adv;
        CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, &g, &adv, 1);
        int iadv = (int)lround(adv.width);
        int bw = iadv + 2 * pad;
        if (bw < 1) bw = 1;

        size_t n = (size_t)bw * (size_t)height;
        unsigned char *buf = calloc(n, 1);
        CGContextRef ctx = CGBitmapContextCreate(buf, (size_t)bw, (size_t)height, 8,
                                                 (size_t)bw, NULL, kCGImageAlphaOnly);
        if (ctx) {
            CGContextSetShouldAntialias(ctx, true);
            CGContextSetShouldSmoothFonts(ctx, false);   /* grayscale, never subpixel */
            CGContextSetAllowsFontSubpixelPositioning(ctx, false);
            CGContextSetAllowsFontSubpixelQuantization(ctx, false);
            CGPoint at = CGPointMake((CGFloat)pad, (CGFloat)descent);
            CTFontDrawGlyphs(font, &g, &at, 1, ctx);
            CGContextRelease(ctx);
        }
        w32(iadv); w32(bw);
        /*  A CGBitmapContext draws with y upward but stores row 0 at the TOP of the
            image, which is the order the header wants, so the rows go out as they are. */
        fwrite(buf, 1, n, stdout);
        free(buf);
    }
    return 0;
}
