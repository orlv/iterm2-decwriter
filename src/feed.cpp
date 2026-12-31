#include "iterm.h"
#include "sheet.h"
#include <chrono>
#include <iomanip>
#include <set>
#include <sys/file.h>
#include <thread>

using namespace iterm;
using namespace std::chrono;
static const string background = "Background Image Location";
static const string separate = "Use Separate Colors for Light and Dark Mode";
static const string alternateScreen = "showingAlternateScreen";
static const string guid = "DE5A0DE8-06B4-41AF-AF16-0537DAAF4C34";
static constexpr auto noRestore = steady_clock::time_point::max();

struct Window {
  string session;
  int columns, rows;
};

static void collectPanes(Message pane, std::vector<Window>& out) {
  for (auto& link : pane.strings[2]) {
    Message child(link);

    if (!child.get(2).empty()) {
      collectPanes(Message(child.get(2)), out);
      continue;
    }

    Message session(child.get(1));
    Message grid(session.get(3));

    if (session.get(1).empty() || !grid.number[1] || !grid.number[2] || grid.number[1] > 1200 ||
        grid.number[2] > 1000) {
      continue;
    }

    Window view;
    view.session = session.get(1);
    view.columns = grid.number[1];
    view.rows = grid.number[2];
    out.push_back(view);
  }
}

static std::vector<Window> windows(Client& api) {
  auto res = api.call(106, "");
  std::vector<Window> out;

  for (auto& w : res.strings[1]) {
    Message window(w);

    for (auto& t : window.strings[1]) {
      Message tab(t);

      if (!window.get(5).empty() && tab.get(2) != window.get(5)) {
        continue;
      }

      collectPanes(Message(tab.get(3)), out);
    }
  }

  return out;
}

static string imageFor(Client& api, const string& id) {
  auto res = api.call(110, field(1, id) + field(2, "Guid") + field(2, "Original Guid") + field(2, background));
  string image;
  bool owned = false;

  for (auto& p : res.strings[3]) {
    Message property(p);

    if ((property.get(1) == "Guid" || property.get(1) == "Original Guid") && property.get(2) == "\"" + guid + "\"") {
      owned = true;
    }

    if (property.get(1) == background) {
      image = property.get(2);
    }
  }

  if (!owned) {
    return {};
  }

  if (image.find("Greenbar-60.png") == string::npos && image.find("Greenbar-40.png") == string::npos &&
      image.find("Graphite-60.png") == string::npos && image.find("Feed-") == string::npos) {
    return {};
  }

  return image;
}

struct Appearance {
  bool dark = false;
  bool native = false;
};

/* Read the shared profile, not the per-session image that we replace while scrolling.
   A pinned iTerm2 window theme can differ from the system appearance. */
static Appearance appearance(Client& api) {
  auto res = api.call(118, field(2, guid) + field(1, separate) + field(1, background));
  Message profile(res.get(1));
  bool automatic = false, dark = false;

  for (const auto& item : profile.strings[1]) {
    Message pair(item);

    if (pair.get(1) == separate) {
      automatic = pair.get(2) == "true" || pair.get(2) == "1";
    } else if (pair.get(1) == background) {
      dark = pair.get(2).find("Graphite-60.png") != string::npos;
    }
  }

  if (!automatic) {
    return {dark, false};
  }

  auto style = CFPreferencesCopyValue(
    CFSTR("AppleInterfaceStyle"), kCFPreferencesAnyApplication, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
  dark = style && CFEqual(style, CFSTR("Dark"));

  if (style) {
    CFRelease(style);
  }

  string theme = api.call(115, varint(40) + varint(1) + field(3, "effectiveTheme")).get(2);
  return {dark, theme.find(dark ? "dark" : "light") != string::npos};
}

static string palette(Client& api, Appearance mode) {
  string changes = field(5, field(1, separate) + field(2, mode.native ? "true" : "false"));

  if (mode.native) {
    return changes;
  }

  // Use the profile's own colors when the terminal's appearance is pinned.
  string suffix = mode.dark ? " (Dark)" : " (Light)";
  auto res = api.call(118, field(2, guid));
  Message profile(res.get(1));

  for (const auto& item : profile.strings[1]) {
    Message pair(item);
    string key = pair.get(1);

    if (key.size() <= suffix.size() || key.compare(key.size() - suffix.size(), suffix.size(), suffix)) {
      continue;
    }

    key.resize(key.size() - suffix.size());

    if (key == "Minimum Contrast" || key == "Foreground Color" || key == "Background Color" || key == "Bold Color" ||
        key == "Cursor Color" || key == "Cursor Text Color" || key == "Link Color" || key == "Selection Color" ||
        key == "Selected Text Color" || key.find("Ansi ") == 0) {
      changes += field(5, field(1, key) + field(2, pair.get(2)));
    }
  }

  return changes;
}

static int64_t lineCount(const string& json, string_view fieldName) {
  auto key = json.find(fieldName);

  if (key == string::npos) {
    return -1;
  }

  auto pos = json.find_first_not_of(" \t\r\n:", key + fieldName.size());

  if (pos == string::npos) {
    return -1;
  }

  int64_t count = 0;
  auto value = std::from_chars(json.data() + pos, json.data() + json.size(), count);
  return value.ec == std::errc() && count >= 0 ? count : -1;
}

static int firstRow(Client& api, const string& id, bool alternate) {
  auto res = api.call(112, field(3, id) + field(2, "number_of_lines"));
  string json = res.get(2);
  auto first = lineCount(json, "\"first_visible\"");

  if (first < 0) {
    return -1;
  }

  if (!alternate) {
    return first % ROWS;
  }

  /* Redrawing the alternate screen can add history without scrolling the viewport.
     Anchor row one to the live screen and follow manual scrolling into history. */
  auto history = lineCount(json, "\"history\"");
  auto overflow = lineCount(json, "\"overflow\"");

  if (history < 0 || overflow < 0) {
    return -1;
  }

  auto offset = first - overflow - history;
  return offset < 0 ? (offset % ROWS + ROWS) % ROWS : 0;
}

static void watchScreen(Client& api, const string& id, bool enable) {
  // Subscribe to screen updates and alternate screen transitions for this session.
  auto request = varint(16) + varint(enable) + varint(24);
  api.call(103, field(1, id) + request + varint(2));
  auto variable = field(1, alternateScreen) + varint(16) + varint(1) + field(3, id);
  api.call(103, request + varint(12) + field(6, variable));
}

static bool setImage(Client& api, const string& id, const string& path, const string& colors) {
  std::ostringstream json;
  json << std::quoted(path);
  auto body = field(1, id) + colors + field(5, field(1, background) + field(2, json.str()));

  if (!colors.empty()) {
    // Aspect Fit keeps the paper aligned when the window moves between 1x and 2x displays.
    body += field(5, field(1, "Background Image Mode") + field(2, "3"));
  }

  auto res = api.call(105, body);
  return res.number[1] == 0;
}

struct Feed {
  int columns = 0, rows = 0, first = -1;
  int written[2] = {0, 0};
  int side = 0;
  string session;
  bool alternate = false;
  bool recolor = true;
  steady_clock::time_point restore = noRestore;
};

/* A running iTerm2 keeps its default profile in memory. Wait for the
   dynamic profile watcher to load the new file before selecting its GUID. */
static int selectProfile(const string& support, const string& guid) {
  Client api;

  if (!api.connect(support)) {
    return 1;
  }

  const string request = field(1, field(3, field(1, guid))) + field(1, field(4, ""));

  for (int i = 0; i < 25; i++) {
    auto res = api.call(126, request);
    const auto& results = res.strings[1];

    if (results.size() != 2) {
      break;
    }

    if (Message(Message(results[1]).get(5)).get(1) == guid) {
      return 0;
    }

    std::this_thread::sleep_for(200ms);
  }

  fprintf(stderr, "iTerm2 could not select the requested profile.\n");
  return 1;
}

int main(int argc, char** argv) {
  if ((argc == 3 || argc == 4) && string(argv[1]) == "--print") {
    printSheet();
    int result = savePaper(argv[2], greenbar);

    if (result || argc == 3) {
      return result;
    }

    return savePaper(argv[3], graphite);
  }

  const string support = string(getenv("HOME")) + "/Library/Application Support/iTerm2";

  if (argc == 3 && string(argv[1]) == "--default") {
    return selectProfile(support, argv[2]);
  }

  if (argc != 1) {
    return 2;
  }

  const string folder = support + "/DECwriter/";
  int directory = open(folder.c_str(), O_RDONLY | O_DIRECTORY);

  if (directory < 0 || flock(directory, LOCK_EX | LOCK_NB)) {
    return 1;
  }

  Client api;

  for (int i = 0; i < 40 && access((support + "/private/socket").c_str(), F_OK); i++) {
    std::this_thread::sleep_for(250ms);
  }

  if (!api.connect(support)) {
    return 1;
  }

  // Prepare both sheets and wake on NOTIFY_ON_NEW_SESSION, even with no visible tabs.
  api.call(103, varint(16) + varint(1) + varint(24) + varint(6));
  printSheet();
  std::vector<Feed> feeds;
  auto refresh = steady_clock::now();
  auto checkTheme = refresh;
  Appearance theme;
  string colors;

  for (;;) {
    auto start = steady_clock::now();

    if (start >= refresh || api.sessionsChanged) {
      bool updateScreens = api.sessionsChanged;
      api.sessionsChanged = false;
      std::set<string> visible;

      if (start >= checkTheme) {
        auto next = appearance(api);

        if (colors.empty() || next.dark != theme.dark || next.native != theme.native) {
          theme = next;
          colors = palette(api, theme);

          for (auto& f : feeds) {
            f.first = -1;
            f.written[0] = f.written[1] = 0;
            f.restore = noRestore;
            f.recolor = true;
          }
        }

        checkTheme = start + 350ms;
      }

      for (auto& win : windows(api)) {
        auto image = imageFor(api, win.session);

        if (image.empty()) {
          continue;
        }

        visible.insert(win.session);
        auto slot = std::find_if(feeds.begin(), feeds.end(), [&](auto& f) {
          return f.session == win.session;
        });

        if (slot == feeds.end()) {
          slot = std::find_if(feeds.begin(), feeds.end(), [](auto& f) {
            return f.session.empty();
          });

          if (slot == feeds.end()) {
            feeds.emplace_back();
            slot = feeds.end() - 1;
          }

          slot->session = win.session;
          watchScreen(api, win.session, true);
          slot->first = -1;
          slot->recolor = true;
          slot->restore = noRestore;
          slot->side = image.find("-b.tif") != string::npos;
        }

        if (updateScreens || slot->first < 0) {
          auto screen = api.call(115, field(1, win.session) + field(3, alternateScreen)).get(2);
          slot->alternate = screen == "1" || screen == "true";
        }

        if (slot->columns != win.columns || slot->rows != win.rows) {
          slot->columns = win.columns;
          slot->rows = win.rows;
          slot->first = -1;
        }
      }

      for (auto& f : feeds) {
        if (!f.session.empty() && !visible.count(f.session)) {
          watchScreen(api, f.session, false);
          f.session.clear();
        }
      }

      refresh = steady_clock::now() + 180ms;
    }

    bool active = false, fast = false, updated = false;

    for (size_t i = 0; i < feeds.size(); i++) {
      auto& f = feeds[i];

      if (f.session.empty()) {
        continue;
      }

      active = true;
      int row = firstRow(api, f.session, f.alternate);

      if (row < 0 || api.sessionsChanged) {
        continue;
      }

      int side = 1 - f.side;
      /* Prepare the other file before the first scroll at a new width. */
      bool idle = row == f.first && start < f.restore;

      if (idle && f.written[side] == f.columns) {
        if (f.restore != noRestore) {
          fast = true;
        }

        continue;
      }

      bool moving = f.first >= 0 && row != f.first;
      string path = folder + "Feed-" + std::to_string(i + 1) + (side ? "-b.tif" : "-a.tif");

      const Sheet& pixels = theme.dark ? graphite : greenbar;

      if (!writeSheet(path, pixels, f.columns, f.rows, row, f.written[side] != f.columns, moving)) {
        fprintf(stderr, "Unable to save the background.\n");
        return 1;
      }

      f.written[side] = f.columns;

      if (idle) {
        continue;
      }

      if (imageFor(api, f.session).empty() || !setImage(api, f.session, path, f.recolor ? colors : "")) {
        watchScreen(api, f.session, false);
        f.session.clear();
        continue;
      }

      f.side = side;
      f.recolor = false;
      f.first = row;
      f.restore = moving ? steady_clock::now() + 320ms : noRestore;
      updated = true;
    }

    if (api.sessionsChanged) {
      continue;
    }

    if (!active) {
      api.waitForUpdate(600);
      refresh = {};
    } else if (updated) {
      std::this_thread::sleep_until(start + 16ms);
    } else {
      api.waitForUpdate(fast ? 8 : 24);
    }
  }
}
