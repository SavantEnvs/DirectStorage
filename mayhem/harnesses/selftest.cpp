// Known-answer functional tests for the portable code the fuzz targets reach:
// GDeflate (compress/decompress), the zstd frame-size walker and the CI-runner
// JSON manifests. Built with normal flags by build.sh, run by test.sh.
// Prints one "PASS <name>" / "FAIL <name>: why" line per test.
//   usage: selftest <path to zstd/zstdgpu_ci_tests> <path to mayhem/testdata>
#include <GDeflate.h>
#include <TileStream.h>
#include "adversarial_manifest.h"
#include "zstd_frame_size.h"
#include "zstdgpu.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

static int g_failed = 0;

static void report(const std::string& name, bool ok, const std::string& why = "")
{
    if (ok)
        printf("PASS %s\n", name.c_str());
    else
    {
        printf("FAIL %s: %s\n", name.c_str(), why.c_str());
        ++g_failed;
    }
}

static std::vector<uint8_t> readFile(const std::string& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {});
}

static std::vector<uint8_t> makeData(size_t n, uint32_t seed)
{
    std::vector<uint8_t> v(n);
    uint32_t x = seed;
    for (size_t i = 0; i < n; ++i)
    {
        x = x * 1103515245u + 12345u;
        // compressible: small alphabet with runs
        v[i] = static_cast<uint8_t>('a' + ((x >> 16) % 6) + ((i / 37) % 3));
    }
    return v;
}

static void testGDeflate()
{
    const size_t sizes[] = {1, 1000, 65536, 70000, 200000};
    const uint32_t levels[] = {1, 9, 12};
    for (size_t n : sizes)
        for (uint32_t level : levels)
        {
            std::string name = "gdeflate_roundtrip_" + std::to_string(n) + "_l" + std::to_string(level);
            auto in = makeData(n, static_cast<uint32_t>(n + level));
            size_t compSize = GDeflate::CompressBound(n);
            std::vector<uint8_t> comp(compSize);
            if (!GDeflate::Compress(comp.data(), &compSize, in.data(), n, level, GDeflate::COMPRESS_SINGLE_THREAD))
            {
                report(name, false, "Compress returned false");
                continue;
            }
            GDeflate::TileStream hdr(0);
            memcpy(&hdr, comp.data(), sizeof(hdr));
            if (!hdr.IsValid() || hdr.id != GDeflate::kGDeflateId || hdr.GetUncompressedSize() != n ||
                hdr.numTiles != (n + GDeflate::kDefaultTileSize - 1) / GDeflate::kDefaultTileSize)
            {
                report(name, false, "bad TileStream header");
                continue;
            }
            if (n >= 1000 && compSize >= n * 3 / 4)
            {
                report(name, false, "compressible data did not compress: " + std::to_string(compSize));
                continue;
            }
            std::vector<uint8_t> out(n, 0xEE);
            bool ok = GDeflate::Decompress(out.data(), n, comp.data(), compSize, 4);
            report(name, ok && out == in, ok ? "output differs from input" : "Decompress returned false");
        }

    // A stream with a corrupted magic must be rejected.
    auto in = makeData(5000, 7);
    size_t compSize = GDeflate::CompressBound(in.size());
    std::vector<uint8_t> comp(compSize);
    GDeflate::Compress(comp.data(), &compSize, in.data(), in.size(), 5, 0);
    comp[1] ^= 0x55;
    std::vector<uint8_t> out(in.size());
    report("gdeflate_rejects_bad_magic", !GDeflate::Decompress(out.data(), out.size(), comp.data(), compSize, 1),
           "corrupted header accepted");
}

static void expectSizes(const std::string& name, const std::vector<uint8_t>& z, uint64_t comp, uint64_t decomp)
{
    std::string e1, e2;
    uint64_t c = zstdframe::GetLargestFrameCompressedSize(z.data(), z.size(), &e1);
    uint64_t d = zstdframe::GetLargestFrameDecompressedSize(z.data(), z.size(), &e2);
    report(name, c == comp && d == decomp,
           "got compressed=" + std::to_string(c) + " (" + e1 + ") decompressed=" + std::to_string(d) + " (" + e2 + ")");
}

static void testFrameSize(const std::string& td)
{
    auto text = readFile(td + "/text.zst");
    auto rle = readFile(td + "/rle.zst");
    auto multi = readFile(td + "/multi.zst");
    auto nums = readFile(td + "/nums5.zst");
    expectSizes("frame_size_text", text, text.size(), readFile(td + "/text.txt").size());
    expectSizes("frame_size_rle", rle, rle.size(), readFile(td + "/rle.txt").size());
    expectSizes("frame_size_multi", multi, text.size(), readFile(td + "/text.txt").size());
    expectSizes("frame_size_nums", nums, nums.size(), readFile(td + "/nums.txt").size());

    std::vector<uint8_t> trunc(text.begin(), text.begin() + text.size() / 2);
    std::string err;
    uint64_t c = zstdframe::GetLargestFrameCompressedSize(trunc.data(), trunc.size(), &err);
    report("frame_size_truncated_rejected", c == 0 && !err.empty(), "truncated stream gave " + std::to_string(c));
    std::vector<uint8_t> junk = {'n', 'o', 't', ' ', 'z', 's', 't', 'd'};
    err.clear();
    c = zstdframe::GetLargestFrameCompressedSize(junk.data(), junk.size(), &err);
    report("frame_size_bad_magic_rejected", c == 0 && !err.empty(), "junk gave " + std::to_string(c));
}

static void testZstdGpuParsers(const std::string& td)
{
    auto text = readFile(td + "/text.zst");
    auto multi = readFile(td + "/multi.zst");
    const uint32_t contentSize = static_cast<uint32_t>(multi.size());
    const uint32_t memSize = (contentSize + 3u) & ~3u;
    std::vector<uint32_t> mem(memSize / 4, 0);
    memcpy(mem.data(), multi.data(), multi.size());
    zstdgpu_CountFramesAndBlocksInfo fb{};
    zstdgpu_CountFramesAndBlocks(&fb, mem.data(), memSize, contentSize);
    report("zstdgpu_count_frames", fb.frameCount == 2 && fb.rawBlockCount + fb.rleBlockCount + fb.cmpBlockCount >= 2,
           "frames=" + std::to_string(fb.frameCount));
    if (fb.frameCount != 2)
    {
        report("zstdgpu_collect_frames", false, "skipped: wrong frame count");
        report("zstdgpu_frame_content_size", false, "skipped: wrong frame count");
        return;
    }
    std::vector<zstdgpu_OffsetAndSize> frames(2);
    std::vector<zstdgpu_FrameInfo> infos(2);
    zstdgpu_CollectFrames(frames.data(), infos.data(), 2, mem.data(), memSize, contentSize);
    report("zstdgpu_collect_frames",
           frames[0].offs == 0 && frames[0].size == text.size() && frames[1].offs == text.size() &&
               frames[1].offs + frames[1].size == contentSize,
           "frame0=" + std::to_string(frames[0].offs) + "+" + std::to_string(frames[0].size) + " frame1=" +
               std::to_string(frames[1].offs) + "+" + std::to_string(frames[1].size));
    report("zstdgpu_frame_content_size",
           infos[0].uncompSize == readFile(td + "/text.txt").size() && infos[1].uncompSize == readFile(td + "/rle.txt").size(),
           "uncomp0=" + std::to_string(infos[0].uncompSize) + " uncomp1=" + std::to_string(infos[1].uncompSize));
}

static void testManifests(const std::string& ci)
{
    std::string err;
    AdversarialManifest adv;
    bool ok = adv.LoadFromFile(ci + "/adversarial_manifest.sample.json", err);
    report("adversarial_load", ok && adv.Loaded() && adv.Size() == 3 && adv.ScenarioSkipCount() == 3,
           "ok=" + std::to_string(ok) + " size=" + std::to_string(adv.Size()) + " skips=" +
               std::to_string(adv.ScenarioSkipCount()) + " err=" + err);
    const std::filesystem::path content("/content");
    const AdversarialEntry* e = adv.Match("/content/<path>/example_family_123.zst", content);
    report("adversarial_match_bracket", e && e->pathGlob == "<path>/example_family_[0-9][0-9][0-9].zst" && e->expectedExitCode == 1,
           e ? e->pathGlob : "no match");
    report("adversarial_no_match_letters", adv.Match("/content/<path>/example_family_12a.zst", content) == nullptr,
           "matched a non-digit");
    e = adv.Match("/content/<path>/example_dir/x.zst", content);
    report("adversarial_match_star", e && e->pathGlob == "<path>/example_dir/*.zst", e ? e->pathGlob : "no match");
    const ScenarioSkip* s = adv.MatchScenarioSkip("GbvSeq", "Contoso GPU 1", "/content/a.zst", content);
    report("adversarial_scenario_skip", s && s->scenarioGlob == "Gbv*" && s->pathGlob.empty(), s ? s->scenarioGlob : "no match");
    report("adversarial_scenario_no_skip", adv.MatchScenarioSkip("Other", "Contoso", "/content/a.zst", content) == nullptr,
           "unexpected skip");
    std::vector<std::string> files = {"/content/<path>/example_single_file.zst", "/content/<path>/example_family_001.zst",
                                      "/content/other.zst"};
    report("adversarial_coverage", adv.CountCoverage(files, content) == 2, std::to_string(adv.CountCoverage(files, content)));

    err.clear();
    AdversarialManifest bad;
    std::string badPath = ci + "/does_not_exist.json";
    report("adversarial_missing_file", !bad.LoadFromFile(badPath, err) && !bad.Loaded() && !err.empty(), "missing file accepted");

    err.clear();
    PerfManifest perf;
    ok = perf.LoadFromFile(ci + "/perf_manifest.sample.json", err);
    report("perf_load", ok && perf.LatencyCount() == 2 && perf.ThroughputCount() == 1,
           "ok=" + std::to_string(ok) + " lat=" + std::to_string(perf.LatencyCount()) + " thr=" +
               std::to_string(perf.ThroughputCount()) + " err=" + err);
    std::vector<std::string> disc = {"/content/<path>/tiles_64KB/a.zst", "/content/<path>/latency_family_42.zst",
                                     "/content/<path>/tiles_64KB/b.zst", "/content/x.zst"};
    auto lat = perf.SelectFiles("latency", disc, content);
    auto thr = perf.SelectFiles("throughput", disc, content);
    report("perf_select_latency", lat.size() == 3 && lat[0] == disc[0] && lat[1] == disc[1] && lat[2] == disc[2],
           std::to_string(lat.size()));
    report("perf_select_throughput", thr.size() == 2 && thr[0] == disc[0] && thr[1] == disc[2], std::to_string(thr.size()));
    report("perf_select_unknown", perf.SelectFiles("bogus", disc, content).empty(), "unknown scenario selected files");
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        fprintf(stderr, "usage: %s <zstdgpu_ci_tests dir> <testdata dir>\n", argv[0]);
        return 2;
    }
    testGDeflate();
    testFrameSize(argv[2]);
    testZstdGpuParsers(argv[2]);
    testManifests(argv[1]);
    printf("SELFTEST DONE failed=%d\n", g_failed);
    return g_failed ? 1 : 0;
}
