#pragma once
#include "grid.h"
#include <fcntl.h>
#include <string>
#include <vector>
#include <algorithm>
#include <unistd.h>

/* Both views share a file. Only its TIFF directory changes while scrolling. */
static bool writeSheet(
  const std::string& path, const Sheet& pixels, int columns, int rows, int first, bool resize, bool moving) {
  if (columns < 1 || columns > 1200 || rows < 1 || rows > 1000) {
    return false;
  }

  static_assert(SCALE == 2);
  int points = columns * 7 + 2 * MARGIN;
  int width = points * SCALE;
  constexpr int start = 16384, edge = MARGIN * SCALE, height = ROWS * STEP * SCALE;
  int full = 3 * width * height;
  ssize_t bytes = full + full / 4;
  int fd = open(path.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);

  if (fd < 0) {
    return false;
  }

  // ImageIO checks the uncompressed size even when tall windows reuse the same strips.
  ssize_t length = start + std::max<ssize_t>(bytes, 3 * width * (rows * STEP + 4) * SCALE);
  auto size = lseek(fd, 0, SEEK_END);

  if (size != length && ftruncate(fd, length)) {
    close(fd);
    return false;
  }

  if (resize || size < start + bytes) {
    std::vector<unsigned char> sheet(bytes);
    auto p = sheet.data();

    for (int y = 0; y < height; y++) {
      memcpy(p, pixels[y], 3 * edge);
      p += 3 * edge;
      int left = width - 2 * edge;

      while (left > 0) {
        int n = std::min(left, W - 2 * edge);
        memcpy(p, pixels[y] + edge, 3 * n);
        left -= n;
        p += 3 * n;
      }

      memcpy(p, pixels[y] + W - edge, 3 * edge);
      p += 3 * edge;
    }

    // Precompute the 1x scrolling view from the same top edge.
    auto dest = sheet.data() + full;

    for (int y = 0; y < height; y += 2) {
      auto a = sheet.data() + 3 * width * y;
      auto b = a + 3 * width;

      for (int x = 0; x < 3 * width; x += 6) {
        for (int k = x; k < x + 3; k++) {
          *dest++ = (a[k] + a[k + 3] + b[k] + b[k + 3] + 2) / 4;
        }
      }
    }

    if (pwrite(fd, sheet.data(), bytes, start) != bytes) {
      close(fd);
      return false;
    }
  }

  // Both resolutions cover the viewport, including the two 2 pt margins.
  uint32_t count = rows + 1;
  int scale = moving ? 1 : SCALE;
  width = points * scale;
  int step = STEP * scale, line = 3 * width * step;
  int margins = 4 * scale;
  int offset = moving ? start + full : start;
  std::vector<uint32_t> header(48 + count * 2);
  header[0] = 0x002a4949;
  header[1] = 10;
  header[2] = 12 << 16;
  int pos = 3;
  auto tag = [&](uint16_t id, uint16_t type, uint32_t size, uint32_t value) {
    header[pos++] = id + (type << 16);
    header[pos++] = size;
    header[pos++] = value;
  };
  tag(256, 4, 1, width);
  tag(257, 4, 1, rows * step + margins);
  tag(258, 3, 3, 168);
  tag(259, 3, 1, 1);
  tag(262, 3, 1, 2);
  tag(273, 4, count, 192);
  tag(277, 3, 1, 3);
  tag(278, 4, 1, step);
  tag(279, 4, count, 192 + count * 4);
  tag(282, 5, 1, 176);
  tag(283, 5, 1, 176);
  tag(296, 3, 1, 2);
  header[42] = 0x00080008;
  header[43] = 8;
  header[44] = scale * 72;
  header[45] = 1;

  for (unsigned j = 0; j < count; j++) {
    header[48 + j] = offset + line * ((first + j) % ROWS);
    header[48 + count + j] = j + 1 == count ? 3 * width * margins : line;
  }

  ssize_t len = header.size() * 4;
  bool ok = pwrite(fd, header.data(), len, 0) == len;
  close(fd);
  return ok;
}
