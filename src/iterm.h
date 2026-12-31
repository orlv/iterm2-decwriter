#pragma once
#include <curl/curl.h>
#include <sys/poll.h>
#include <sys/stat.h>
#include <unistd.h>
#include <charconv>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <sstream>
#include <string>
#include <vector>

/* iTerm2 api.proto, wire types used by session geometry and profile properties. */
namespace iterm {
using std::string;
using std::string_view;

string varint(uint64_t value) {
  string out;

  while (value >= 128) {
    out += 128 | (value & 127);
    value >>= 7;
  }

  out += value;
  return out;
}

string field(unsigned key, const string& value) {
  return varint(8 * key + 2) + varint(value.size()) + value;
}

bool readInt(string_view& bytes, uint64_t& value) {
  value = 0;

  for (int shift = 0; shift <= 63 && !bytes.empty(); shift += 7) {
    uint64_t c = bytes.front() & 255;
    bytes.remove_prefix(1);
    value |= (c & 127) << shift;

    if (c < 128) {
      return true;
    }
  }

  return false;
}

struct Message {
  std::map<int, uint64_t> number;
  std::map<int, std::vector<string>> strings;

  explicit Message(string_view bytes) {
    uint64_t tag = 0, size = 0;

    while (!bytes.empty()) {
      if (!readInt(bytes, tag) || !tag) {
        break;
      }

      int key = tag >> 3;

      if ((tag & 7) == 0) {
        if (!readInt(bytes, number[key])) {
          break;
        }

        continue;
      }

      if ((tag & 7) != 2 || !readInt(bytes, size) || size > bytes.size()) {
        break;
      }

      strings[key].emplace_back(bytes.substr(0, size));
      bytes.remove_prefix(size);
    }
  }

  string get(int key) const {
    auto it = strings.find(key);

    if (it == strings.end()) {
      return {};
    }

    return it->second.front();
  }
};

class Client {
  CURL* ws = curl_easy_init();
  curl_socket_t fd = CURL_SOCKET_BAD;
  uint64_t seq = 0;

public:
  bool sessionsChanged = false;

  ~Client() {
    curl_easy_cleanup(ws);
  }

  bool connect(const string& support) {
    if (!ws) {
      return false;
    }

    string path = support + "/private/socket";
    struct stat st{};

    if (lstat(path.c_str(), &st) || !S_ISSOCK(st.st_mode) || st.st_uid != getuid()) {
      fprintf(stderr, "iTerm2 local API is unavailable.\n");
      return false;
    }

    /* Standard one-use iTerm2 authorization. Never put credentials in arguments or files. */
    FILE* pipe = popen("/usr/bin/osascript -e 'tell application id \"com.googlecode.iterm2\" "
                       "to request cookie and key for app named \"DECwriter\"'",
      "r");

    if (!pipe) {
      return false;
    }

    char buf[1024] = {};
    bool received = fgets(buf, sizeof buf, pipe);

    if (pclose(pipe) != 0 || !received) {
      return false;
    }

    string cookie, key;
    std::istringstream auth(buf);

    if (!(auth >> cookie >> key)) {
      fprintf(stderr, "iTerm2 authorization was not granted.\n");
      return false;
    }

    curl_slist* headers = nullptr;

    for (string header : std::vector<string>{"Origin: ws://localhost/",
           "x-iterm2-library-version: pinfeed 1.0",
           "Sec-WebSocket-Protocol: api.iterm2.com",
           "X-iTerm2-Advisory-Name: DECwriter",
           "X-iTerm2-Cookie: " + cookie,
           "X-iTerm2-Key: " + key}) {
      headers = curl_slist_append(headers, header.c_str());
    }

    curl_easy_setopt(ws, CURLOPT_URL, "ws://localhost/");
    curl_easy_setopt(ws, CURLOPT_PROXY, "");
    curl_easy_setopt(ws, CURLOPT_UNIX_SOCKET_PATH, path.c_str());
    curl_easy_setopt(ws, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(ws, CURLOPT_CONNECT_ONLY, 2L);
    curl_easy_setopt(ws, CURLOPT_TIMEOUT_MS, 5000L);
    auto result = curl_easy_perform(ws);
    curl_easy_setopt(ws, CURLOPT_HTTPHEADER, nullptr);
    curl_slist_free_all(headers);

    if (result != CURLE_OK) {
      long status = 0;
      curl_easy_getinfo(ws, CURLINFO_RESPONSE_CODE, &status);
      fprintf(stderr, "iTerm2 API handshake failed (%ld): %s\n", status, curl_easy_strerror(result));
      return false;
    }

    curl_easy_getinfo(ws, CURLINFO_ACTIVESOCKET, &fd);
    return fd != CURL_SOCKET_BAD;
  }

  [[noreturn]] void stop(const char* reason) {
    fprintf(stderr, "%s\n", reason);
    exit(EXIT_FAILURE);
  }

  /* A screen update wakes us early. The next RPC drains any queued
       notifications and reads the latest position, skipping stale frames. */
  void waitForUpdate(int milliseconds) {
    pollfd p{fd, POLLIN, 0};

    if (poll(&p, 1, milliseconds) < 0 && errno != EINTR) {
      stop("Could not wait for iTerm2");
    }
  }

  Message call(unsigned method, const string& body) {
    string req = varint(8) + varint(++seq) + field(method, body);
    size_t n = 0;

    if (curl_ws_send(ws, req.data(), req.size(), &n, 0, CURLWS_BINARY) != CURLE_OK || n != req.size()) {
      stop("Could not send to iTerm2");
    }

    string data;

    for (;;) {
      char block[16384];
      const curl_ws_frame* meta = nullptr;
      auto result = curl_ws_recv(ws, block, sizeof block, &n, &meta);

      if (result == CURLE_AGAIN) {
        pollfd p{fd, POLLIN, 0};

        if (poll(&p, 1, -1) > 0 || errno == EINTR) {
          continue;
        }

        stop("No response from iTerm2");
      }

      if (result != CURLE_OK || !meta || (meta->flags & CURLWS_CLOSE)) {
        stop("iTerm2 connection closed");
      }

      if (!(meta->flags & (CURLWS_BINARY | CURLWS_CONT))) {
        continue;
      }

      data.append(block, n);

      if (data.size() > 4194304) {
        stop("Invalid response size");
      }

      if (meta->bytesleft || (meta->flags & CURLWS_CONT)) {
        continue;
      }

      Message res(data);

      if (res.number[1] != seq) {
        // New session or a change to a watched session variable.
        Message note(res.get(1000));

        if (note.strings.count(6) || note.strings.count(12)) {
          sessionsChanged = true;
        }

        data.clear();
        continue;
      }

      if (!res.strings.count(method)) {
        stop("iTerm2 rejected the request");
      }

      return Message(res.get(method));
    }
  }
};
}
