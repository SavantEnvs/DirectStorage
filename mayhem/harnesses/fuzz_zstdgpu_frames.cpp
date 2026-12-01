// Fuzz the zstdgpu CPU-side zstd stream parsers (zstd/zstdgpu/zstdgpu.h), in the order
// zstdgpu_tests / zstdgpu_demo call them before uploading a stream to the GPU:
// zstdgpu_CountFramesAndBlocks -> zstdgpu_CollectFrames -> zstdgpu_CollectBlocks (per
// frame) -> zstdgpu_CountCompressedLiteralsAndSequences. They walk frame, block, literal
// and sequence headers with zstdgpu_Forward_BitBuffer (zstdgpu_structs.h).
//
// The memory block is the input padded with zeros to a multiple of 4 bytes, as the API
// requires ("memoryBlockSize must be a multiple of 4 bytes, contentSizeInBytes must be
// the size of the actual compressed content"), in an exactly-sized heap buffer.
#include <cstdint>
#include <cstring>
#include <vector>

#include "zstdgpu.h"  // needs <stdint.h> first

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size == 0 || size > (1u << 24))
        return -1;
    const uint32_t contentSize = static_cast<uint32_t>(size);
    const uint32_t memSize = (contentSize + 3u) & ~3u;
    std::vector<uint32_t> mem(memSize / 4, 0);
    memcpy(mem.data(), data, size);

    zstdgpu_CountFramesAndBlocksInfo fb{};
    zstdgpu_CountFramesAndBlocks(&fb, mem.data(), memSize, contentSize);
    if (fb.frameCount == 0)
        return 0;

    std::vector<zstdgpu_OffsetAndSize> frames(fb.frameCount);
    std::vector<zstdgpu_FrameInfo> infos(fb.frameCount);
    zstdgpu_CollectFrames(frames.data(), infos.data(), fb.frameCount, mem.data(), memSize, contentSize);

    std::vector<zstdgpu_OffsetAndSize> raw(fb.rawBlockCount + 1), rle(fb.rleBlockCount + 1), cmp(fb.cmpBlockCount + 1);
    for (uint32_t i = 0; i < fb.frameCount; ++i)
        zstdgpu_CollectBlocks(raw.data(), rle.data(), cmp.data(), frames.data(), infos.data(), i, fb.frameCount,
                              mem.data(), memSize, contentSize);

    zstdgpu_CountLiteralAndSequenceInfo ls{};
    zstdgpu_CountCompressedLiteralsAndSequences(&ls, frames.data(), fb.frameCount, mem.data(), memSize);
    return 0;
}
