#ifdef PGS_WITH_TEMPORAL
#include "gs_temporal.hpp"
#endif
#include <unistd.h>
#include <cmath>
// Headless replayer for PS2X_PGS_RECORD streams: feeds the recorded GS traffic to paraLLEl-GS exactly like
// gs_pgs_bridge.cpp does, times every record, and writes scanouts as PPM files.
// usage: pgs-replay stream.bin outdir [dumpEvery=50] [maxVsync=0]
#include "context.hpp"
#include "device.hpp"
#include "gs_interface.hpp"
#include "thread_id.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "gif_norm.h"
#include <atomic>
std::atomic<uint64_t> g_pgsTrapBitbltbuf{0}, g_pgsTrapTrxreg{0}; // defined by gs_pgs_bridge.cpp in the runtime
std::atomic<uint32_t> g_pgsTrapHits{0};
extern unsigned long long g_granite_counts[4];
namespace ParallelGS { extern unsigned long long g_pgs_sites[16]; }

using namespace Vulkan;
using namespace ParallelGS;


static double now_ms()
{
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static unsigned g_hookFrame = 0, g_hookN = 0;
static bool hookLog(const GSSpriteHookInfo &i, GSSpriteHookResult &)
{
	static const unsigned at = unsigned(atoi(getenv("PGS_HOOKLOG")));
	static const bool each = getenv("PGS_HOOKEACH") != nullptr;
	static GSSpriteHookInfo last = {}; static unsigned same = 0;
	if (g_hookFrame != at) return false;
	const bool eq = !each && (last.tex0 & 0x3ffffffffull) == (i.tex0 & 0x3ffffffffull) && last.fbp == i.fbp && last.zmax == i.zmax && last.reads_frame == i.reads_frame;
	if (eq) { ++same; last.x0 = std::min(last.x0, i.x0); last.y0 = std::min(last.y0, i.y0); last.x1 = std::max(last.x1, i.x1); last.y1 = std::max(last.y1, i.y1); return false; }
	if (same) printf("HOOK x%u fbp %x tex %09llx z %x rgb %06x %s%s [%.0f %.0f %.0f %.0f]\n", same, last.fbp, (unsigned long long)(last.tex0 & 0x3ffffffffull), last.zmax, last.rgb, last.textured ? "tex" : "flat", last.reads_frame ? " READS" : "", last.x0, last.y0, last.x1, last.y1);
	last = i; same = 1; return false;
}
// PGS_PICTURES=<pictures.pak> PGS_SIGNS=<0..2> PGS_TITLE=<4:3 / picture shape>: tries the port's pictures on a recording.
#include "../../../src/lib/musashi_pictures.inl"
static int test_style = 0;
static float test_title = 0.0f;
static bool test_hook(const GSSpriteHookInfo &s, GSSpriteHookResult &r)
{
	const bool moved = test_title > 0.0f && musashiTitlePlace(s, r, test_title);
	musashiSign(s, moved, r, test_style);
	return moved;
}

int main(int argc, char **argv)
{
	if (argc < 3)
		return 1;
	const unsigned dumpEvery = argc > 3 ? unsigned(atoi(argv[3])) : 50u;
	const unsigned maxVsync = argc > 4 ? unsigned(atoi(argv[4])) : 0u;
	const unsigned dumpFrom = getenv("PGS_DUMP_FROM") ? unsigned(atoi(getenv("PGS_DUMP_FROM"))) : 0u;
	FILE *f = fopen(argv[1], "rb");
	if (!f)
		return 1;
	std::vector<uint8_t> data;
	{
		fseek(f, 0, SEEK_END);
		data.resize(size_t(ftell(f)));
		fseek(f, 0, SEEK_SET);
		if (fread(data.data(), 1, data.size(), f) != data.size())
			return 1;
		fclose(f);
	}

	Util::register_thread_index(0);
	if (!Context::init_loader(nullptr))
		return 2;
	Context ctx;
	ctx.set_num_thread_indices(1);
	ContextCreationFlags cflags = CONTEXT_CREATION_ENABLE_PUSH_DESCRIPTOR_BIT;
	if (!getenv("PGS_NO_DESCBUF"))
		cflags |= CONTEXT_CREATION_ENABLE_DESCRIPTOR_HEAP_BIT | CONTEXT_CREATION_ENABLE_DESCRIPTOR_BUFFER_BIT;
	if (!ctx.init_instance_and_device(nullptr, 0, nullptr, 0, cflags))
		return 3;
	Device device;
	device.set_context(ctx);
	device.init_frame_contexts(getenv("PGS_FC") ? atoi(getenv("PGS_FC")) : 4);
	GSInterface iface;
	GSOptions opts = {};
	opts.dynamic_super_sampling = getenv("PGS_DYN") != nullptr;
	if (getenv("PGS_SSAA")) opts.super_sampling = SuperSampling(atoi(getenv("PGS_SSAA")));
	opts.variant_file = getenv("PGS_VARIANTS");
	opts.super_sampled_textures = getenv("PGS_SST") != nullptr;
	if (getenv("PGS_AHEAD")) iface.set_texture_memory(size_t(3) << 30, true);
	if (getenv("PGS_SOFT")) iface.set_soft_frame(float(atof(getenv("PGS_SOFT"))), float(atof(getenv("PGS_SOFT"))));
	if (getenv("PGS_HOOKLOG")) iface.set_sprite_hook(&hookLog);
	if (!iface.init(&device, opts))
		return 4;

	if (getenv("PGS_PICTURES"))
	{
		fprintf(stderr, "[pictures] %d\n", int(iface.set_picture_pack(getenv("PGS_PICTURES"))));
		test_style = getenv("PGS_SIGNS") ? atoi(getenv("PGS_SIGNS")) : 0;
		test_title = getenv("PGS_TITLE") ? float(atof(getenv("PGS_TITLE"))) : 0.0f;
		iface.set_sprite_hook(&test_hook);
	}
	{ DebugMode dm = {}; dm.disable_sampler_feedback = getenv("PGS_NOFB") != nullptr; dm.deterministic_timeline_query = getenv("PGS_DET") != nullptr; dm.timestamps = getenv("PGS_TS") != nullptr; iface.set_debug_mode(dm); }
	auto W0 = [&](unsigned a, uint64_t v) { iface.write_register(RegisterAddr(a), v); };
	auto synth = [&]() {
		auto &W = W0;
		W(0x1a, 1);
		W(0x01, 0x80808080ull | (0xffffffffull << 32));
		{
			std::vector<uint64_t> pk;
			auto AD = [&](unsigned a, uint64_t v) { pk.push_back(v); pk.push_back(a); };
			pk.push_back(4ull | (1ull << 15) | (1ull << 60)); pk.push_back(0xE);
			AD(0x50, (0x2000ull << 32) | (1ull << 48));
			AD(0x51, 0);
			AD(0x52, 16ull | (16ull << 32));
			AD(0x53, 0);
			pk.push_back(64ull | (1ull << 15) | (2ull << 58)); pk.push_back(0);
			for (int i = 0; i < 128; ++i) pk.push_back(0xff00ff00ff00ff00ull);
			iface.gif_transfer(3, pk.data(), pk.size() * 8);
		}
		if (true)
		{
			W(0x4c, 0x170ull | (8ull << 16) | (getenv("G_CT24") ? 1ull << 24 : 0));
			W(0x47, 0x30000ull | 1ull << 16); W(0x4e, 0xE0ull | (1ull << 32)); W(0x40, 0x1ffull << 16 | 0x1bfull << 48); W(0x18, 0x7000ull | 0x7200ull << 32);
			W(0x00, 6); W(0x01, 0x800000ffull); W(0x05, 0x7000ull | 0x7200ull << 16); W(0x05, 0x7800ull | 0x7a00ull << 16);
			W(0x01, 0x80808080ull | (0xffffffffull << 32));
			if (getenv("G_TEXFLUSH")) W(0x3f, 0);
			if (getenv("G_TEST0")) W(0x47, 0);
			if (getenv("G_CLAMP")) W(0x08, 5);
			if (getenv("G_TEX1")) W(0x14, 0x61);
			if (getenv("G_ALPHA")) W(0x42, 0x44);
			if (getenv("G_ZBUF")) W(0x4e, 0x3a0000e0ull);
			W(0x06, 0x2000ull | 8ull << 14 | 10ull << 26 | 10ull << 30 | 1ull << 34 | (getenv("G_MOD") ? 0 : 1ull << 35));
			if (getenv("G_STRIP"))
			{
				W(0x00, 0x114);
				W(0x03, 8 | 8 << 16); W(0x04, 0x7000ull | 0x7200ull << 16 | 0xffffull << 32);
				W(0x03, 0x108 | 8 << 16); W(0x04, 0x7100ull | 0x7200ull << 16 | 0xffffull << 32);
				W(0x03, 8 | 0x108 << 16); W(0x04, 0x7000ull | 0x7300ull << 16 | 0xffffull << 32);
				W(0x03, 0x108 | 0x108 << 16); W(0x04, 0x7100ull | 0x7300ull << 16 | 0xffffull << 32);
			}
			else {
			W(0x00, 6 | 0x10 | 0x100);
			W(0x03, 0);
			W(0x05, 0x7000ull | 0x7200ull << 16);
			W(0x03, 256ull | 256ull << 16);
			W(0x05, 0x7100ull | 0x7300ull << 16);
			}
			iface.flush();
			device.wait_idle();
			auto *v2 = static_cast<const uint32_t *>(iface.map_vram_read(0, 4u << 20));
			printf("selftest overlap page368 word0 %08x word200 %08x tex page256 %08x\n", v2[368 * 2048], v2[368*2048+200], v2[256*2048]);
		}
	};
	if (getenv("PGS_SELFTEST"))
	{
		auto W = [&](unsigned a, uint64_t v) { iface.write_register(RegisterAddr(a), v); };
		W(0x1a, 1);
		W(0x4c, 0x70ull | (8ull << 16));            // FRAME_1 FBP 0x70 FBW 8 CT32
		W(0x4e, 0xE0ull | (1ull << 32));            // ZBUF_1 ZMSK
		W(0x47, 0x30000ull | 1ull << 16);           // TEST_1 ZTE=1 ZTST=ALWAYS
		W(0x40, 0x1ffull << 16 | 0x1bfull << 48);   // SCISSOR_1
		W(0x18, 0x7000ull | 0x7200ull << 32);       // XYOFFSET_1
		W(0x00, 6);                                 // PRIM sprite
		W(0x01, 0x800000ffull);                     // RGBAQ red
		W(0x05, 0x7000ull | 0x7200ull << 16);
		W(0x05, 0x7800ull | 0x7a00ull << 16);       // 128x128
		{
			std::vector<uint64_t> pk;
			auto AD = [&](unsigned a, uint64_t v) { pk.push_back(v); pk.push_back(a); };
			pk.push_back(4ull | (1ull << 15) | (1ull << 60)); pk.push_back(0xE);
			AD(0x50, (0x2000ull << 32) | (1ull << 48));
			AD(0x51, 0);
			AD(0x52, 16ull | (16ull << 32));
			AD(0x53, 0);
			pk.push_back(64ull | (1ull << 15) | (2ull << 58)); pk.push_back(0);
			for (int i = 0; i < 128; ++i) pk.push_back(0xff00ff00ff00ff00ull);
			iface.gif_transfer(3, pk.data(), pk.size() * 8);
		}
		W(0x01, 0x80808080ull | (uint64_t(getenv("PGS_Q") ? strtoul(getenv("PGS_Q"), nullptr, 16) : 0x3f800000u) << 32));
		W(0x06, 0x2000ull | 1ull << 14 | 4ull << 26 | 4ull << 30 | 1ull << 34 | 1ull << 35);
		W(0x00, 6 | 0x10 | 0x100);
		W(0x03, 0);
		W(0x05, 0x7000ull | 0x7200ull << 16);
		W(0x03, 256ull | 256ull << 16);
		W(0x05, 0x7100ull | 0x7300ull << 16);
		if (getenv("PGS_OVERLAP"))
		{
			W(0x4c, 0x170ull | (8ull << 16) | (getenv("G_CT24") ? 1ull << 24 : 0));
			if (getenv("G_TEST0")) W(0x47, 0);
			if (getenv("G_CLAMP")) W(0x08, 5);
			if (getenv("G_TEX1")) W(0x14, 0x61);
			if (getenv("G_ALPHA")) W(0x42, 0x44);
			if (getenv("G_ZBUF")) W(0x4e, 0x3a0000e0ull);
			W(0x06, 0x2000ull | 8ull << 14 | 10ull << 26 | 10ull << 30 | 1ull << 34 | (getenv("G_MOD") ? 0 : 1ull << 35));
			if (getenv("G_STRIP"))
			{
				W(0x00, 0x114);
				W(0x03, 8 | 8 << 16); W(0x04, 0x7000ull | 0x7200ull << 16 | 0xffffull << 32);
				W(0x03, 0x108 | 8 << 16); W(0x04, 0x7100ull | 0x7200ull << 16 | 0xffffull << 32);
				W(0x03, 8 | 0x108 << 16); W(0x04, 0x7000ull | 0x7300ull << 16 | 0xffffull << 32);
				W(0x03, 0x108 | 0x108 << 16); W(0x04, 0x7100ull | 0x7300ull << 16 | 0xffffull << 32);
			}
			else {
			W(0x00, 6 | 0x10 | 0x100);
			W(0x03, 0);
			W(0x05, 0x7000ull | 0x7200ull << 16);
			W(0x03, 256ull | 256ull << 16);
			W(0x05, 0x7100ull | 0x7300ull << 16);
			}
			iface.flush();
			device.wait_idle();
			auto *v2 = static_cast<const uint32_t *>(iface.map_vram_read(0, 4u << 20));
			printf("selftest overlap page368 word0 %08x word200 %08x tex page256 %08x\n", v2[368 * 2048], v2[368*2048+200], v2[256*2048]);
		}
		iface.flush();
		device.wait_idle();
		auto *vr = static_cast<const uint32_t *>(iface.map_vram_read(0, 4u << 20));
		printf("selftest tex page256 %08x  page112 word0 %08x word4 %08x\n", vr[256 * 2048], vr[112 * 2048], vr[112*2048+4]);
		printf("selftest page112 word0 %08x word100 %08x\n", vr[112 * 2048], vr[112 * 2048 + 100]);
		fflush(stdout);
	}
#ifdef PGS_WITH_TEMPORAL
	// PGS_FSR=2 or 3, PGS_FSR_SCALE, PGS_FG=1
	std::unique_ptr<GsTemporal::Engine> temporal;
	if (getenv("PGS_FSR") || getenv("PGS_FG"))
	{
		temporal = std::make_unique<GsTemporal::Engine>(device, iface);
		GsTemporal::Options to;
		const int v = getenv("PGS_FSR") ? atoi(getenv("PGS_FSR")) : 0;
		to.upscaler = v == 2 ? GsTemporal::Upscaler::Fsr2 : v == 3 ? GsTemporal::Upscaler::Fsr3 : GsTemporal::Upscaler::None;
		if (getenv("PGS_FSR_SCALE")) to.scale = atoi(getenv("PGS_FSR_SCALE"));
		if (getenv("PGS_FSR_IN")) to.input = atoi(getenv("PGS_FSR_IN"));
		to.samples = int(opts.super_sampling);
		if (getenv("PGS_SHARP")) to.sharpness = float(atof(getenv("PGS_SHARP")));
		to.generate = getenv("PGS_FG") != nullptr;
		temporal->SetOptions(to);
		iface.set_game_frame_listener(temporal.get());
	}
#endif
	if (getenv("PGS_WAIT")) sleep(unsigned(atoi(getenv("PGS_WAIT")))); // until the shaders are made
	GifPathNormalizer norm[4];
	const bool useNorm = !getenv("PGS_NONORM");
	unsigned stripped = 0;
	if (const char *vramPath = getenv("PGS_VRAM"))
		if (FILE *v = fopen(vramPath, "rb"))
		{
			if (void *mem = iface.map_vram_write(0, 4u << 20))
			{
				if (fread(mem, 1, 4u << 20, v) != (4u << 20))
					fprintf(stderr, "short vram file\n");
				iface.end_vram_write(0, 4u << 20);
			}
			fclose(v);
		}
	size_t off = 0, rec = 0;
	unsigned vsyncs = 0;
	double t0 = now_ms(), tVs = t0;
	uint64_t gifBytes = 0;
	while (off + 16 <= data.size())
	{
		const uint8_t kind = data[off], path = data[off + 1], reg = data[off + 2];
		uint32_t size;
		uint64_t value;
		memcpy(&size, &data[off + 4], 4);
		memcpy(&value, &data[off + 8], 8);
		const uint8_t *payload = &data[off + 16];
		off += 16 + size;
		++rec;
		const double ts = now_ms();
		if (getenv("PGS_PREFILL_AT") && rec == size_t(atoi(getenv("PGS_PREFILL_AT"))))
		{
			auto &W = W0;
			W(0x4c, 0x70ull | (8ull << 16)); W(0x47, 0x30000ull | 1ull << 16); W(0x4e, 0x13a0000e0ull);
			W(0x40, 0x1ffull << 16 | 0x1bfull << 48); W(0x18, 0x7000ull | 0x7200ull << 32);
			W(0x00, 6); W(0x01, 0x800000ffull); W(0x05, 0x7000ull | 0x7200ull << 16); W(0x05, 0x7800ull | 0x7a00ull << 16);
		}
		if (kind == 0)
		{
			if (getenv("PGS_PATCH_AT") && rec == size_t(atoi(getenv("PGS_PATCH_AT"))))
			{
				std::vector<uint64_t> q(size / 8);
				memcpy(q.data(), payload, size);
				unsigned np = 0;
				for (size_t i = 2; i + 1 < q.size(); i += 2)
				{
					uint64_t a = q[i + 1] & 0xff;
					if (getenv("F_SCISSOR") && a == 0x40) { q[i] = 0x1ffull << 16 | 0x1bfull << 48; np++; }
					if (getenv("F_Q") && a == 0x01) { q[i] = (q[i] & 0xffffffffull) | (0x3f800000ull << 32); np++; }
					if (getenv("F_TEST") && a == 0x47) { q[i] = 0x30000ull | 1ull << 16; np++; }
					if (getenv("F_TEX0") && a == 0x06) { q[i] &= ~(0xffull << 26); q[i] |= 9ull << 26 | 9ull << 30; np++; }
					if (getenv("F_Z") && a == 0x04) { q[i] &= 0xffffffffull; np++; }
					if (getenv("F_ALPHA") && a == 0x42) { q[i] = 0; np++; }
					if (getenv("F_TEX1") && a == 0x14) { q[i] = 0; np++; }
				}
				printf("patched %u\n", np);
				if (getenv("F_AD"))
					for (size_t i = 2; i + 1 < q.size(); i += 2) iface.write_register(RegisterAddr(q[i + 1] & 0xff), q[i]);
				else if (getenv("F_P3"))
					iface.gif_transfer(3, q.data(), size);
				else
					iface.gif_transfer(path, q.data(), size);
			}
			else
			{
				uint32_t skip = useNorm ? norm[path & 3].Feed(payload, size) : 0u;
				stripped += skip != 0;
				if (size > skip)
					iface.gif_transfer(path, payload + skip, size - skip);
			}
			gifBytes += size;
		}
#ifdef PGS_WITH_TEMPORAL
		else if (kind == 5 || (kind == 4 && size == 64))
		{
			if (temporal)
				temporal->Camera(reinterpret_cast<const float *>(payload));
		}
#endif
		else if (kind == 1)
			iface.write_register(RegisterAddr(reg), value);
		else if (kind == 3)
		{
			uint64_t priv[15];
			memcpy(priv, payload, sizeof(priv));
			auto &pr = iface.get_priv_register_state();
			for (int i = 0; i < 15; ++i)
				pr.qwords_lo[i * 2] = priv[i];
			if (pr.smode1.CMOD != SMODE1Bits::CMOD_NTSC && pr.smode1.CMOD != SMODE1Bits::CMOD_PAL &&
			    pr.smode1.LC != SMODE1Bits::LC_VGA && pr.smode1.LC != SMODE1Bits::LC_HDTV &&
			    pr.smode1.LC != SMODE1Bits::LC_UNKNOWN_29)
			{
				pr.smode1.CMOD = SMODE1Bits::CMOD_NTSC;
				pr.smode1.LC = SMODE1Bits::LC_ANALOG;
			}
			VSyncInfo info = {};
			info.phase = vsyncs & 1u;
			info.dst_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			info.dst_stage = VK_PIPELINE_STAGE_2_COPY_BIT;
			info.dst_access = VK_ACCESS_2_TRANSFER_READ_BIT;
			info.force_progressive = true;
			info.anti_blur = true;
			info.adapt_to_internal_horizontal_resolution = true;
			info.high_resolution_scanout = getenv("PGS_HI") != nullptr; info.quad_resolution_scanout = getenv("PGS_HI4") != nullptr;
			iface.set_half_rate(getenv("PGS_HALF") != nullptr);
			iface.flush();
			ScanoutResult res = iface.vsync(info);
#ifdef PGS_WITH_TEMPORAL
			GsTemporal::Result tr;
			if (temporal && res.image && !iface.shown_frame_left_out())
			{
				tr = temporal->Process(*res.image);
				if (dumpEvery && (vsyncs % dumpEvery) == 0 && vsyncs >= dumpFrom)
					temporal->Debug(argv[2], vsyncs);
			}
#endif
			if (getenv("PGS_HALF")) printf("vs %u left out %d\n", vsyncs, int(iface.shown_frame_left_out()));
			uint64_t sum = 0;
			unsigned w = 0, h = 0;
			if (res.image && (dumpEvery && (vsyncs % dumpEvery) == 0 && vsyncs >= dumpFrom))
			{
				w = res.image->get_width();
				h = res.image->get_height();
				BufferCreateInfo bi = {};
				bi.size = VkDeviceSize(w) * h * 4u;
				bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
				bi.domain = BufferDomain::CachedHost;
				auto buf = device.create_buffer(bi);
				auto cmd = device.request_command_buffer();
				cmd->copy_image_to_buffer(*buf, *res.image, 0, {}, {w, h, 1}, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1});
				cmd->barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
				             VK_ACCESS_2_HOST_READ_BIT);
				Fence fence;
				device.submit(cmd, &fence);
				fence->wait();
				auto *px = static_cast<const uint8_t *>(device.map_host_buffer(*buf, MEMORY_ACCESS_READ_BIT));
				std::string name = std::string(argv[2]) + "/r_" + std::to_string(vsyncs) + ".ppm";
				FILE *o = fopen(name.c_str(), "wb");
				fprintf(o, "P6\n%u %u\n255\n", w, h);
				for (size_t i = 0; i < size_t(w) * h; ++i)
				{
					sum += px[i * 4] + px[i * 4 + 1] + px[i * 4 + 2];
					fwrite(px + i * 4, 1, 3, o);
				}
				fclose(o);
			}
			if (dumpEvery && (vsyncs % dumpEvery) == 0 && vsyncs >= dumpFrom)
			{
				iface.flush();
				device.wait_idle();
				auto *vr = static_cast<const uint32_t *>(iface.map_vram_read(0, 4u << 20));
				unsigned nzPages = 0; std::string pl;
				for (unsigned pg = 0; pg < 512; ++pg)
				{
					unsigned nz = 0;
					for (unsigned i = 0; i < 2048; ++i) nz += vr[pg * 2048 + i] != 0;
					if (nz) { ++nzPages; if (pl.size() < 300) pl += std::to_string(pg) + ":" + std::to_string(nz) + " "; }
				}
				{unsigned fb=0; for (unsigned i = 112*2048; i < 224*2048; ++i) fb += vr[i] != 0; printf("  vram nonzero pages %u fb70words %u [%s]\n", nzPages, fb, pl.substr(0,60).c_str());}
				if (vsyncs == 300 || vsyncs == 150)
				{
					std::string name = std::string(argv[2]) + "/vram_" + std::to_string(vsyncs) + ".bin";
					FILE *o = fopen(name.c_str(), "wb"); fwrite(vr, 1, 4u << 20, o); fclose(o);
				}
			}
			const double t = now_ms();
			if (dumpEvery && (vsyncs % dumpEvery) == 0 && vsyncs >= dumpFrom)
				printf("vsync %u rec %zu image %ux%u sum %llu  %.1f ms since last dump, gif %.1f MB\n", vsyncs, rec, w, h,
				       (unsigned long long)sum, t - tVs, gifBytes / 1048576.0);
			if (dumpEvery && (vsyncs % dumpEvery) == 0 && vsyncs >= dumpFrom)
				tVs = t;
			fflush(stdout);
			++vsyncs;
			g_hookFrame = vsyncs;
			if (maxVsync && vsyncs >= maxVsync)
				break;
		}
		if (getenv("PGS_SYNTH_AT") && rec == size_t(atoi(getenv("PGS_SYNTH_AT")))) { synth(); break; }
		if (getenv("PGS_STOPREC") && rec == size_t(atoi(getenv("PGS_STOPREC"))))
		{
			iface.flush();
			device.wait_idle();
			auto *vr = static_cast<const uint32_t *>(iface.map_vram_read(0, 4u << 20));
			unsigned fb = 0, tx = 0;
			for (unsigned i = 112 * 2048; i < 224 * 2048; ++i) fb += vr[i] != 0;
			for (unsigned i = 0; i < 112 * 2048; ++i) tx += vr[i] != 0;
			printf("STOP after rec %zu: fb70 nonzero %u, fb0 nonzero %u, word0 of fb70 %08x\n", rec, fb, tx, vr[112 * 2048]);
			FILE *o = fopen((std::string(argv[2]) + "/vram_stop.bin").c_str(), "wb"); fwrite(vr, 1, 4u << 20, o); fclose(o);
			break;
		}
		const double dt = now_ms() - ts;
		if (dt > 100.0)
		{
			printf("SLOW rec %zu kind %u path %u size %u: %.1f ms\n", rec, kind, path, size, dt);
			fflush(stdout);
		}
	}
	printf("stripped %u synthesized tags\n", stripped);
	if (getenv("PGS_TS"))
	{
		device.wait_idle();
		const char *names[] = {"SyncHostToVRAM", "CopyVRAM", "PaletteUpdate", "TextureUpload", "TriangleSetup", "Binning", "Shading", "Readback", "VSync"};
		for (int t = 0; t < int(TimestampType::Count); ++t)
			printf("gpu %-15s %8.1f ms total, %.3f ms/vsync\n", names[t], iface.get_accumulated_timestamps(TimestampType(t)) * 1000.0,
			       iface.get_accumulated_timestamps(TimestampType(t)) * 1000.0 / (vsyncs ? vsyncs : 1));
	}
	{
		const FlushStats fs = iface.consume_flush_stats();
		{ printf("per vsync: barriers %.1f dispatches %.1f transfers %.1f fills %.1f\n", double(g_granite_counts[0]) / vsyncs, double(g_granite_counts[1]) / vsyncs, double(g_granite_counts[2]) / vsyncs, double(g_granite_counts[3]) / vsyncs); }
		{ const char *nm[] = {"qclear","trisetup","heur","binning","shade","vramcopy","texanalysis","texupload","clut","scanout","copy1","copyN"}; printf("dispatch sites/vsync:"); for (int k = 0; k < 12; k++) printf(" %s=%.1f", nm[k], double(ParallelGS::g_pgs_sites[k]) / vsyncs); printf("\n"); }
		printf("per vsync: prims %.0f passes %.1f copies %.1f palettes %.1f\n", double(fs.num_primitives) / vsyncs, double(fs.num_render_passes) / vsyncs,
		       double(fs.num_copies) / vsyncs, double(fs.num_palette_updates) / vsyncs);
	}
	printf("done: %zu records, %u vsyncs, %.1f s\n", rec, vsyncs, (now_ms() - t0) / 1000.0);
	return 0;
}
