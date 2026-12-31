#pragma once
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <ImageIO/ImageIO.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define STEP 17
#define BAND (3 * STEP)
#define SCALE 2
#define MARGIN 40
#define RULE 33
#define RAIL 24
#define SHEET (180 * 7 + 2 * MARGIN)
#define ROWS 60
#define W (SHEET * SCALE)
#define H ((STEP * ROWS + 4) * SCALE)

using Sheet = uint8_t[H][W][3];
static Sheet greenbar, graphite;
static uint8_t numerals[H][(RULE - RAIL) * SCALE], fibres[H][W];
static double texture[512][512];
static uint32_t state = 87913;

static double noise(void) {
  state = state * 1664525 + 1013904223;
  return (state >> 8) / 16777216. - .5;
}

static double mottling(double x, double y) {
  int i = floor(x), j = floor(y);
  double a = x - i, b = y - j;
  return (1 - b) * ((1 - a) * texture[j & 511][i & 511] + a * texture[j & 511][(i + 1) & 511]) +
         b * ((1 - a) * texture[(j + 1) & 511][i & 511] + a * texture[(j + 1) & 511][(i + 1) & 511]);
}

static void paper(void) {
  for (int j = 0; j < 512; j++) {
    for (int i = 0; i < 512; i++) {
      texture[j][i] = noise();
    }
  }

  memset(fibres, 128, sizeof fibres);
  CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
  CGContextRef c = CGBitmapContextCreate(fibres, W, H, 8, W, gray, kCGImageAlphaNone);

  for (int i = 0; i < W * H / 25; i++) {
    double x = (noise() + .5) * W, y = (noise() + .5) * H;
    double dx = noise() * 23, dy = noise() * 13;
    CGContextSetGrayStrokeColor(c, noise() > 0 ? 1 : 0, .07 + .065 * noise());
    CGContextSetLineWidth(c, .86 + .76 * noise());
    CGContextMoveToPoint(c, x, y);
    CGContextAddQuadCurveToPoint(c, x + .5 * dx + noise() * 3, y + .5 * dy + noise() * 3, x + dx, y + dy);
    CGContextStrokePath(c);
  }

  CGContextRelease(c);

  /* The same upright row numbers run down both edges. */
  int width = (RULE - RAIL) * SCALE;
  c = CGBitmapContextCreate(numerals, width, H, 8, width, gray, kCGImageAlphaNone);
  CTFontRef font = CTFontCreateWithName(CFSTR("HelveticaNeue-Medium"), 6.35 * SCALE, NULL);
  CGContextSetGrayFillColor(c, 1, 1);

  for (int j = 0; j < ROWS; j++) {
    int number = j % 60 + 1;
    UniChar digits[2];
    digits[0] = 48 + number / 10;
    digits[1] = 48 + number % 10;
    CGGlyph glyphs[2];
    CTFontGetGlyphsForCharacters(font, digits, glyphs, 2);
    CGSize adv[2];
    CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, glyphs, adv, 2);
    double y = H - (2 + (j + .5) * STEP) * SCALE - .5 * CTFontGetCapHeight(font);
    CGPoint pos[] = {{width * .5 - adv[0].width, y}, {width * .5, y}};

    if (number < 10) {
      pos[1].x -= adv[1].width * .5;
    }

    int first = number < 10;
    CTFontDrawGlyphs(font, glyphs + first, pos + first, 2 - first, c);
  }

  CFRelease(font);
  CGContextRelease(c);
  CGColorSpaceRelease(gray);
}

static void printSheet() {
  paper();

  for (int j = 0; j < H; j++) {
    double y = (j + .5) / SCALE;
    double stripe = fmod(y - 2 + 2 * BAND, 2 * BAND);
    double dy = fmod(stripe + .5 * BAND, BAND) - .5 * BAND;
    double boundary = .51 * exp(-dy * dy / .21);
    int n = floor((y - 2) / BAND);
    double hy = y - 2 - (n + .5) * BAND - 1.8;

    for (int i = 0; i < W; i++) {
      double x = (i + .5) / SCALE;
      int right = i >= W / 2;
      double edge = right ? SHEET - x : x;
      double cloud = mottling(x / 33, y / 28);
      double pulp = mottling(x / 3.1, y / 1.8);
      double grain = 6 * noise() + 7 * pulp + 5 * cloud + 6 * mottling(x / 108, y / 94) + (fibres[j][i] - 128) * .86;
      double tone = edge >= RULE && stripe < BAND ? 1 + .1 * mottling(x / 15, y / 10) + .06 * cloud : 0;
      double ink = edge >= RULE ? boundary : 0;

      if (edge < RULE + 2) {
        double h = edge - RAIL;

        if (h >= 0 && edge < RULE) {
          int col = floor(h * SCALE);

          if (right) {
            col = (RULE - RAIL) * SCALE - 1 - col;
          }

          ink = .075 + .69 * numerals[j][col] / 255.;
        }

        ink += .66 * exp(-h * h / .14) + .74 * exp(-pow(edge - RULE, 2) / .16);

        if (fmod(y, 4.25) < 2.6) {
          grain -= 26 * exp(-pow(h + 1.6, 2) / .17) - 9 * exp(-pow(h + 2.1, 2) / .16);
        }

        if (fabs(dy) < .4 && h >= 0 && h < 1.7) {
          ink += .54;
        }
      }

      double r = 237 - 35 * tone + grain;
      double g = 233 - 11 * tone + grain;
      double b = 229 - 15 * tone + grain;
      // Graphite at 15% saturation. Keep the light sheet's fibre and punch positions.
      double dr = 25 + 18 * tone + grain * .48;
      double dg = 26 + 20 * tone + grain * .48;
      double db = 26 + 19 * tone + grain * .48;

      if (edge < RAIL) {
        /* Slightly ragged punch, dark backing, a crescent of the sheet underneath. */
        double shift = texture[right][(n + 61) % 60];
        double hx = x - (right ? SHEET - 13.5 : 13.5) - .6 * shift;
        double sy = hy + .55 * shift;
        double radius = 7.48 + .28 * shift + .58 * pulp + .26 * noise();
        double d = hypot(hx, sy) - radius;
        double lip = exp(-pow(d - .45, 2) / .34) * (1.1 * hx + 3.3 * sy - 5);
        double rim = lip * 1.6 + 9 * exp(-d * d / 2) - 5 * exp(-edge / 2);
        dr += rim;
        dg += rim;
        db += rim;
        grain += lip - 6 * exp(-d * d / 3.5) - 5 * exp(-edge / 2);
        r = 237 + grain;
        g = 233 + grain;
        b = 228 + grain;

        if (d < .4) {
          double rx = hx - (right ? -.42 : 1.5) - shift;
          double ry = sy - (right ? .55 : 1.8) + 2.3 * shift;
          double inner = hypot(rx, ry) - radius;
          double back = 24 + 8 * shift + grain * .49 + 4 * sy / 7 + 8 * pulp;
          double cut = fmin(1., fmax(0., .5 + inner * 1.8));
          double light = back + cut * (96 + 17 * inner + 12 * shift + grain * .8) + 27 * exp(-pow(d + .3, 2) / .17);
          double mix = fmin(1., fmax(0., .5 - 1.6 * d));
          r += mix * (light + 3 - r);
          g += mix * (light - g);
          b += mix * (light - 3 - b);
          double recess = .36 * light + cut * 7;
          dr += mix * (recess - dr);
          dg += mix * (recess - dg);
          db += mix * (recess - db);
        }

        double ax = fabs(hx), ay = fabs(sy);

        if (n == 1 && fabs(fmax(ax, ay) - 8.4) < .38) {
          ink = .65;
        }

        if (n == 0 && ((fabs(sy - 22) < .38 && ax < 4.4) || (fabs(sy - 22) < 4.4 && ax < .38))) {
          ink = .63;
        }
      }

      ink = fmin(1., ink * (1 + grain * .017));
      greenbar[j][i][0] = round(fmin(255, fmax(0, r + (76 - r) * ink)));
      greenbar[j][i][1] = round(fmin(255, fmax(0, g + (124 - g) * ink)));
      greenbar[j][i][2] = round(fmin(255, fmax(0, b + (110 - b) * ink)));
      graphite[j][i][0] = round(fmin(255, fmax(0, dr + (165 - dr) * ink)));
      graphite[j][i][1] = round(fmin(255, fmax(0, dg + (172 - dg) * ink)));
      graphite[j][i][2] = round(fmin(255, fmax(0, db + (169 - db) * ink)));
    }
  }
}

static int savePaper(const char* path, const Sheet& pixels) {
  // Match the profile's first 180 x 40 viewport before the session connects.
  constexpr int height = (40 * STEP + 4) * SCALE;
  static_assert(height <= H);
  CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, pixels, height * W * 3, NULL);
  CGImageRef image =
    CGImageCreate(W, height, 8, 24, 3 * W, rgb, kCGImageAlphaNone, provider, NULL, false, kCGRenderingIntentDefault);
  CFStringRef output = CFStringCreateWithCString(NULL, path, kCFStringEncodingUTF8);
  CFURLRef url = CFURLCreateWithFileSystemPath(NULL, output, kCFURLPOSIXPathStyle, false);
  CGImageDestinationRef dest = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, NULL);
  int dpi = SCALE * 72;
  CFNumberRef resolution = CFNumberCreate(NULL, kCFNumberIntType, &dpi);
  const void* keys[] = {kCGImagePropertyDPIWidth, kCGImagePropertyDPIHeight};
  const void* values[] = {resolution, resolution};
  CFDictionaryRef props =
    CFDictionaryCreate(NULL, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  CGImageDestinationAddImage(dest, image, props);

  bool saved = CGImageDestinationFinalize(dest);
  CFRelease(props);
  CFRelease(resolution);
  CFRelease(dest);
  CFRelease(url);
  CFRelease(output);
  CGImageRelease(image);
  CGDataProviderRelease(provider);
  CGColorSpaceRelease(rgb);

  if (!saved) {
    return 3;
  }

  printf("Grid: %d x %d px, %d dpi, row pitch %d pt, bands %d pt.\n", W, height, dpi, STEP, BAND);
  return 0;
}
