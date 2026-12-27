// Musashi in French, German, Spanish and Italian: the texts and pictures of the European disc in the American game.
//
// Both discs are built alike: directories of 48-byte entries (name, size, kind, sectors, place, packed, language) that point
// to files. ps2xLanguageBuild() makes one file of our own from the player's two discs: for each language the changed
// directory entries, and behind them the files they point to. While the game runs, a read of a directory gets the changed
// entries, and a read beyond the end of the disc is answered from that file. The game itself does not know.
//
// Texts (@CTD) are not taken over whole: the European game has a few lines more. Each American file gets the translated line
// in the place of the English one (kLangRuns), and the size of the boxes that the translators chose. Accented letters are
// written 0x99 xx in Europe; here they become the two-byte codes of the letters' places in the font (658..895, Japanese signs
// that nothing uses), and game_overrides.cpp gives them their width.
#include "ps2x_language.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

std::atomic<int> g_ps2xLanguage{0};

namespace
{
    namespace fs = std::filesystem;
    using Bytes = std::vector<uint8_t>;

    struct LangSrc { uint32_t sector, sectors, size, packed; };
    struct LangRun { uint16_t us, pal, count; };
    struct LangText { uint16_t file, palFile, firstRun, runs; LangSrc pal[6]; }; // American English, English, French, Spanish, German, Italian
    struct LangItem { const char *name; int kind; LangSrc us; LangSrc pal[6]; uint16_t firstText, texts; }; // 0 texts, 1 the European file as it is, 2 pictures of 256 colours for places of 16, 3 the font
    struct LangPlace { uint32_t sector; uint16_t entry, item; };
#include "musashi_languages.inl"
    constexpr size_t kItemCount = sizeof(kLangItems) / sizeof(kLangItems[0]), kPlaceCount = sizeof(kLangPlaces) / sizeof(kLangPlaces[0]);
    constexpr int kEuropean[kPs2xLanguageCount] = {0, 2, 4, 3, 5}; // our order -> LangItem::pal
    constexpr uint32_t kSector = 2048u, kBeyond = 0x400000u;       // sector 0 of the language file, far behind any disc
    constexpr char kMagic[8] = {'M', 'L', 'N', 'G', '0', '0', '0', '2'};

    struct Entry { uint32_t sector, entry; uint8_t record[48]; };  // of the language file, sorted by sector
    struct Head { char magic[8]; uint32_t fileSectors, first[kPs2xLanguageCount], count[kPs2xLanguageCount]; };

    uint32_t u32(const uint8_t *p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
    uint16_t u16(const uint8_t *p) { uint16_t v; std::memcpy(&v, p, 2); return v; }
    void put32(Bytes &b, size_t at, uint32_t v) { std::memcpy(b.data() + at, &v, 4); }
    void put16(Bytes &b, size_t at, uint16_t v) { std::memcpy(b.data() + at, &v, 2); }

    // ---- the game's packing (ExpandData, 0x102b08): blocks of 4096 bytes, each for itself. A 1 bit and a byte, or a 0 bit,
    // the place (never 0) in a ring of the last 256 bytes and the length - 2 in 4 bits. Place 0: end.
    bool unpack(const Bytes &in, Bytes &out, size_t size)
    {
        out.clear();
        out.reserve(size + 64);
        for (size_t block = 0; block < in.size(); block += 4096)
        {
            const uint8_t *p = in.data() + block;
            const size_t bits = std::min<size_t>(4096, in.size() - block) * 8;
            size_t at = 0;
            uint8_t ring[256] = {}, w = 1;
            const auto take = [&](int n) { uint32_t v = 0; while (n--) { v = v << 1 | (p[at >> 3] >> (7 - (at & 7)) & 1u); ++at; } return v; };
            while (at + 9 <= bits && out.size() < size + 32)
            {
                if (take(1))
                    out.push_back(ring[w++] = static_cast<uint8_t>(take(8)));
                else
                {
                    uint8_t from = static_cast<uint8_t>(take(8));
                    if (from == 0 || at + 4 > bits)
                        break;
                    for (uint32_t n = take(4) + 2; n; --n)
                        out.push_back(ring[w++] = ring[from++]);
                }
            }
        }
        if (out.size() < size)
            return false;
        out.resize(size);
        return true;
    }

    Bytes pack(const Bytes &in)
    {
        Bytes out;
        size_t i = 0;
        while (i < in.size())
        {
            const size_t block = out.size(), first = i;
            out.resize(block + 4096, 0);
            size_t at = 0;
            const auto give = [&](uint32_t v, int n) { while (n--) { out[block + (at >> 3)] |= static_cast<uint8_t>((v >> n & 1u) << (7 - (at & 7))); ++at; } };
            while (i < in.size() && at + 13 + 9 <= 4096 * 8 && i - first < 40000) // no block of the discs holds more
            {
                size_t best = 0, dist = 0;
                const size_t back = std::min<size_t>(255, i - first), most = std::min<size_t>(17, in.size() - i);
                for (size_t d = 2; d <= back && best < most; ++d)
                {
                    if ((((i - first) + 1 - d) & 255u) == 0u)
                        continue; // that place means "end"
                    const size_t limit = std::min(most, d);
                    size_t n = 0;
                    while (n < limit && in[i - d + n] == in[i + n])
                        ++n;
                    if (n > best)
                        best = n, dist = d;
                }
                if (best >= 2)
                {
                    give(0, 1);
                    give(static_cast<uint32_t>((i - first) + 1 - dist) & 255u, 8);
                    give(static_cast<uint32_t>(best) - 2u, 4);
                    i += best;
                }
                else
                {
                    give(1, 1);
                    give(in[i++], 8);
                }
            }
            give(0, 9);
            if (i >= in.size() && at <= 2048 * 8)
                out.resize(block + 2048);
        }
        return out;
    }

    // ---- a bundle of files: 32-byte entries (name[16], place, 2 numbers, size)
    struct Part { uint8_t head[32]; Bytes data; };
    bool readBundle(const Bytes &b, std::vector<Part> &parts)
    {
        parts.clear();
        size_t limit = b.size();
        for (size_t at = 0; at + 32 <= limit && b[at]; at += 32)
        {
            const size_t place = u32(&b[at + 16]), size = u32(&b[at + 28]);
            if (place < 32 || place + size > b.size())
                return false;
            limit = std::min(limit, place);
            Part p;
            std::memcpy(p.head, &b[at], 32);
            p.data.assign(b.begin() + static_cast<std::ptrdiff_t>(place), b.begin() + static_cast<std::ptrdiff_t>(place + size));
            parts.push_back(std::move(p));
        }
        return !parts.empty();
    }
    Bytes writeBundle(std::vector<Part> &parts, size_t headSize)
    {
        Bytes b(headSize, 0);
        for (size_t i = 0; i < parts.size(); ++i)
        {
            b.resize((b.size() + 15) & ~size_t(15), 0);
            const uint32_t place = static_cast<uint32_t>(b.size()), size = static_cast<uint32_t>(parts[i].data.size());
            std::memcpy(parts[i].head + 16, &place, 4);
            std::memcpy(parts[i].head + 28, &size, 4);
            b.insert(b.end(), parts[i].data.begin(), parts[i].data.end());
            std::memcpy(b.data() + i * 32, parts[i].head, 32);
        }
        b.resize((b.size() + 15) & ~size_t(15), 0);
        return b;
    }

    // A TIM2 picture of 256 colours, drawn with the 16 colours of the American one.
    bool sixteenColours(Bytes &american, const Bytes &european)
    {
        struct Tim { size_t colours, pixels, count; int width, height, kind, order; };
        const auto open = [](const Bytes &b, Tim &t)
        {
            if (b.size() < 64 || std::memcmp(b.data(), "TIM2", 4))
                return false;
            const size_t p = 16, head = u16(&b[p + 12]), image = u32(&b[p + 8]), palette = u32(&b[p + 4]);
            t = {p + head + image, p + head, u16(&b[p + 14]), u16(&b[p + 20]), u16(&b[p + 22]), b[p + 19], b[p + 18]};
            return t.colours + palette <= b.size() && t.pixels + image <= b.size() && palette >= t.count * 4u && (t.order & 0x1F) == 3;
        };
        Tim a, e;
        if (!open(american, a) || !open(european, e) || a.width != e.width || a.height != e.height || a.kind != 4 || e.kind != 5 || a.count != 16 || e.count != 256)
            return false;
        uint8_t to[256];
        for (int i = 0; i < 256; ++i)
        {
            const int at = (e.order & 0x80) ? i : (i & ~0x18) | ((i & 8) << 1) | ((i & 16) >> 1);
            const uint8_t *c = &european[e.colours + static_cast<size_t>(at) * 4];
            int best = 1 << 30;
            for (int k = 0; k < 16; ++k)
            {
                const uint8_t *d = &american[a.colours + static_cast<size_t>(k) * 4];
                int sum = (c[3] - d[3]) * (c[3] - d[3]) * 4;
                for (int q = 0; q < 3; ++q)
                    sum += (c[q] * c[3] / 128 - d[q] * d[3] / 128) * (c[q] * c[3] / 128 - d[q] * d[3] / 128);
                if (sum < best)
                    best = sum, to[i] = static_cast<uint8_t>(k);
            }
        }
        for (size_t i = 0; i < static_cast<size_t>(a.width) * static_cast<size_t>(a.height) / 2; ++i)
            american[a.pixels + i] = static_cast<uint8_t>(to[european[e.pixels + i * 2]] | to[european[e.pixels + i * 2 + 1]] << 4);
        return true;
    }

    // ---- texts
    struct Texts
    {
        const Bytes *b = nullptr;
        uint32_t boxes = 0, count = 0, table = 0, pool = 0;
        bool open(const Bytes &d)
        {
            if (d.size() < 16 || std::memcmp(d.data(), "@CTD", 4))
                return false;
            b = &d;
            boxes = u16(&d[4]);
            count = u16(&d[6]);
            table = u32(&d[8]);
            pool = u32(&d[12]);
            if (table < 16 + boxes * 48 || table + count * 4 > d.size() || pool > d.size())
                return false;
            for (uint32_t i = 0; i < count; ++i)
                if (place(i) >= d.size() || !std::memchr(&d[place(i)], 0, d.size() - place(i)))
                    return false;
            return true;
        }
        size_t place(uint32_t i) const { return size_t(pool) + u32(&(*b)[table + i * 4]); }
        std::string line(uint32_t i) const { return reinterpret_cast<const char *>(&(*b)[place(i)]); }
    };

    // Two-byte code of a sign of the font, as the game counts them.
    void sign(std::string &out, uint32_t glyph)
    {
        const uint32_t row = glyph / 188u, k = glyph % 188u;
        out += static_cast<char>(row < 3u ? 0x81u + row : 0x88u + row - 3u);
        out += static_cast<char>(k < 63u ? 0x40u + k : 0x41u + k);
    }

    std::string fromEurope(std::string t)
    {
        std::string out;
        for (size_t i = 0; i < t.size(); ++i)
        {
            const uint8_t c = static_cast<uint8_t>(t[i]);
            if (c == 0x99u && i + 1 < t.size())
            {
                const uint8_t d = static_cast<uint8_t>(t[++i]);
                sign(out, d == 0xB7u ? 62u : 0x272u + d);
            }
            else
            {
                out += static_cast<char>(c);
                if (c >= 0x80u && i + 1 < t.size())
                    out += t[++i];
            }
        }
        // The list of saved games: the American game knows neither the difficulty nor the area.
        if (const size_t mode = out.find("%mode"); mode != std::string::npos)
        {
            const size_t time = out.find("%m", 0);
            out.erase(time + 2, mode + 5 - time - 2);
        }
        if (const size_t area = out.find("%area"); area != std::string::npos)
        {
            const size_t line = out.rfind('\n', area);
            size_t end = area + 5;
            while (end < out.size() && out[end] == ' ')
                ++end;
            if (line != std::string::npos)
                out.erase(end < out.size() ? line + 1 : line, end - (end < out.size() ? line + 1 : line));
        }
        return out;
    }

    // The American file with the translated lines. en, en2: the same file in the two English versions of Europe.
    bool translate(const Bytes &american, const Bytes &en, const Bytes &en2, const Bytes &foreign, const LangText &t, Bytes &out)
    {
        Texts a, e, e2, f;
        if (!a.open(american) || !e.open(en) || !e2.open(en2) || !f.open(foreign))
            return false;
        std::vector<int> to(a.count, -1);
        for (int r = t.firstRun; r < t.firstRun + t.runs; ++r)
            for (uint32_t k = 0; k < kLangRuns[r].count; ++k)
                if (kLangRuns[r].us + k < a.count && kLangRuns[r].pal + k < f.count)
                    to[kLangRuns[r].us + k] = static_cast<int>(kLangRuns[r].pal + k);
        out.assign(american.begin(), american.begin() + a.pool);
        // Boxes: place, size, letters. Where America and Europe agree in English, the translators' value counts.
        std::unordered_map<uint32_t, uint32_t> boxAt;
        for (uint32_t j = 0; j < std::min({e.boxes, e2.boxes, f.boxes}); ++j)
            boxAt[u32(&en[16 + j * 48 + 16])] = j;
        for (uint32_t i = 0; i < a.boxes; ++i)
        {
            const size_t at = 16 + i * 48;
            const uint32_t line = u32(&american[at + 16]);
            const auto j = line < a.count && to[line] >= 0 ? boxAt.find(static_cast<uint32_t>(to[line])) : boxAt.end();
            if (j == boxAt.end())
                continue;
            const size_t ej = 16 + j->second * 48;
            for (int k : {11, 12, 13, 14, 15, 16, 17, 19, 21})
            {
                const uint16_t us = u16(&american[at + k * 2]), v = u16(&foreign[ej + k * 2]);
                if (us == u16(&en[ej + k * 2]) || us == u16(&en2[ej + k * 2]))
                    put16(out, at + k * 2, v);
                else if (k == 13 || k == 14)
                    put16(out, at + k * 2, std::max(us, v));
            }
        }
        // Behind some lines stands the name of their voice; it stays with the line.
        std::vector<size_t> places;
        for (uint32_t i = 0; i < a.count; ++i)
            places.push_back(a.place(i));
        std::sort(places.begin(), places.end());
        for (uint32_t i = 0; i < a.count; ++i)
        {
            const std::string own = a.line(i), text = to[i] < 0 ? own : fromEurope(f.line(static_cast<uint32_t>(to[i])));
            put32(out, a.table + i * 4, static_cast<uint32_t>(out.size()) - a.pool);
            out.insert(out.end(), text.begin(), text.end());
            out.resize((out.size() + 1 + 3) & ~size_t(3), 0);
            const auto next = std::upper_bound(places.begin(), places.end(), a.place(i));
            const size_t from = a.place(i) + ((own.size() + 1 + 3) & ~size_t(3)), end = next == places.end() ? american.size() : *next;
            if (from < end && std::any_of(american.begin() + static_cast<std::ptrdiff_t>(from), american.begin() + static_cast<std::ptrdiff_t>(end), [](uint8_t c) { return c != 0; }))
                out.insert(out.end(), american.begin() + static_cast<std::ptrdiff_t>(from), american.begin() + static_cast<std::ptrdiff_t>(end));
        }
        return true;
    }

    struct Image
    {
        std::ifstream in;
        std::map<uint32_t, Bytes> kept; // archives with several files
        bool raw(const LangSrc &s, Bytes &out)
        {
            out.resize(size_t(s.sectors) * kSector);
            in.clear();
            in.seekg(static_cast<std::streamoff>(uint64_t(s.sector) * kSector));
            in.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(out.size()));
            return static_cast<size_t>(in.gcount()) == out.size();
        }
        bool file(const LangSrc &s, Bytes &out)
        {
            if (const auto k = kept.find(s.sector); k != kept.end())
            {
                out = k->second;
                return true;
            }
            Bytes b;
            if (!raw(s, b))
                return false;
            if (!s.packed)
            {
                b.resize(s.size);
                out = std::move(b);
            }
            else if (!unpack(b, out, s.size))
                return false;
            kept[s.sector] = out;
            return true;
        }
    };

    // ---- while the game runs
    struct Open
    {
        std::mutex lock;
        std::ifstream in;
        std::vector<Entry> entries;
    } g_open;
}

std::string ps2xLanguageBuild(const fs::path &american, const fs::path &european, const fs::path &out, std::atomic<uint64_t> &at, std::atomic<uint64_t> &all,
                              const std::atomic<bool> &stop)
{
    const std::string kOther = "The languages on that disc image are\nnot the expected ones, or it is damaged.";
    Image us, pal;
    us.in.open(american, std::ios::binary);
    pal.in.open(european, std::ios::binary);
    if (!us.in || !pal.in)
        return "The disc image cannot be opened.";
    std::error_code ec;
    const fs::path part = fs::path(out).concat(".part");
    fs::create_directories(out.parent_path(), ec);
    std::ofstream file(part, std::ios::binary | std::ios::trunc);
    if (!file)
        return "The language file cannot be written.\nIs the folder write-protected?";
    struct Cleaner { fs::path p; ~Cleaner() { std::error_code e; if (!p.empty()) fs::remove(p, e); } } cleaner{part};
    Head head{};
    std::memcpy(head.magic, kMagic, 8);
    // Room for the head and all entries first, the files behind them.
    uint32_t sector = static_cast<uint32_t>((sizeof(Head) + sizeof(Entry) * kPlaceCount * (kPs2xLanguageCount - 1) + kSector - 1) / kSector);
    std::vector<Entry> entries;
    const auto store = [&](Bytes &b) // returns its sector in the file
    {
        b.resize((b.size() + kSector - 1) / kSector * kSector, 0);
        const uint32_t s = sector;
        file.seekp(static_cast<std::streamoff>(uint64_t(s) * kSector));
        file.write(reinterpret_cast<const char *>(b.data()), static_cast<std::streamsize>(b.size()));
        sector += static_cast<uint32_t>(b.size() / kSector);
        return s;
    };
    at.store(0);
    all.store(kItemCount * (kPs2xLanguageCount - 1));
    LangSrc font{};
    for (int lang = 1; lang < kPs2xLanguageCount; ++lang)
    {
        const int pl = kEuropean[lang];
        std::vector<LangSrc> made(kItemCount);
        for (size_t i = 0; i < kItemCount; ++i, at.fetch_add(1))
        {
            if (stop.load())
                return "Stopped.";
            const LangItem &it = kLangItems[i];
            Bytes own, b;
            std::vector<Part> parts, more;
            if (it.kind == 1)
            {
                const LangSrc &s = it.pal[pl];
                if (s.sectors == 0)
                    continue; // this language has none of its own
                if (!pal.raw(s, b) || (s.packed && !unpack(b, own, s.size)))
                    return kOther;
                made[i] = LangSrc{store(b), s.sectors, s.size, s.packed};
                continue;
            }
            if (it.kind == 3 && font.sectors)
            {
                made[i] = font;
                continue;
            }
            if (!us.file(it.us, own) || !readBundle(own, parts))
                return "The American disc image is damaged.";
            size_t headSize = own.size();
            for (const Part &p : parts)
                headSize = std::min<size_t>(headSize, u32(p.head + 16));
            if (it.kind == 0)
            {
                for (int t = it.firstText; t < it.firstText + it.texts; ++t)
                {
                    const LangText &x = kLangTexts[t];
                    Bytes f[3], done;
                    const int which[3] = {0, 1, pl};
                    for (int k = 0; k < 3; ++k)
                    {
                        if (!pal.file(x.pal[which[k]], b) || !readBundle(b, more) || x.palFile >= more.size())
                            return kOther;
                        f[k] = std::move(more[x.palFile].data);
                    }
                    if (x.file >= parts.size() || !translate(parts[x.file].data, f[0], f[1], f[2], x, done))
                        return kOther;
                    parts[x.file].data = std::move(done);
                }
            }
            else if (it.kind == 2)
            {
                if (!pal.file(it.pal[pl], b) || !readBundle(b, more) || more.size() != parts.size())
                    return kOther;
                for (size_t k = 0; k < parts.size(); ++k)
                    if (!sixteenColours(parts[k].data, more[k].data))
                        return kOther;
            }
            else
            {
                // The accented letters, in both widths: signs 658..895.
                if (!pal.file(it.pal[pl], b) || !readBundle(b, more) || parts.back().data.size() < 896 * 128 || more.back().data.size() < 896 * 128)
                    return kOther;
                std::copy(more.back().data.begin() + 658 * 128, more.back().data.begin() + 896 * 128, parts.back().data.begin() + 658 * 128);
            }
            Bytes whole = writeBundle(parts, headSize);
            LangSrc s{0, 0, static_cast<uint32_t>(whole.size()), it.us.packed};
            Bytes laid = it.us.packed ? pack(whole) : whole;
            if (it.us.packed && (!unpack(laid, b, whole.size()) || b != whole))
                return "Packing the texts failed.";
            s.sector = store(laid);
            s.sectors = static_cast<uint32_t>(laid.size() / kSector);
            made[i] = s;
            if (it.kind == 3)
                font = s;
        }
        head.first[lang] = static_cast<uint32_t>(entries.size());
        for (const LangPlace &p : kLangPlaces)
        {
            const LangSrc &s = made[p.item];
            if (s.sectors == 0)
                continue;
            Entry e{p.sector, p.entry, {}};
            Bytes table;
            if (!us.raw(LangSrc{p.sector + p.entry * 48u / kSector, 2, 0, 0}, table))
                return "The American disc image is damaged.";
            std::memcpy(e.record, table.data() + p.entry * 48u % kSector, 48);
            if (std::strncmp(reinterpret_cast<const char *>(e.record), kLangItems[p.item].name, 16))
                return "The American disc image is not\nthe original one.";
            const uint32_t place = kBeyond + s.sector - p.sector;
            std::memcpy(e.record + 0x10, &s.size, 4);
            std::memcpy(e.record + 0x20, &s.sectors, 4);
            std::memcpy(e.record + 0x24, &place, 4);
            std::memcpy(e.record + 0x28, &s.packed, 4);
            entries.push_back(e);
        }
        head.count[lang] = static_cast<uint32_t>(entries.size()) - head.first[lang];
    }
    head.fileSectors = sector;
    file.seekp(0);
    file.write(reinterpret_cast<const char *>(&head), sizeof(head));
    file.write(reinterpret_cast<const char *>(entries.data()), static_cast<std::streamsize>(entries.size() * sizeof(Entry)));
    file.close();
    if (!file)
        return "Writing failed. Is the drive full?";
    fs::rename(part, out, ec);
    if (ec)
        return "The language file could not be put in place.";
    cleaner.p.clear();
    std::fprintf(stderr, "[language] file made: %.1f MB, %u entries\n", double(sector) * kSector / 1e6, static_cast<unsigned>(entries.size()));
    return "";
}

bool ps2xLanguageFileGood(const fs::path &file)
{
    std::ifstream in(file, std::ios::binary);
    Head h{};
    in.read(reinterpret_cast<char *>(&h), sizeof(h));
    std::error_code ec;
    return in && !std::memcmp(h.magic, kMagic, 8) && fs::file_size(file, ec) == uint64_t(h.fileSectors) * kSector && !ec;
}

void ps2xLanguageOpen(const fs::path &file)
{
    std::lock_guard<std::mutex> l(g_open.lock);
    g_open.entries.clear();
    const int lang = g_ps2xLanguage.load();
    if (lang <= 0 || lang >= kPs2xLanguageCount || !ps2xLanguageFileGood(file))
        return;
    g_open.in.close();
    g_open.in.clear();
    g_open.in.open(file, std::ios::binary);
    Head h{};
    g_open.in.read(reinterpret_cast<char *>(&h), sizeof(h));
    if (h.count[lang] > 100000u)
        return;
    std::vector<Entry> e(h.count[lang]);
    g_open.in.seekg(static_cast<std::streamoff>(sizeof(h) + size_t(h.first[lang]) * sizeof(Entry)));
    g_open.in.read(reinterpret_cast<char *>(e.data()), static_cast<std::streamsize>(e.size() * sizeof(Entry)));
    if (!g_open.in)
        return;
    g_open.entries = std::move(e);
    std::fprintf(stderr, "[language] %d, %u entries\n", lang, static_cast<unsigned>(g_open.entries.size()));
}

bool ps2xLanguageActive() { return !g_open.entries.empty(); }

bool ps2xLanguageRead(uint32_t sector, uint8_t *to, size_t bytes)
{
    if (sector < kBeyond || g_open.entries.empty())
        return false;
    std::lock_guard<std::mutex> l(g_open.lock);
    std::memset(to, 0, bytes);
    g_open.in.clear();
    g_open.in.seekg(static_cast<std::streamoff>(uint64_t(sector - kBeyond) * kSector));
    g_open.in.read(reinterpret_cast<char *>(to), static_cast<std::streamsize>(bytes));
    return true;
}

void ps2xLanguagePatch(uint32_t sector, uint8_t *data, size_t bytes)
{
    if (g_open.entries.empty())
        return;
    const uint64_t from = uint64_t(sector) * kSector, end = from + bytes;
    // A directory has at most a few hundred entries: those that begin up to 32 sectors earlier may reach in here.
    auto e = std::lower_bound(g_open.entries.begin(), g_open.entries.end(), sector > 32u ? sector - 32u : 0u, [](const Entry &x, uint32_t s) { return x.sector < s; });
    for (; e != g_open.entries.end() && uint64_t(e->sector) * kSector < end; ++e)
    {
        const uint64_t at = uint64_t(e->sector) * kSector + e->entry * 48u;
        const uint64_t a = std::max(at, from), b = std::min(at + 48u, end);
        if (a < b)
            std::memcpy(data + (a - from), e->record + (a - at), static_cast<size_t>(b - a));
    }
}

// CFntMan::proportionalFontWidth of the European game, codes 0x80..0xFF of its letters.
int ps2xAccentWidth(uint32_t glyph)
{
    static const uint8_t kWidth[128] = {8, 5, 7, 4, 7, 4, 4, 8, 8, 11, 9, 10, 12, 9, 10, 12, 6, 11, 8, 8, 5, 10, 10, 8, 6, 6, 9, 10, 12, 12, 12, 9, 10, 10, 10, 10, 10, 10, 13, 9, 9, 9, 9, 9, 5, 5, 7, 6, 10, 10, 10, 10, 10, 10, 10, 9, 11, 9, 9, 9, 9, 10, 8, 9, 9, 9, 9, 9, 9, 9, 13, 8, 8, 8, 8, 8, 5, 5, 7, 6, 9, 8, 8, 8, 8, 8, 8, 9, 9, 8, 8, 8, 8, 8, 7, 8, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16};
    return glyph >= 0x2F2u && glyph < 0x372u ? kWidth[glyph - 0x2F2u] : 0;
}
