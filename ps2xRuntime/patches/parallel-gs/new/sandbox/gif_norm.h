// Turns the runtime's packet-shaped GIF traffic back into the continuous per-path stream a real GS sees.
// The VIF1 interpreter forwards an IMAGE tag whose data lands in a later DMA chunk on its own, and then
// re-sends that data behind a synthesized IMAGE tag (its own renderer is packet based). A streaming GS
// (paraLLEl-GS) would take that synthesized tag as image data and lose sync for good, so it is removed.
#pragma once
#include <cstdint>
#include <cstring>

struct GifPathNormalizer
{
    uint32_t remainingQw = 0; // data quadwords still owed to the current tag
    bool inImage = false;

    // Returns the byte offset into data where forwarding should start (0 or 16).
    uint32_t Feed(const uint8_t *data, uint32_t bytes)
    {
        const uint32_t n = bytes / 16u;
        uint32_t pos = 0;
        uint32_t skip = 0;
        if (n && remainingQw && inImage)
        {
            uint64_t lo, hi;
            std::memcpy(&lo, data, 8);
            std::memcpy(&hi, data + 8, 8);
            const uint32_t nloop = uint32_t(lo & 0x7FFFu);
            const uint32_t flg = uint32_t((lo >> 58) & 3u);
            if (flg >= 2u && hi == 0 && nloop && nloop <= remainingQw && n == nloop + 1u && ((lo >> 16) & 0x3FFFFFFFFFFull) == 0)
            {
                skip = 1;
                pos = 1;
            }
        }
        while (pos < n)
        {
            if (remainingQw)
            {
                const uint32_t take = (n - pos) < remainingQw ? (n - pos) : remainingQw;
                pos += take;
                remainingQw -= take;
                continue;
            }
            uint64_t lo;
            std::memcpy(&lo, data + size_t(pos) * 16u, 8);
            ++pos;
            const uint32_t nloop = uint32_t(lo & 0x7FFFu);
            const uint32_t flg = uint32_t((lo >> 58) & 3u);
            uint32_t nreg = uint32_t((lo >> 60) & 0xFu);
            if (!nreg)
                nreg = 16;
            if (flg == 0)
                remainingQw = nloop * nreg;
            else if (flg == 1)
                remainingQw = (nloop * nreg + 1u) / 2u;
            else
                remainingQw = nloop;
            inImage = flg >= 2u;
        }
        return skip * 16u;
    }
};
