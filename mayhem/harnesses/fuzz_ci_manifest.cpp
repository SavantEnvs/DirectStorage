// Fuzz the zstdgpu CI runner's JSON manifests (zstd/zstdgpu_ci_tests/adversarial_manifest.h):
// the input is written to a private temp file and loaded with both
// AdversarialManifest::LoadFromFile and PerfManifest::LoadFromFile (hand-rolled
// JSON parser), then the loaded globs are matched against a fixed set of paths.
// No state survives an input: the manifests are locals and the temp file is removed.
#include "adversarial_manifest.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unistd.h>
#include <vector>

static const std::vector<std::string> kFiles = {
    "content/example_single_file.zst",
    "content/example_family_042.zst",
    "content/example_dir/a.zst",
    "content/tiles_64KB/tile_0.zst",
    "content/latency_family_07.zst",
    "other.zst",
};

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    const char* tmp = getenv("TMPDIR");
    std::string path = std::string(tmp && *tmp ? tmp : "/tmp") + "/ci_manifest_XXXXXX";
    int fd = mkstemp(path.data());
    if (fd < 0)
        abort();
    size_t off = 0;
    while (off < size)
    {
        ssize_t n = write(fd, data + off, size - off);
        if (n <= 0)
            abort();
        off += static_cast<size_t>(n);
    }
    close(fd);

    const std::filesystem::path content("content");
    std::string err;
    AdversarialManifest adv;
    if (adv.LoadFromFile(path, err))
    {
        for (const auto& f : kFiles)
        {
            (void)adv.Match(f, content);
            (void)adv.Match(f, std::filesystem::path());
            (void)adv.MatchScenarioSkip("GbvSeq", "Contoso GPU 1", f, content);
        }
        (void)adv.CountCoverage(kFiles, content);
    }
    err.clear();
    PerfManifest perf;
    if (perf.LoadFromFile(path, err))
    {
        (void)perf.SelectFiles("latency", kFiles, content);
        (void)perf.SelectFiles("throughput", kFiles, content);
        (void)perf.CountCoverage(kFiles, content);
    }
    unlink(path.c_str());
    return 0;
}
