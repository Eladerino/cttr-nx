// File transport for tests: serves files from a local "remote" folder,
// keyed by the URL's basename (the API URL .../releases/latest maps to
// <root>/latest). Lets the whole check/download pipeline run offline
// against a real captured API response. QOL-UPDATE-DESIGN.md section 9.
#include <cstdio>
#include <filesystem>
#include <string>

#include "updater.hpp"

namespace cttr::update {

class FileTransport : public Transport {
public:
    explicit FileTransport(std::string root) : root_(std::move(root)) {}
    bool fetch_to_file(const std::string &url, const std::string &dest, long long *got) override {
        std::string base = url.substr(url.find_last_of('/') + 1);
        std::error_code ec;
        std::string src = root_ + "/" + base;
        if (!std::filesystem::is_regular_file(src)) return false;
        std::string tmp = dest + ".part";
        if (!std::filesystem::copy_file(src, tmp, std::filesystem::copy_options::overwrite_existing, ec))
            return false;
        auto size = std::filesystem::file_size(tmp, ec);
        if (ec) return false;
        std::filesystem::rename(tmp, dest, ec);
        if (ec) return false;
        if (got) *got = (long long)size;
        return true;
    }

private:
    std::string root_;
};

Transport *make_file_transport(const std::string &root) { return new FileTransport(root); }

} // namespace cttr::update
