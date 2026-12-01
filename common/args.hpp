// Minimaler Kommandozeilen-Parser: "--name wert" und "--schalter".
#pragma once

#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace arc {

class Args {
public:
    Args(int argc, char** argv) {
        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            if (a.rfind("--", 0) != 0) { positional_.push_back(a); continue; }
            a = a.substr(2);
            if (auto eq = a.find('='); eq != std::string::npos) {
                values_[a.substr(0, eq)] = a.substr(eq + 1);
            } else if (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) {
                values_[a] = argv[++i];
            } else {
                values_[a] = "";
            }
        }
    }

    bool has(const std::string& k) const { return values_.count(k) != 0; }

    std::string get(const std::string& k, const std::string& def = {}) const {
        auto it = values_.find(k);
        return it == values_.end() ? def : it->second;
    }

    int get_int(const std::string& k, int def) const {
        auto it = values_.find(k);
        if (it == values_.end() || it->second.empty()) return def;
        return std::atoi(it->second.c_str());
    }

    const std::vector<std::string>& positional() const { return positional_; }

private:
    std::map<std::string, std::string> values_;
    std::vector<std::string> positional_;
};

// "relay.example.com:8443" -> {"relay.example.com", "8443"}
inline std::pair<std::string, std::string> split_host_port(const std::string& s,
                                                           const std::string& def_port) {
    // IPv6 in eckigen Klammern: [::1]:8443
    if (!s.empty() && s.front() == '[') {
        auto close = s.find(']');
        if (close != std::string::npos) {
            std::string host = s.substr(1, close - 1);
            if (close + 1 < s.size() && s[close + 1] == ':') return {host, s.substr(close + 2)};
            return {host, def_port};
        }
    }
    auto colon = s.rfind(':');
    if (colon == std::string::npos || s.find(':') != colon) return {s, def_port};
    return {s.substr(0, colon), s.substr(colon + 1)};
}

}  // namespace arc
