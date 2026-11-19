// Production transport: libcurl + mbedTLS from the devkitPro portlibs.
// Compiles to nothing until the switch-curl portlib is installed and
// the build defines CTTR_HAVE_CURL (QOL-UPDATE-DESIGN.md section 7) —
// so the tree builds identically before and after integration.
//
// Security posture (design section 9): HTTPS only, certificate
// verification ALWAYS on against the cacert.pem shipped beside the
// NRO, redirects followed (GitHub asset URLs 302 to storage), any
// HTTP >= 400 is a failure, downloads land in a .part file and are
// renamed only when complete.
#ifdef CTTR_HAVE_CURL

#include <cstdio>
#include <filesystem>
#include <string>

#include <curl/curl.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

#include "updater.hpp"

namespace cttr::update {
namespace {
bool g_net_ready = false;

bool net_init(const std::string &ca_path) {
    if (g_net_ready) return true;
#ifdef __SWITCH__
    // Lazy, once, guarded: a second socketInitializeDefault (the engine
    // or another module may own sockets already) is borrowed ownership,
    // not an error — the SPM dkserver lesson. We never socketExit.
    socketInitializeDefault();
#endif
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) return false;
    (void)ca_path;
    g_net_ready = true;
    return true;
}

size_t write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    return std::fwrite(ptr, size, nmemb, static_cast<FILE *>(userdata));
}
} // namespace

class CurlTransport : public Transport {
public:
    // ca_path: cacert.pem beside the NRO ("" = libcurl default store,
    // used by host builds only).
    explicit CurlTransport(std::string ca_path) : ca_path_(std::move(ca_path)) {}

    bool fetch_to_file(const std::string &url, const std::string &dest, long long *got) override {
        if (!net_init(ca_path_)) return false;
        std::string tmp = dest + ".part";
        FILE *f = std::fopen(tmp.c_str(), "wb");
        if (!f) return false;
        CURL *c = curl_easy_init();
        if (!c) {
            std::fclose(f);
            std::remove(tmp.c_str());
            return false;
        }
        struct curl_slist *hdr = nullptr;
        hdr = curl_slist_append(hdr, "Accept: application/vnd.github+json");
        curl_easy_setopt(c, CURLOPT_URL, url.c_str());
        curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdr);
        curl_easy_setopt(c, CURLOPT_USERAGENT, "cttr-nx-updater/" CTTR_NX_VERSION);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, &write_cb);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, f);
        curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
        curl_easy_setopt(c, CURLOPT_TIMEOUT, 600L);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L); // never off
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
        if (!ca_path_.empty()) curl_easy_setopt(c, CURLOPT_CAINFO, ca_path_.c_str());
        CURLcode rc = curl_easy_perform(c);
        long code = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
        curl_slist_free_all(hdr);
        curl_easy_cleanup(c);
        std::fclose(f);
        if (rc != CURLE_OK || code >= 400) {
            std::remove(tmp.c_str());
            return false;
        }
        std::error_code ec;
        auto size = std::filesystem::file_size(tmp, ec);
        if (ec) {
            std::remove(tmp.c_str());
            return false;
        }
        std::filesystem::rename(tmp, dest, ec);
        if (ec) return false;
        if (got) *got = (long long)size;
        return true;
    }

private:
    std::string ca_path_;
};

Transport *make_curl_transport(const std::string &ca_path) { return new CurlTransport(ca_path); }

} // namespace cttr::update

#endif // CTTR_HAVE_CURL
