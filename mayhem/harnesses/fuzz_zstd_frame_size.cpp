// Fuzz the zstd frame/block header walker the zstdgpu CI runner uses to size GPU
// buffers (zstd/zstdgpu_ci_tests/zstd_frame_size.h).
#include "zstd_frame_size.h"

#include <cstdint>
#include <string>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    std::vector<uint8_t> in(data, data + size);
    std::string err;
    (void)zstdframe::GetLargestFrameCompressedSize(in.data(), in.size(), &err);
    err.clear();
    (void)zstdframe::GetLargestFrameDecompressedSize(in.data(), in.size(), &err);
    return 0;
}
