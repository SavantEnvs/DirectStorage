// Fuzz GDeflate::Decompress (GDeflate/GDeflate/GDeflate.h) on a raw GDeflate tile stream:
// 8-byte TileStream header, tile offset table, then the GDeflate-coded tiles
// (libdeflate_gdeflate_decompress). The output buffer is sized the way a caller
// must size it: from the stream's own header (TileStream::GetUncompressedSize),
// exactly, so any write past the declared size is caught by ASan.
#include <GDeflate.h>
#include <TileStream.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

// Resource cap only (not a validity check): a 16-bit tile count allows ~4 GiB of
// declared output, far beyond libFuzzer's RSS limit.
static constexpr size_t kMaxOutput = 16u << 20;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    // Precondition: every GDeflate stream starts with the fixed 8-byte TileStream header
    // (TileStream.h: id, magic, numTiles, tileSizeIdx/lastTileSize), and a caller needs it to
    // size the output. NOTE: Decompress itself reads this header without checking inSize, so a
    // 1..7-byte input over-reads (a known, trivially-found defect, reported in the PR); skipping
    // those inputs keeps the fuzzer from stopping on it before it explores the tile decoder.
    if (size < sizeof(GDeflate::TileStream))
        return -1;
    GDeflate::TileStream header(0);
    memcpy(&header, data, sizeof(header));
    size_t outSize = header.GetUncompressedSize();
    if (outSize > kMaxOutput)
        return -1;
    if (outSize == 0)
        outSize = 1;
    // Copy the input to an exactly-sized heap buffer so reads past `size` are caught.
    std::vector<uint8_t> in(data, data + size);
    std::vector<uint8_t> out(outSize);
    GDeflate::Decompress(out.data(), out.size(), in.data(), in.size(), 1);
    return 0;
}
