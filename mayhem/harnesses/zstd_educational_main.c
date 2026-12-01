// File-input driver for the repo's vendored zstd educational decoder
// (zstd/ThirdParty/zstd_educational_decoder), the CPU reference zstdgpu_demo
// checks the GPU output against. The decoder calls exit(1) on malformed input by
// design, so this is an AFL file-input target rather than a libFuzzer harness:
// exit(1) is a clean rejection, a sanitizer report is a finding.
//   usage: zstd_educational <input.zst> [output]
#include "zstd_decompress.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Output cap when the frame does not declare its content size.
#define MAX_OUTPUT ((size_t)8 << 20)

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "usage: %s <input.zst> [output]\n", argv[0]);
        return 2;
    }
    FILE* f = fopen(argv[1], "rb");
    if (!f)
        return 2;
    size_t cap = 1 << 16, len = 0;
    unsigned char* src = malloc(cap);
    for (;;)
    {
        if (len == cap)
            src = realloc(src, cap *= 2);
        size_t n = fread(src + len, 1, cap - len, f);
        if (n == 0)
            break;
        len += n;
    }
    fclose(f);
    // Exactly-sized copy so reads past the end are caught.
    unsigned char* in = malloc(len ? len : 1);
    memcpy(in, src, len);
    free(src);

    size_t dst_len = ZSTD_get_decompressed_size(in, len);
    if (dst_len == (size_t)-1 || dst_len > MAX_OUTPUT)
        dst_len = MAX_OUTPUT;
    unsigned char* dst = malloc(dst_len ? dst_len : 1);
    size_t out = ZSTD_decompress(dst, dst_len, in, len);

    if (argc > 2)
    {
        FILE* o = fopen(argv[2], "wb");
        if (!o || fwrite(dst, 1, out, o) != out)
            return 3;
        fclose(o);
    }
    printf("decompressed %zu bytes\n", out);
    free(dst);
    free(in);
    return 0;
}
