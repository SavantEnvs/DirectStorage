// Round trip through the GDeflate public API: GDeflate::Compress (tile splitting +
// libdeflate gdeflate_compress) then GDeflate::Decompress; the result must equal
// the input. data[0] picks the compression level (1..12), the rest is the payload.
#include <GDeflate.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size < 2)
        return -1;
    const uint32_t level = GDeflate::MinimumCompressionLevel + data[0] % GDeflate::MaximumCompressionLevel;
    std::vector<uint8_t> payload(data + 1, data + size);

    size_t compSize = GDeflate::CompressBound(payload.size());
    std::vector<uint8_t> comp(compSize);
    if (!GDeflate::Compress(comp.data(), &compSize, payload.data(), payload.size(), level,
                            GDeflate::COMPRESS_SINGLE_THREAD))
    {
        fprintf(stderr, "GDeflate::Compress failed on %zu bytes\n", payload.size());
        abort();
    }
    comp.resize(compSize);

    std::vector<uint8_t> out(payload.size());
    if (!GDeflate::Decompress(out.data(), out.size(), comp.data(), comp.size(), 1))
    {
        fprintf(stderr, "GDeflate::Decompress rejected its own output\n");
        abort();
    }
    if (memcmp(out.data(), payload.data(), payload.size()) != 0)
    {
        fprintf(stderr, "GDeflate round trip mismatch (level %u, %zu bytes)\n", level, payload.size());
        abort();
    }
    return 0;
}
