#include <CoreText/CoreText.h>
#include <algorithm>
#include <charconv>
#include <fstream>
#include <iostream>
#include <map>
#include <string>

using std::string;
using Tables = std::map<string, string>;
using Glyphs = std::map<unsigned, unsigned>;

// Pinfeed Mono has 2048 units per em. Each wide glyph occupies two cells.
constexpr int advance = 1229;
constexpr int pitch = 142;
constexpr int radius = 66;
constexpr int center = 776;

static string word(unsigned n) {
  string bytes(2, 0);
  bytes[0] = n >> 8;
  bytes[1] = n;
  return bytes;
}

static string dword(unsigned n) {
  return word(n >> 16) + word(n);
}

static string readFile(const char* path) {
  std::ifstream file(path);
  return string(std::istreambuf_iterator<char>{file}, {});
}

static string names(const string& license) {
  std::map<int, string> fields = {
    {0, license.substr(0, license.find("\n\n"))},
    {1, "Pinfeed CJK"},
    {2, "Regular"},
    {3, "1.000;NONE;PinfeedCJK-Regular"},
    {4, "Pinfeed CJK Regular"},
    {5, "Version 1.000"},
    {6, "PinfeedCJK-Regular"},
    {13, license},
    {14, "https://openfontlicense.org/open-font-license-official-text/"},
  };
  string records = word(0) + word(fields.size()) + word(6 + 12 * fields.size());
  string text;

  for (auto& [id, value] : fields) {
    auto field = CFStringCreateWithCString(nullptr, value.c_str(), kCFStringEncodingUTF8);
    auto length = CFStringGetLength(field);
    records += word(3) + word(1) + word(0x409) + word(id) + word(2 * length) + word(text.size());

    for (CFIndex i = 0; i < length; ++i) {
      text += word(CFStringGetCharacterAtIndex(field, i));
    }

    CFRelease(field);
  }

  return records + text;
}

// Format 12 maps both BMP characters and supplementary ideographs.
static string characterMap(const Glyphs& glyphs) {
  string groups;

  for (auto it = glyphs.begin(); it != glyphs.end();) {
    auto [start, id] = *it;
    unsigned last = start;
    ++it;

    while (it != glyphs.end() && it->first == last + 1 && it->second == id + last + 1 - start) {
      last = it->first;
      ++it;
    }

    groups += dword(start) + dword(last) + dword(id);
  }

  return word(0) + word(2) + word(0) + word(4) + dword(20) + word(3) + word(10) + dword(20) + word(12) + word(0) +
         dword(16 + groups.size()) + dword(0) + dword(groups.size() / 12) + groups;
}

static string bounds(int left, int bottom, int right, int top) {
  return word(left) + word(bottom) + word(right) + word(top);
}

// Store the 255 nonempty eight-dot patterns once. Eight quadratic control points form each round dot.
static string dotRow(int mask) {
  const int r = radius, k = radius * 2 / 5;
  const int dx[] = {-r, -k, k, r, r, k, -k, -r};
  const int dy[] = {k, r, r, k, -k, -r, -r, -k};
  int previousX = 0, previousY = 0, first = 8, last = 0, count = 0;
  string ends, x, y;

  for (int i = 0; i < 8; ++i) {
    if (!(mask & (128 >> i))) {
      continue;
    }

    first = std::min(i, first);
    last = i;
    ends += word(8 * ++count - 1);

    for (int j = 0; j < 8; ++j) {
      int px = i * pitch + dx[j];
      x += word(px - previousX);
      y += word(dy[j] - previousY);
      previousX = px;
      previousY = dy[j];
    }
  }

  string header = word(count) + bounds(first * pitch - r, -r, last * pitch + r, r);
  return header + ends + word(0) + string(8 * count, 0) + x + y;
}

// Each input byte selects one component. An empty ideographic space still advances by two cells.
static string matrix(const string& line, size_t start, unsigned base, int width) {
  int stride = width / advance;
  int left = width, right = 0, bottom = 2048, top = -512;
  string parts;

  for (int i = 0; i < 16 * stride; ++i) {
    auto at = line.data() + start + 2 * i;
    unsigned mask = 0;

    if (std::from_chars(at, at + 2, mask, 16).ptr != at + 2) {
      return {};
    }

    if (!mask) {
      continue;
    }

    int x = (width - (8 * stride - 1) * pitch) / 2 + (i % stride) * 8 * pitch;
    int y = center + 15 * pitch / 2 - (i / stride) * pitch;
    left = std::min(left, x + (__builtin_clz(mask) - 24) * pitch - radius);
    right = std::max(right, x + (7 - __builtin_ctz(mask)) * pitch + radius);
    top = std::max(top, y + radius);
    bottom = std::min(bottom, y - radius);
    parts += word(0x23) + word(base + mask) + word(x) + word(y);
  }

  if (parts.empty()) {
    return {};
  }

  parts[parts.size() - 7] = 3; // Clear MORE_COMPONENTS on the last pattern.
  return word(0xffff) + bounds(left, bottom, right, top) + parts;
}

static unsigned checksum(const string& bytes) {
  unsigned sum = 0;

  for (size_t i = 0; i < bytes.size(); ++i) {
    sum += (bytes[i] & 255u) << (24 - 8 * (i % 4));
  }

  return sum;
}

static bool save(Tables& tables) {
  // The ten tables from Pinfeed Mono, sorted by tag, with four-byte alignment.
  string directory = dword(0x10000) + word(10) + word(128) + word(3) + word(32);
  string body;
  size_t head = 0;

  for (auto& [tag, data] : tables) {
    if (tag == "head") {
      head = body.size();
    }

    directory += tag + dword(checksum(data)) + dword(172 + body.size()) + dword(data.size());
    body += data;
    body.resize((body.size() + 3) & ~size_t{3}, 0);
  }

  body.replace(head + 8, 4, dword(0xb1b0afba - checksum(directory) - checksum(body)));
  std::ofstream file("dist/PinfeedCJK-Regular.ttf", std::ios::binary);
  file << directory << body;
  file.close();
  return file.good();
}

int main() {
  auto source = CGDataProviderCreateWithFilename("theme/PinfeedMono-Regular.ttf");

  if (!source) {
    return 1;
  }

  auto font = CGFontCreateWithDataProvider(source);
  CGDataProviderRelease(source);

  if (!font || CGFontGetUnitsPerEm(font) != 2048) {
    return 1;
  }

  Tables tables;

  for (string tag : {"OS/2", "glyf", "head", "hhea", "hmtx", "loca", "maxp", "post"}) {
    unsigned key = 0;

    for (char byte : tag) {
      key = (key << 8) | byte;
    }

    auto data = CGFontCopyTableForTag(font, key);

    if (!data) {
      return 1;
    }

    auto first = CFDataGetBytePtr(data);
    tables[tag].assign(first, first + CFDataGetLength(data));
    CFRelease(data);
  }

  auto face = CTFontCreateWithGraphicsFont(font, 12, nullptr, nullptr);
  auto charset = CTFontCopyCharacterSet(face);
  Glyphs glyphs;

  for (UniChar ch = 32; ch < 0xffff; ++ch) {
    CGGlyph id;

    if (CFCharacterSetIsCharacterMember(charset, ch) && CTFontGetGlyphsForCharacters(face, &ch, &id, 1) && id) {
      glyphs[ch] = id;
    }
  }

  unsigned count = CGFontGetNumberOfGlyphs(font);
  CFRelease(charset);
  CFRelease(face);
  CGFontRelease(font);
  auto& outlines = tables["glyf"];
  auto& locations = tables["loca"];
  auto& metrics = tables["hmtx"];

  if (locations.size() != 4 * (count + 1) || metrics.size() != 4 * count) {
    return 1;
  }

  auto add = [&](const string& shape, int width) {
    outlines += shape;
    locations += dword(outlines.size());
    metrics += word(width) + (shape.empty() ? word(0) : shape.substr(2, 2));
    ++count;
  };

  unsigned base = count - 1;

  for (int mask = 1; mask < 256; ++mask) {
    add(dotRow(mask), advance);
  }

  std::ios::sync_with_stdio(false);
  string line;
  unsigned added = 0;

  while (std::getline(std::cin, line)) {
    size_t colon = line.find(':');

    if (colon != 4 && colon != 6) {
      return 1;
    }

    unsigned code = 0;
    auto start = line.data();
    size_t length = line.size() - colon - 1;

    if (std::from_chars(start, start + colon, code, 16).ptr != start + colon || code > 0x10ffff ||
        (length != 32 && length != 64) || count >= 65535 || !glyphs.emplace(code, count).second) {
      return 1;
    }

    int width = length == 32 ? advance : 2 * advance;
    auto shape = matrix(line, colon + 1, base, width);

    if (shape.empty() && code != 0x3000) {
      return 1;
    }

    add(shape, width);
    ++added;
  }

  string license = readFile("theme/cjk/OFL.txt");
  string mit = readFile("LICENSE");

  if (added != 47873 || license.empty() || mit.empty()) {
    std::cerr << "Incomplete font data or missing license.\n";
    return 1;
  }

  tables["cmap"] = characterMap(glyphs);
  tables["name"] = names(license + "\nPinfeed Mono source license\n" + mit);
  // Update the bounding box, bearings and maximum composite size in the inherited TrueType tables.
  int rightBearing = advance - (advance - 7 * pitch) / 2 - 7 * pitch - radius;
  int extent = advance + 15 * pitch / 2 + radius;
  tables["head"]
    .replace(8, 4, dword(0))
    .replace(36, 8, bounds(-radius, -452, extent, center + 15 * pitch / 2 + radius));
  tables["hhea"]
    .replace(10, 8, word(2 * advance) + word(-radius) + word(rightBearing) + word(extent))
    .replace(34, 2, word(count));
  tables["maxp"].replace(4, 2, word(count)).replace(10, 4, word(2048) + word(256)).replace(28, 4, word(32) + word(1));

  // CJK Unicode ranges, supplementary planes and East Asian code pages.
  auto& os = tables["OS/2"];
  os[42] |= 0x10;
  os[46] |= 0x2b;
  os[47] |= 0xdf;
  os[53] |= 0x16;
  os[57] |= 0x08;
  os.replace(66, 2, word(0xffff));
  os[79] |= 0x3e;

  if (!save(tables)) {
    return 1;
  }

  std::cout << "Pinfeed CJK: " << added << " additional characters.\n";
}
