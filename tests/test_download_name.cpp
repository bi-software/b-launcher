#include "app/system/DownloadName.h"

#include <cstdio>
#include <string>

namespace {
    int failures = 0;

    void checkEq(const std::string& got, const std::string& want, const char* label) {
        if (got != want) {
            std::fprintf(stderr, "FAIL [%s]: got='%s', want='%s'\n", label, got.c_str(), want.c_str());
            ++failures;
        }
    }
}

int main() {
    using CustomDownload::detail::downloadName;
    using CustomDownload::detail::percentDecoded;

    // '+' is a literal plus sign in a URL path; only form-encoded query strings treat it as a space.
    checkEq(downloadName("https://cdn.example.com/files/sodium-fabric-0.5.8+mc1.20.1.jar"),
            "sodium-fabric-0.5.8+mc1.20.1.jar", "plus_in_filename");
    checkEq(downloadName("https://example.com/c++runtime-1.0+build2.zip"), "c++runtime-1.0+build2.zip", "plus_everywhere");
    checkEq(percentDecoded("a+b%2Bc%20d"), "a+b+c d", "percent_decoding");

    // Query string and fragment are not part of the file name; escapes in the path are decoded.
    checkEq(downloadName("https://example.com/files/pack%2B1.mrpack?download=1#top"), "pack+1.mrpack", "query_and_fragment");
    checkEq(downloadName("https://example.com/files/a%20b.zip"), "a b.zip", "escaped_space");
    checkEq(downloadName("https://example.com/files/100%25+pure.zip"), "100%+pure.zip", "percent_and_plus");

    // Invalid escapes stay as they are instead of being dropped.
    checkEq(percentDecoded("100%+pure%"), "100%+pure%", "invalid_escape_preserved");

    // Trailing dots and spaces are not valid Windows file name endings and are removed after decoding.
    checkEq(downloadName("https://example.com/files/name...%20"), "name", "trailing_dots_and_spaces");

    // URLs without a usable last path segment fall back to a safe generic name.
    checkEq(downloadName("https://example.com"), "download", "no_path");
    checkEq(downloadName("https://example.com/"), "download", "empty_segment");
    checkEq(downloadName("https://example.com/files/%20%2E"), "download", "only_trimmed");

    // Characters that are invalid in file names are still filtered out.
    checkEq(downloadName("https://example.com/files/a%3Ab%3Fc%2Ad.zip"), "abcd.zip", "invalid_chars_removed");

    if (failures != 0) {
        std::fprintf(stderr, "%d test(s) failed\n", failures);
        return 1;
    }
    std::printf("All download name tests passed.\n");
    return 0;
}