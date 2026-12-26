// New textures in place of the game's own. One pack file: header, index sorted by id, then the images (all mip levels,
// BC7 or RGBA8). A thread reads them from disk; the GS thread makes the images, a few per frame.
#pragma once
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "device.hpp"

namespace ParallelGS
{
class TextureSwapper
{
public:
	struct Entry
	{
		uint64_t id, offset;
		uint32_t bytes;
		uint16_t width, height;
		uint8_t levels, format; // 0 RGBA8, 1 BC7
		uint8_t alpha_mode;     // 0: as stored, 1: stored * 128 / 255, 2: always `alpha`
		uint8_t alpha;
		uint32_t signature;     // first of height + width sums (of the game's own texture) after the index
	};
	static_assert(sizeof(Entry) == 32, "pack format");

	struct Swap
	{
		const Entry *entry = nullptr;
		Vulkan::ImageHandle image;
		uint32_t last_frame = 0;
		bool wanted = false;
	};

	~TextureSwapper() { close(); }

	// `path`.more, if there, adds textures or replaces some of the big file.
	bool open(const char *path)
	{
		close();
		files[0] = fopen(path, "rb");
		if (!files[0] || !add(0))
		{
			close();
			return false;
		}
		files[1] = fopen((std::string(path) + ".more").c_str(), "rb");
		if (files[1])
			add(1);
		for (auto &e : entries)
			swaps[e.id].entry = &e;
		quit = false;
		worker = std::thread([this] { run(); });
		return true;
	}

	void close()
	{
		if (worker.joinable())
		{
			{
				std::lock_guard<std::mutex> hold(lock);
				quit = true;
			}
			wake.notify_all();
			worker.join();
		}
		for (auto &f : files)
		{
			if (f)
				fclose(f);
			f = nullptr;
		}
		entries.clear();
		signatures.clear();
		swaps.clear();
		todo.clear();
		ready.clear();
		image_bytes = 0;
	}

	bool active() const { return files[0] != nullptr; }
	bool has(uint64_t id) const { return swaps.count(id) != 0; }

	// Games scroll textures by moving the pixels themselves. How far a texture is moved against the one in the pack.
	bool find_roll(uint64_t id, const std::vector<uint32_t> &rows, const std::vector<uint32_t> &cols, int &dx, int &dy) const
	{
		auto itr = swaps.find(id);
		if (itr == swaps.end() || size_t(itr->second.entry->signature) + rows.size() + cols.size() > signatures.size())
			return false;
		const uint32_t *base = signatures.data() + itr->second.entry->signature;
		return match(base, rows, dy) && match(base + rows.size(), cols, dx);
	}

	// The new image, or null while it is not there (yet).
	Swap *find(uint64_t id, uint32_t frame)
	{
		auto itr = swaps.find(id);
		if (itr == swaps.end())
			return nullptr;
		auto &s = itr->second;
		s.last_frame = frame;
		if (s.image)
			return &s;
		if (!s.wanted)
		{
			s.wanted = true;
			{
				std::lock_guard<std::mutex> hold(lock);
				todo.push_back(s.entry);
			}
			wake.notify_one();
		}
		return nullptr;
	}

	// Once a frame, on the GS thread.
	void update(Vulkan::Device &device, uint32_t frame)
	{
		size_t budget = 6 * 1024 * 1024;
		while (budget != 0)
		{
			Loaded l;
			{
				std::lock_guard<std::mutex> hold(lock);
				if (ready.empty())
					break;
				l = std::move(ready.front());
				ready.pop_front();
			}
			auto &s = swaps[l.entry->id];
			s.image = make(device, *l.entry, l.data);
			static const bool log = getenv("PGS_TEX_LOG") != nullptr;
			if (log)
				fprintf(stderr, "[swap] %016llx %ux%u levels %u alpha %u/%u\n", (unsigned long long)l.entry->id, l.entry->width, l.entry->height,
				        l.entry->levels, l.entry->alpha_mode, l.entry->alpha);
			image_bytes += l.entry->bytes;
			budget -= std::min<size_t>(budget, l.entry->bytes);
		}
		if (frame % 32 == 0 && image_bytes > 384u * 1024 * 1024)
			for (auto &s : swaps)
				if (s.second.image && frame - s.second.last_frame > 600)
				{
					image_bytes -= s.second.entry->bytes;
					s.second.image.reset();
					s.second.wanted = false;
				}
	}

	size_t image_bytes = 0;

private:
	static bool match(const uint32_t *base, const std::vector<uint32_t> &now, int &shift)
	{
		const size_t n = now.size();
		for (size_t d = 0; d < n; d++)
		{
			size_t i = 0;
			while (i < n && now[i] == base[(i + d) % n])
				i++;
			if (i == n)
			{
				shift = int(d);
				return true;
			}
		}
		return false;
	}

	struct Loaded
	{
		const Entry *entry = nullptr;
		std::vector<uint8_t> data;
	};

	void run()
	{
		for (;;)
		{
			const Entry *e;
			{
				std::unique_lock<std::mutex> hold(lock);
				wake.wait(hold, [this] { return quit || !todo.empty(); });
				if (quit)
					return;
				e = todo.front();
				todo.pop_front();
			}
			Loaded l;
			FILE *from = nullptr;
			l.entry = e;
			l.data.resize(e->bytes);
			const size_t want = (e->format == 1 ? 16 : 64);
			if (e->bytes < want || !(from = seek(e->offset)) || fread(l.data.data(), 1, e->bytes, from) != e->bytes)
				continue;
			std::lock_guard<std::mutex> hold(lock);
			ready.push_back(std::move(l));
		}
	}

	static constexpr uint64_t InSecond = 1ull << 63;

	// Index and signatures of one file.
	bool add(int which)
	{
		FILE *file = files[which];
		uint32_t head[4] = {};
		if (fread(head, 1, sizeof(head), file) != sizeof(head) || head[0] != 0x4b505854u || head[1] != 1 || head[2] > 200000 || head[3] > (1u << 28))
			return false;
		std::vector<Entry> list(head[2]);
		std::vector<uint32_t> sums(head[3]);
		if (fread(list.data(), sizeof(Entry), list.size(), file) != list.size())
			return false;
		if (fread(sums.data(), 4, sums.size(), file) != sums.size())
			sums.clear();
		for (auto &e : list)
		{
			e.signature += uint32_t(signatures.size());
			e.offset |= which ? InSecond : 0;
		}
		entries.insert(entries.end(), list.begin(), list.end());
		signatures.insert(signatures.end(), sums.begin(), sums.end());
		return true;
	}

	FILE *seek(uint64_t offset)
	{
		FILE *file = files[(offset & InSecond) != 0];
		offset &= ~InSecond;
#ifdef _WIN32
		return _fseeki64(file, int64_t(offset), SEEK_SET) == 0 ? file : nullptr;
#else
		return fseeko(file, off_t(offset), SEEK_SET) == 0 ? file : nullptr;
#endif
	}

	static Vulkan::ImageHandle make(Vulkan::Device &device, const Entry &e, const std::vector<uint8_t> &data)
	{
		Vulkan::ImageInitialData initial[16] = {};
		size_t at = 0;
		uint32_t w = e.width, h = e.height, levels = 0;
		for (; levels < e.levels && levels < 16; levels++)
		{
			const size_t size = e.format == 1 ? size_t((w + 3) / 4) * ((h + 3) / 4) * 16 : size_t(w) * h * 4;
			if (at + size > data.size())
				break;
			initial[levels].data = data.data() + at;
			at += size;
			w = std::max(1u, w >> 1);
			h = std::max(1u, h >> 1);
		}
		if (levels == 0)
			return {};
		auto info = Vulkan::ImageCreateInfo::immutable_2d_image(e.width, e.height,
			e.format == 1 ? VK_FORMAT_BC7_UNORM_BLOCK : VK_FORMAT_R8G8B8A8_UNORM);
		info.levels = levels;
		info.initial_layout = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
		return device.create_image(info, initial);
	}

	FILE *files[2] = {};
	std::vector<Entry> entries;
	std::vector<uint32_t> signatures;
	std::unordered_map<uint64_t, Swap> swaps;
	std::mutex lock;
	std::condition_variable wake;
	std::deque<const Entry *> todo;
	std::deque<Loaded> ready;
	std::thread worker;
	bool quit = false;
};
}
