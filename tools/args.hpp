#pragma once
// Minimal "--name value" command-line parsing for the stack's tools.

#include <cstdio>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>

namespace hft::tools {

class Args {
public:
  Args(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
      std::string key = argv[i];
      if (key.rfind("--", 0) != 0 || i + 1 >= argc) {
        throw std::invalid_argument("expected --name value, got '" + key + "'");
      }
      values_[key.substr(2)] = argv[++i];
    }
  }

  [[nodiscard]] std::string text(const std::string &name,
                                 const std::string &fallback) const {
    const auto it = values_.find(name);
    return it == values_.end() ? fallback : it->second;
  }

  [[nodiscard]] long long number(const std::string &name,
                                 long long fallback) const {
    const auto it = values_.find(name);
    if (it == values_.end())
      return fallback;
    std::size_t used = 0;
    const long long value = std::stoll(it->second, &used);
    if (used != it->second.size())
      throw std::invalid_argument("--" + name + " needs a number");
    return value;
  }

private:
  std::map<std::string, std::string> values_;
};

} // namespace hft::tools
