#include <fstream>
#include <iostream>
#include <string>
#include <string_view>

// Preserve offsets, but hide comments and literals (including embedded newlines).
std::string codeOnly(std::string_view text) {
  std::string code(text);
  constexpr std::string_view digits = "0123456789abcdefABCDEF";

  for (size_t pos = 0; (pos = text.find_first_of("/\"'", pos)) != text.npos;) {
    auto tail = text.substr(pos);
    size_t end;
    char mask = ' ';

    if (tail.starts_with("//")) {
      end = text.find('\n', pos);
    } else if (tail.starts_with("/*")) {
      end = text.find("*/", pos + 2);

      if (end != text.npos) {
        end += 2;
      }
    } else if (tail[0] == '/' ||
               (tail[0] == '\'' && pos && digits.contains(text[pos - 1]) && !text.substr(0, pos).ends_with("u8"))) {
      ++pos;
      continue;
    } else if (tail[0] == '"' && pos && text[pos - 1] == 'R') {
      auto open = text.find('(', pos);
      auto close = ")" + std::string(text.substr(pos + 1, open - pos - 1)) + "\"";
      end = text.find(close, open);

      if (end != text.npos) {
        end += close.size();
      }

      mask = 'x';
    } else {
      end = pos + 1;

      while (end < text.size() && text[end] != tail[0]) {
        end += text[end] == '\\' ? 2 : 1;
      }

      ++end;
      mask = 'x';
    }

    while (pos < end && pos < text.size()) {
      code[pos++] = mask;
    }
  }

  return code;
}

// Like padding-around-blocks in JS, separate sibling statements, keeping comments with the following statement.
std::string padBlocks(std::string_view text) {
  auto code = codeOnly(text);
  auto newline = text.contains("\r\n") ? "\r\n" : "\n";
  std::string out;
  size_t copied = 0;
  size_t after = 0;
  bool block = false;
  bool control = false;
  bool doWhile = false;
  bool directive = false;
  bool disabled = false;

  for (size_t pos = 0; pos < text.size();) {
    auto start = pos;
    auto end = code.find('\n', pos);
    auto line = std::string_view(code).substr(start, end - start);
    auto original = text.substr(start, line.size());
    pos = end == code.npos ? code.size() : end + 1;
    auto first = line.find_first_not_of(" \t\r");

    if (first == line.npos) {
      if (original.contains("clang-format off")) {
        disabled = true;
      } else if (original.contains("clang-format on")) {
        disabled = false;
      }

      if (disabled || original.find_first_not_of(" \t\r") == original.npos) {
        after = 0;
      }

      continue;
    }

    line = line.substr(first, line.find_last_not_of(" \t\r") - first + 1);

    if (disabled || directive || line.starts_with('#')) {
      control = false;
      directive = line.ends_with('\\');
      after = 0;
      continue;
    }

    // A do-while ends at the semicolon, even if its condition spans several lines.
    if (doWhile || line.starts_with("} while ") || (line.starts_with("while ") && line.ends_with(';'))) {
      doWhile = !line.ends_with(';');
      block = !doWhile;
      after = block ? pos : 0;
      continue;
    }

    bool starts = line.starts_with("if ") || line.starts_with("for ") || line.starts_with("while ") ||
                  line.starts_with("switch ") || line == "do" || line == "do {" || line == "try {" || line == "{";
    bool sibling = !line.starts_with('}') && !line.starts_with("case ") && !line.starts_with("default:") &&
                   line != "else" && !line.starts_with("else ") && !line.starts_with("catch ");

    if (after && sibling && (block || starts)) {
      out += text.substr(copied, after - copied);
      out += newline;
      copied = after;
    }

    // InsertBraces leaves an empty control body as a single semicolon on its own line.
    if (line == ";" && control) {
      out += text.substr(copied, start + first - copied);
      out += "{}";
      copied = start + first + 1;
      block = true;
    } else {
      block = line == "}";
    }

    after = (block || line.ends_with(';')) ? pos : 0;
    control = !after && !line.ends_with('{') &&
              (control || starts || line.starts_with("} else") || line == "else" || line.starts_with("else if "));
  }

  out += text.substr(copied);
  return out;
}

int main(int argc, char** argv) {
  const bool check = argc > 1 && std::string_view(argv[1]) == "--check";
  bool differs = false;

  for (int i = check ? 2 : 1; i < argc; ++i) {
    std::ifstream input(argv[i]);

    if (!input) {
      std::cerr << "Cannot read " << argv[i] << '\n';
      return 1;
    }

    std::string text(std::istreambuf_iterator<char>{input}, {});
    auto result = padBlocks(text);

    if (text == result) {
      continue;
    }

    if (check) {
      std::cerr << argv[i] << ": block spacing differs, run make format\n";
      differs = true;
    } else if (!(std::ofstream(argv[i]) << result).flush()) {
      std::cerr << "Cannot write " << argv[i] << '\n';
      return 1;
    }
  }

  return differs ? 1 : 0;
}
