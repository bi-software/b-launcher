#pragma once

#include <core/base/fs.hpp>
#include <core/base/strings.hpp>

#include <cstddef>
#include <string>
#include <string_view>

namespace CustomDownload::detail {

    inline int hexDigit(char c) {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    }

    // Decodes %XX escapes in a URL path segment. Unlike a query string, '+' is a literal plus sign in a path.
    inline std::string percentDecoded(std::string_view text) {
        std::string out;
        out.reserve(text.size());
        for (size_t i = 0; i < text.size(); i++) {
            if (text[i] == '%' && i + 2 < text.size() && hexDigit(text[i + 1]) >= 0 && hexDigit(text[i + 2]) >= 0) {
                out += (char) (hexDigit(text[i + 1]) * 16 + hexDigit(text[i + 2]));
                i += 2;
            } else {
                out += text[i];
            }
        }
        return out;
    }

    // Default file name for a download URL: the percent-decoded last path segment, made safe for the filesystem.
    inline std::string downloadName(std::string_view url) {
        std::string_view path = url.substr(0, url.find_first_of("?#"));
        size_t scheme = path.find("://");
        size_t start = scheme == std::string_view::npos ? 0 : scheme + 3;
        size_t slash = path.find('/', start);
        std::string_view name = slash == std::string_view::npos ? std::string_view() : path.substr(path.rfind('/') + 1);
        std::string decoded = percentDecoded(name);
        decoded = std::string(b_launcher_base::trim(b_launcher_base::fs::filter_filename(decoded)));
        while (!decoded.empty() && (decoded.back() == '.' || decoded.back() == ' ')) {
            decoded.pop_back();
        }
        return b_launcher_base::fs::safe_filename(decoded) ? decoded : std::string("download");
    }
}