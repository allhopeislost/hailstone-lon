#include "lon_inflate.h"

#include <zlib.h>

#include <algorithm>
#include <limits>
#include <new>
#include <string>

namespace lon::inflate {

namespace {

// The first output buffer is a small multiple of the input (deflate rarely does better than this on the game's data),
// grown by doubling up to the caller's limit, so a small record never gets a large allocation.
constexpr std::size_t kInitialExpansion = 4;
constexpr std::size_t kMinInitialOutput = 4096;
constexpr std::size_t kGrowthFactor = 2;
constexpr std::size_t kMaxWindowBytes = std::numeric_limits<uInt>::max();

// Ends the zlib stream however the function returns.
struct StreamGuard {
    z_stream* stream;
    ~StreamGuard() { inflateEnd(stream); }
};

Result failure(std::string reason) {
    Result result;
    result.error = std::move(reason);
    return result;
}

std::string zlib_reason(const z_stream& zs, int code) {
    std::string text = "zlib error " + std::to_string(code);
    if (zs.msg != nullptr) text += std::string(" (") + zs.msg + ")";
    return text;
}

} // namespace

Result zlib_stream(std::span<const std::byte> input, std::size_t max_output) {
    if (input.size() > kMaxInputBytes) return failure("zlib input larger than zlib can take at once");
    try {
        z_stream zs{};
        zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(input.data())); // zlib does not write it
        zs.avail_in = static_cast<uInt>(input.size());
        if (inflateInit(&zs) != Z_OK) return failure("zlib could not start");
        StreamGuard guard{&zs};

        std::size_t initial = kMinInitialOutput;
        if (input.size() <= (std::numeric_limits<std::size_t>::max)() / kInitialExpansion) {
            initial = (std::max)(initial, input.size() * kInitialExpansion);
        }
        std::vector<std::byte> out((std::min)(initial, max_output));
        std::size_t produced = 0;
        // Once `out` holds max_output bytes, inflate writes into this one-byte probe: a byte landing here means the
        // stream is longer than the limit.
        Bytef probe = 0;

        for (;;) {
            bool probing = false;
            if (produced == out.size()) {
                if (out.size() < max_output) {
                    const std::size_t grown = out.size() <= max_output / kGrowthFactor ? out.size() * kGrowthFactor
                                                                                       : max_output;
                    out.resize((std::max)(grown, out.size() + 1));
                } else {
                    probing = true;
                }
            }
            if (probing) {
                zs.next_out = &probe;
                zs.avail_out = 1;
            } else {
                const std::size_t window = (std::min)(out.size() - produced, kMaxWindowBytes);
                zs.next_out = reinterpret_cast<Bytef*>(out.data() + produced);
                zs.avail_out = static_cast<uInt>(window);
            }
            const uInt in_before = zs.avail_in;
            const uInt out_before = zs.avail_out;
            const int code = ::inflate(&zs, Z_NO_FLUSH);
            const std::size_t written = out_before - zs.avail_out;
            if (probing && written != 0) {
                return failure("zlib stream inflates to more than " + std::to_string(max_output) + " bytes");
            }
            if (!probing) produced += written;
            if (code == Z_STREAM_END) break;
            if (code != Z_OK && code != Z_BUF_ERROR) return failure(zlib_reason(zs, code));
            if (zs.avail_in == 0 && zs.avail_out != 0) return failure("zlib stream ends early");
            if (zs.avail_in == in_before && written == 0) return failure("zlib stream makes no progress");
        }
        if (zs.avail_in != 0) return failure(std::to_string(zs.avail_in) + " bytes after the zlib stream");
        out.resize(produced);
        Result result;
        result.bytes = std::move(out);
        return result;
    } catch (const std::bad_alloc&) {
        return failure("out of memory while inflating");
    }
}

} // namespace lon::inflate
