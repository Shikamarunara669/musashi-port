// paraLLEl-GS bridge (PS2X_GS_PGS=1): the GS is emulated by paraLLEl-GS (Vulkan compute, third_party/parallel-gs,
// LGPLv3+), which keeps VRAM on the GPU, caches textures and never makes the GS thread wait for the GPU.
// The runtime's own GS front end forwards raw GIF packets and register writes here instead of drawing.
//
// Everything paraLLEl-GS does runs on one thread owned by this file, fed by a queue in stream order. A vblank
// (the GS registers' vsyncTick moving) queues a scanout; the image is read back to the host one frame later
// and handed to presentation without anyone waiting for the GPU.
#include "runtime/gs/gs_pgs_bridge.h"
#include "runtime/gs/gif_norm.h"
#include "runtime/ps2_memory.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#if (defined(__APPLE__) || defined(__linux__)) && !defined(__ANDROID__)
#include <execinfo.h>
#endif
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#if PS2X_WITH_PARALLEL_GS
#include "context.hpp"
#include "device.hpp"
#include "gs_interface.hpp"
#include "temporal/gs_temporal.hpp"
#include "thread_id.hpp"

// Display settings (ps2x_overlay_menu.inl in ps2_runtime.cpp): SSAA rate and 2x high-resolution scanout.
int ps2xSettingsStartupSuperSampling();
extern std::atomic<int> g_ps2xPgsHalfRate;  // drawing: 0 every frame, 1 every second one, 2 by itself
extern std::atomic<bool> g_ps2xPgsHalfNow;
std::filesystem::path ps2xCacheDir(); // ps2_runtime.cpp
extern std::atomic<int> g_ps2xPgsInternal, g_ps2xShowW, g_ps2xShowH; // wanted times 512x448; the size the picture is shown at
extern std::atomic<int> g_ps2xPgsUpscaler, g_ps2xPgsUpscale; // 0 or FSR 2, 3, 4; level of quality
extern std::atomic<bool> g_ps2xPgsNoFsr4;
extern std::atomic<int> g_ps2xPgsAmdFrames; // AMD's generated frames: 0 no, 1 always, 2 while every second frame is left out
extern std::atomic<int> g_ps2xPgsSuperSampling;
extern std::atomic<bool> g_ps2xPgsHiResScanout, g_ps2xPgsQuadScanout, g_ps2xPgsStrong, g_ps2xPgsLarge;
extern std::atomic<bool> g_ps2xPgsNewTextures;
extern std::string g_ps2xPgsTexturePack;
extern std::atomic<int> g_ps2xPgsMaxSuperSampling;
extern std::atomic<bool> g_ps2xPgsDynamicSuperSampling;
extern std::atomic<const char *> g_ps2xEeHostWait; // ps2_memory.cpp: stall watchdog markers
extern std::atomic<const char *> g_ps2xPgsWhere;
// PS2X_GIF_TRAP=<dir>: when paraLLEl-GS starts a local->host readback, write the last 32 GS commands (path, size,
// data) to <dir>/gstrap_NN.bin with the readback registers (first 8 hits), to see which packet asked for it.
std::atomic<uint64_t> g_pgsTrapBitbltbuf{0}, g_pgsTrapTrxreg{0};
std::atomic<uint32_t> g_pgsTrapHits{0};
std::atomic<uint32_t> g_pgsBadTagHits{0};

namespace
{
    using namespace Vulkan;

    struct Command
    {
        enum class Kind : uint8_t
        {
            Gif,
            Reg,
            Fifo,
            Vsync,
            Stop,
            Camera // 16 floats: world to screen (x, y with the offset 2048; z; w), for motion vectors
        } kind = Kind::Gif;
        uint32_t path = 3;
        uint32_t producer = 0; // 1: MTVU worker batch, 0: any other thread
        uint8_t reg = 0;
        uint64_t value = 0;
        std::vector<uint8_t> data;
        // Fifo: destination and completion (the caller waits).
        uint8_t *dst = nullptr;
        uint32_t bytes = 0;
        bool *done = nullptr;
        std::shared_ptr<bool> doneKeep; // keeps *done alive if the caller stopped waiting
        std::shared_ptr<std::vector<uint8_t>> late; // Fifo nobody waits for: the data goes here (ReadFifoLate)
        // Vsync: the privileged registers as they were at the vblank.
        uint64_t priv[16] = {};
        uint64_t tick = 0;
    };

    class Bridge final : public ParallelGS::SignalInterface
    {
    public:
        bool Start(GSRegisters *regs)
        {
            m_regs = regs;
            std::unique_lock<std::mutex> lock(m_mutex);
            m_thread = std::thread([this] { Run(); });
            m_initCv.wait(lock, [&] { return m_initDone; });
            return m_initOk;
        }

        std::string m_recordVram;
        std::atomic<uint64_t> m_recordVramTick{0};

        // PS2X_PGS_RECORD=<file>: every command as received (kind u8, path u8, reg u8, pad u8, size u32, value u64,
        // then size bytes; Vsync: 15 privileged registers as the payload), capped at 400 MB.
        void Record(const Command &c)
        {
            static FILE *f = []() -> FILE * { const char *v = std::getenv("PS2X_PGS_RECORD"); return v && *v ? std::fopen(v, "wb") : nullptr; }();
            static uint64_t written = 0;
            // Live: a file "recreq" (path of the recording) in the PS2X_LIVE_SNAP folder starts a new recording.
            static const std::string recReq = []() { const char *v = std::getenv("PS2X_LIVE_SNAP"); return v ? std::string(v) + "/recreq" : std::string(); }();
            if (c.kind == Command::Kind::Vsync && !recReq.empty() && (c.tick & 31u) == 0u)
            {
                if (FILE *r = std::fopen(recReq.c_str(), "r"))
                {
                    char path[1024] = {};
                    const bool ok = std::fgets(path, sizeof(path), r) != nullptr;
                    std::fclose(r);
                    std::remove(recReq.c_str());
                    if (ok)
                    {
                        path[std::strcspn(path, "\r\n")] = 0;
                        if (f)
                            std::fclose(f);
                        f = std::fopen(path, "wb");
                        written = 0;
                        // The GS memory as it is after this vblank goes beside it (PGS_VRAM of pgs-replay).
                        m_recordVram = std::string(path) + ".vram";
                        m_recordVramTick.store(c.tick + 1u, std::memory_order_release);
                        std::fprintf(stderr, "[pgs] recording to %s\n", path);
                    }
                }
            }
            // PS2X_PGS_RECORD_FROM=<vsync tick>: start recording there (gameplay captures without the boot).
            static const uint64_t fromTick = []() { const char *v = std::getenv("PS2X_PGS_RECORD_FROM"); return v ? std::strtoull(v, nullptr, 0) : 0ull; }();
            if (!f || written > (380ull << 20))
                return;
            if (fromTick && (!m_regs || m_regs->vsyncTick.load(std::memory_order_relaxed) < fromTick))
                return;
            const uint8_t hdr[4] = {uint8_t(c.kind), uint8_t(c.path), c.reg, 0};
            const uint32_t size = c.kind == Command::Kind::Vsync ? 15u * 8u : uint32_t(c.data.size());
            std::fwrite(hdr, 1, 4, f);
            std::fwrite(&size, 4, 1, f);
            const uint64_t value = c.kind == Command::Kind::Vsync ? c.tick : (c.kind == Command::Kind::Fifo ? c.bytes : c.value);
            std::fwrite(&value, 8, 1, f);
            if (c.kind == Command::Kind::Vsync)
                std::fwrite(c.priv, 8, 15, f);
            else if (size)
                std::fwrite(c.data.data(), 1, size, f);
            written += 16u + size;
            if ((written >> 22) != ((written - 16u - size) >> 22))
                std::fflush(f);
        }

        void Push(Command &&cmd)
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            // Bounded: the producers (VU1/GIF worker, EE) stay at most a few frames ahead.
            if (!(m_queuedBytes < (32u << 20) || m_queue.size() < 4u))
            {
                const char *prev = g_ps2xEeHostWait.exchange("GS queue full (paraLLEl-GS behind)", std::memory_order_relaxed);
                m_space.wait(lock, [&] { return m_queuedBytes < (32u << 20) || m_queue.size() < 4u; });
                g_ps2xEeHostWait.store(prev, std::memory_order_relaxed);
            }
            QueueVsyncIfDueLocked();
            Record(cmd);
            m_queuedBytes += cmd.data.size();
            const bool wasEmpty = m_queue.empty();
            m_queue.push_back(std::move(cmd));
            if (wasEmpty)
                m_cv.notify_one();
        }

        uint32_t ReadFifo(uint8_t *dst, uint32_t bytes)
        {
            auto doneKeep = std::make_shared<bool>(false);
            bool &done = *doneKeep;
            Command c;
            c.kind = Command::Kind::Fifo;
            c.dst = dst;
            c.bytes = bytes;
            c.done = doneKeep.get();
            c.doneKeep = doneKeep;
            Push(std::move(c));
            std::unique_lock<std::mutex> lock(m_mutex);
            g_ps2xEeHostWait.store("GS local->host readback (paraLLEl-GS)", std::memory_order_relaxed);
            // Never hang the game on a readback: after 2 s give it what there is (zeros) and say so.
            if (!m_doneCv.wait_for(lock, std::chrono::seconds(2), [&] { return done; }))
            {
                std::fprintf(stderr, "[pgs] readback of %u bytes not served in 2 s (GS thread: %s); continuing with zeros\n", bytes,
                             g_ps2xPgsWhere.load());
                std::memset(dst, 0, bytes);
            }
            g_ps2xEeHostWait.store(nullptr, std::memory_order_relaxed);
            return bytes;
        }

        // Readback without waiting for the GPU: gives the newest one that has finished (a frame or so old; zeros before
        // the first) and queues this one. For one caller whose request always has the same shape.
        uint32_t ReadFifoLate(uint8_t *dst, uint32_t bytes)
        {
            Command c;
            c.kind = Command::Kind::Fifo;
            c.bytes = bytes;
            c.late = std::make_shared<std::vector<uint8_t>>(bytes);
            Push(std::move(c));
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_late && m_late->size() == bytes)
                std::memcpy(dst, m_late->data(), bytes);
            else
                std::memset(dst, 0, bytes);
            return bytes;
        }

        bool LatestFrame(std::vector<uint8_t> &rgba, uint32_t &width, uint32_t &height, uint64_t &serial)
        {
            std::lock_guard<std::mutex> lock(m_frameMutex);
            while (!m_ready.empty() && m_ready.front().generated) // nobody took it
                m_ready.pop_front();
            if (m_ready.empty())
                return false;
            // Oldest first, so that every frame of the game is shown once.
            Swap(rgba);
            width = m_ready.front().w;
            height = m_ready.front().h;
            m_ready.pop_front();
            serial = ++m_shownSerial;
            return true;
        }

        // Until a frame is there that has not been shown; false after `ms`.
        bool WaitFrame(int ms)
        {
            std::unique_lock<std::mutex> lock(m_frameMutex);
            return m_frameCv.wait_for(lock, std::chrono::milliseconds(ms), [this] { return HaveReal(); });
        }
        bool HaveReal() const // m_frameMutex
        {
            return std::any_of(m_ready.begin(), m_ready.end(), [](const Ready &r) { return !r.generated; });
        }
        // The generated picture that goes before the next one, if there is one.
        bool TakeBetween(std::vector<uint8_t> &rgba, uint32_t &width, uint32_t &height)
        {
            std::lock_guard<std::mutex> lock(m_frameMutex);
            if (m_ready.empty() || !m_ready.front().generated)
                return false;
            Swap(rgba);
            width = m_ready.front().w;
            height = m_ready.front().h;
            m_ready.pop_front();
            return true;
        }

        // Takes the first picture; the memory of the one shown before is used again (fresh memory costs a millisecond and more).
        void Swap(std::vector<uint8_t> &rgba) // m_frameMutex
        {
            if (!rgba.empty() && m_spare.size() < 4)
                m_spare.push_back(std::move(rgba));
            rgba = std::move(m_ready.front().px);
        }

        void SetSpriteHook(GSSpriteHook hook) { m_iface.set_sprite_hook(hook); }
        void SetSpriteHookWorld(bool world) { m_iface.set_sprite_hook_world(world); }
        void SetSoftFrame(float amount, float picture) { m_iface.set_soft_frame(amount, picture); }
        std::shared_ptr<std::vector<uint8_t>> m_late; // newest finished ReadFifoLate data (m_mutex)

        // SignalInterface: the CSR bits and SIGLBLID, as the runtime's own front end sets them.
        bool on_signal(uint64_t payload) override
        {
            if (m_regs)
            {
                const uint32_t id = static_cast<uint32_t>(payload), mask = static_cast<uint32_t>(payload >> 32);
                uint32_t lo = static_cast<uint32_t>(m_regs->siglblid);
                lo = (lo & ~mask) | (id & mask);
                m_regs->siglblid = (m_regs->siglblid & 0xFFFFFFFF00000000ull) | lo;
                m_regs->csr.fetch_or(0x1u);
            }
            return false;
        }
        bool on_finish(uint64_t) override
        {
            if (m_regs)
                m_regs->csr.fetch_or(0x2u);
            return false;
        }
        bool on_label(uint64_t payload) override
        {
            if (m_regs)
            {
                const uint32_t id = static_cast<uint32_t>(payload), mask = static_cast<uint32_t>(payload >> 32);
                uint32_t hi = static_cast<uint32_t>(m_regs->siglblid >> 32);
                hi = (hi & ~mask) | (id & mask);
                m_regs->siglblid = (uint64_t(hi) << 32) | (m_regs->siglblid & 0xFFFFFFFFull);
            }
            return false;
        }

    private:
        // A vblank happened since the last command: the frame so far goes out before what follows.
        void QueueVsyncIfDueLocked()
        {
            if (!m_regs)
                return;
            const uint64_t tick = m_regs->vsyncTick.load(std::memory_order_acquire);
            if (tick == m_lastQueuedTick)
                return;
            m_lastQueuedTick = tick;
            Command v;
            v.kind = Command::Kind::Vsync;
            v.tick = tick;
            const uint64_t priv[15] = {m_regs->pmode,   m_regs->smode1,  m_regs->smode2,  m_regs->srfsh,    m_regs->synch1,
                                       m_regs->synch2,  m_regs->syncv,   m_regs->dispfb1, m_regs->display1, m_regs->dispfb2,
                                       m_regs->display2, m_regs->extbuf, m_regs->extdata, m_regs->extwrite, m_regs->bgcolor};
            std::memcpy(v.priv, priv, sizeof(priv));
            Record(v);
            m_queue.push_back(std::move(v));
        }

        bool Init()
        {
            Util::register_thread_index(0);
            if (!Context::init_loader(nullptr))
            {
                std::fprintf(stderr, "[pgs] no Vulkan loader/MoltenVK (set GRANITE_VULKAN_LIBRARY)\n");
                return false;
            }
            m_ctx.set_num_thread_indices(1);
            if (!m_ctx.init_instance_and_device(nullptr, 0, nullptr, 0,
                                                CONTEXT_CREATION_ENABLE_PUSH_DESCRIPTOR_BIT |
                                                    CONTEXT_CREATION_ENABLE_DESCRIPTOR_HEAP_BIT |
                                                    CONTEXT_CREATION_ENABLE_DESCRIPTOR_BUFFER_BIT))
            {
                std::fprintf(stderr, "[pgs] Vulkan device creation failed\n");
                return false;
            }
            m_device.set_context(m_ctx);
            // paraLLEl-GS moves to the next frame context on every flush; with few contexts it stalls on the GPU.
            m_device.init_frame_contexts(12);
            ParallelGS::GSOptions opts = {};
            // SSAA from the display settings. Only a session that starts with SSAA on can change it live
            // (dynamic super sampling keeps extra VRAM copies and costs time even at 1x).
            {
                int maxSS = 4;
                if (m_device.supports_subgroup_size_log2(true, 3, 6))
                    maxSS = 8;
                if (m_device.supports_subgroup_size_log2(true, 4, 6))
                    maxSS = 16;
                g_ps2xPgsMaxSuperSampling.store(maxSS);
                g_ps2xPgsStrong.store(m_device.get_gpu_properties().deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
                {
                    const auto &mem = m_device.get_memory_properties();
                    uint64_t own = 0;
                    for (uint32_t i = 0; i < mem.memoryHeapCount; ++i)
                        if (mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                            own = std::max<uint64_t>(own, mem.memoryHeaps[i].size);
                    g_ps2xPgsLarge.store(g_ps2xPgsStrong.load() && maxSS >= 16 && own >= (uint64_t(15) << 29)); // 7.5: "8 GB" cards report a little less
                }
                const int ss0 = std::min(ps2xSettingsStartupSuperSampling(), maxSS);
                opts.dynamic_super_sampling = ss0 != 1; // 0 = automatic
                opts.super_sampling = ParallelGS::SuperSampling(ss0 > 1 ? ss0 : 1);
                m_curHiRes = ss0 >= 2 && (g_ps2xPgsHiResScanout.load() || g_ps2xPgsUpscaler.load() != 0);
                m_curQuad = ss0 == 16 && g_ps2xPgsUpscaler.load() == 0 && g_ps2xPgsQuadScanout.load();
                opts.super_sampled_textures = m_curHiRes; // the game copies its finished frame as a texture
                g_ps2xPgsDynamicSuperSampling.store(opts.dynamic_super_sampling);
                m_curSuperSampling = ss0 > 1 ? ss0 : 1;
                std::fprintf(stderr, "[pgs] SSAA %dx at start (max %dx, live changes %s)\n", m_curSuperSampling, maxSS,
                             opts.dynamic_super_sampling ? "on" : "off");
            }
            // Shaders finished in earlier sessions. Not every graphics driver keeps them by itself.
            m_cacheDir = ps2xCacheDir();
            {
                std::ifstream in(m_cacheDir / "shaders.bin", std::ios::binary);
                const std::vector<char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                m_device.init_pipeline_cache(reinterpret_cast<const uint8_t *>(data.data()), data.size());
                m_cacheSize = data.size();
            }
            const std::string variants = (m_cacheDir / "variants.txt").string();
            opts.variant_file = variants.c_str();
            if (!m_iface.init(&m_device, opts))
            {
                std::fprintf(stderr, "[pgs] paraLLEl-GS init failed\n");
                return false;
            }
            m_iface.set_signal_interface(this);
            {
                // New textures: with memory of its own to spare, all of them are loaded ahead and stay. Otherwise only what is
                // on the screen, and what has not been seen for ten seconds goes.
                const auto &mem = m_device.get_memory_properties();
                uint64_t own = 0;
                for (uint32_t i = 0; i < mem.memoryHeapCount; ++i)
                    if (mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                        own = std::max<uint64_t>(own, mem.memoryHeaps[i].size);
                const bool card = g_ps2xPgsStrong.load(), ahead = card && own >= (uint64_t(6) << 30);
                m_iface.set_texture_memory(ahead ? size_t(3) << 30 : card && own >= (uint64_t(4) << 30) ? size_t(1) << 30 : size_t(384) << 20, ahead);
                std::fprintf(stderr, "[textures] %.1f GB of graphics memory, %s\n", double(own) / 1073741824.0, ahead ? "all loaded ahead" : "loaded when seen");
            }
            std::fprintf(stderr, "[pgs] paraLLEl-GS running on %s\n", m_device.get_gpu_properties().deviceName);
            return true;
        }

        void Run()
        {
            const bool ok = Init();
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_initOk = ok;
                m_initDone = true;
            }
            m_initCv.notify_all();
            if (!ok)
                return;
            std::deque<Command> batch;
            for (;;)
            {
                g_ps2xPgsWhere.store("idle", std::memory_order_relaxed);
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    // With no GS traffic (a still screen) vblanks still need scanouts.
                    if (!m_cv.wait_for(lock, std::chrono::milliseconds(8), [&] { return !m_queue.empty(); }))
                    {
                        QueueVsyncIfDueLocked();
                        if (m_queue.empty())
                            continue;
                    }
                    // Take everything queued in one go: producers then rarely meet this thread on the lock.
                    batch.swap(m_queue);
                    m_queuedBytes = 0;
                    m_space.notify_all();
                }
                while (!batch.empty())
                {
                Command c = std::move(batch.front());
                batch.pop_front();
                switch (c.kind)
                {
                case Command::Kind::Gif:
                {
                    g_ps2xPgsWhere.store("GIF packet", std::memory_order_relaxed);
                    static const char *trapDir = std::getenv("PS2X_GIF_TRAP");
                    const uint32_t hitsBefore = trapDir ? g_pgsTrapHits.load(std::memory_order_relaxed) : 0u;
                    static std::deque<std::pair<uint32_t, std::vector<uint8_t>>> ring;
                    if (trapDir)
                    {
                        // The parser state this packet starts from, as a pseudo entry (path | 0x100).
                        const auto &gp = m_iface.get_gif_path(c.path);
                        std::vector<uint8_t> st(sizeof(gp));
                        std::memcpy(st.data(), &gp, sizeof(gp));
                        ring.emplace_back(c.path | 0x100u, std::move(st));
                    }
                    m_iface.gif_transfer(c.path, c.data.data(), c.data.size());
                    if (trapDir)
                    {
                        // Shadow parse: only tag headers, the GIF rules applied to the same bytes. When paraLLEl-GS
                        // ends a packet somewhere else, this packet is where it went wrong: dump the ring with it.
                        static uint64_t shadowLeft[4] = {};
                        // Last ~16 MB of path-2 packets as paraLLEl-GS received them (u32 producer<<8 | path).
                        static std::deque<std::pair<uint32_t, std::vector<uint8_t>>> s_hist;
                        static size_t s_histBytes = 0;
                        static uint32_t desyncDumps = 0;
                        auto remaining = [](const ParallelGS::GIFTagBits &t, uint32_t loop, uint32_t reg) -> uint64_t
                        {
                            const uint64_t nloop = t.NLOOP, nreg = t.NREG ? t.NREG : 16u;
                            if (loop >= nloop)
                                return 0u;
                            if (t.FLG == 0u)
                                return (nloop - loop) * nreg - reg;
                            if (t.FLG == 1u)
                                return (nloop * nreg + 1u) / 2u - (loop * nreg + reg) / 2u;
                            return nloop - loop;
                        };
                        {
                            const uint8_t *d = c.data.data();
                            const uint64_t n = c.data.size() / 16u;
                            uint64_t q = 0, &left = shadowLeft[c.path & 3u];
                            while (q < n)
                            {
                                if (left == 0u)
                                {
                                    uint64_t lo, hi;
                                    std::memcpy(&lo, d + q * 16u, 8);
                                    std::memcpy(&hi, d + q * 16u + 8u, 8);
                                    const uint64_t nloop = lo & 0x7FFFu, flg = (lo >> 58) & 3u;
                                    const uint64_t nreg = ((lo >> 60) & 0xFu) ? ((lo >> 60) & 0xFu) : 16u;
                                    left = flg == 0u ? nloop * nreg : (flg == 1u ? (nloop * nreg + 1u) / 2u : nloop);
                                    // A tag no game sends: PACKED with a reserved register (0xB) or a huge PACKED body.
                                    bool bad = false;
                                    if (flg == 0u && nloop != 0u)
                                    {
                                        for (uint64_t r = 0; r < nreg; ++r)
                                            bad |= ((hi >> (4u * r)) & 0xFu) == 0xBu;
                                        bad |= nloop * nreg > 0x8000u;
                                    }
                                    static uint32_t badDumps = 0;
                                    if (bad && c.path == 2u && badDumps < 4u)
                                    {
                                        g_pgsBadTagHits.fetch_add(1, std::memory_order_relaxed);
                                        char path[600];
                                        std::snprintf(path, sizeof(path), "%s/gsbadtag_%02u.bin", trapDir, badDumps++);
                                        if (FILE *f = std::fopen(path, "wb"))
                                        {
                                            const uint64_t hdr0[2] = {lo, q * 16u}; // the tag, its offset in the last packet
                                            std::fwrite(hdr0, 8, 2, f);
                                            for (const auto &e : s_hist)
                                            {
                                                const uint32_t hdr[2] = {e.first, static_cast<uint32_t>(e.second.size())};
                                                std::fwrite(hdr, 4, 2, f);
                                                std::fwrite(e.second.data(), 1, e.second.size(), f);
                                            }
                                            const uint32_t hdr[2] = {c.path, static_cast<uint32_t>(c.data.size())};
                                            std::fwrite(hdr, 4, 2, f);
                                            std::fwrite(c.data.data(), 1, c.data.size(), f);
                                            std::fclose(f);
                                        }
                                        std::fprintf(stderr, "[gsbadtag] path 2 tag 0x%016llx regs 0x%016llx at +%llu of a %zu-byte packet -> %s\n",
                                                     (unsigned long long)lo, (unsigned long long)hi, (unsigned long long)(q * 16u), c.data.size(), path);
                                    }
                                    ++q;
                                    continue;
                                }
                                const uint64_t t = std::min(left, n - q);
                                left -= t;
                                q += t;
                            }
                            if (c.path == 2u)
                            {
                                s_hist.emplace_back(c.path | (c.producer << 8), c.data);
                                s_histBytes += c.data.size();
                                while (s_histBytes > (16u << 20) && !s_hist.empty())
                                {
                                    s_histBytes -= s_hist.front().second.size();
                                    s_hist.pop_front();
                                }
                            }
                            const auto &gp = m_iface.get_gif_path(c.path);
                            const uint64_t pgsLeft = remaining(gp.tag, gp.loop, gp.reg);
                            if (pgsLeft != left)
                            {
                                ring.emplace_back(c.path, c.data);
                                if (desyncDumps < 8u)
                                {
                                    char path[600];
                                    std::snprintf(path, sizeof(path), "%s/gsdesync_%02u.bin", trapDir, desyncDumps++);
                                    if (FILE *f = std::fopen(path, "wb"))
                                    {
                                        const uint64_t regs[2] = {left, pgsLeft};
                                        std::fwrite(regs, 8, 2, f);
                                        for (const auto &e : ring)
                                        {
                                            const uint32_t hdr[2] = {e.first, static_cast<uint32_t>(e.second.size())};
                                            std::fwrite(hdr, 4, 2, f);
                                            std::fwrite(e.second.data(), 1, e.second.size(), f);
                                        }
                                        std::fclose(f);
                                    }
                                    std::fprintf(stderr, "[gsdesync] path %u: shadow left %llu, paraLLEl-GS left %llu (packet %zu bytes) -> %s\n",
                                                 c.path, (unsigned long long)left, (unsigned long long)pgsLeft, c.data.size(), path);
                                }
                                ring.pop_back();
                                left = pgsLeft; // follow paraLLEl-GS so the next divergence is caught too
                            }
                        }
                        ring.emplace_back(c.path, c.data);
                        while (ring.size() > 96u)
                            ring.pop_front();
                        static uint32_t dumps = 0;
                        // Only readbacks in a format the GS does not have (the corrupted ones).
                        const uint32_t spsm = static_cast<uint32_t>(g_pgsTrapBitbltbuf.load() >> 24) & 0x3Fu;
                        const bool oddPsm = !(spsm == 0x00 || spsm == 0x01 || spsm == 0x02 || spsm == 0x0A || spsm == 0x12 ||
                                              spsm == 0x13 || spsm == 0x14 || spsm == 0x1B || spsm == 0x24 || spsm == 0x2C ||
                                              spsm == 0x30 || spsm == 0x31 || spsm == 0x32 || spsm == 0x3A);
                        if (g_pgsTrapHits.load(std::memory_order_relaxed) != hitsBefore && oddPsm && dumps < 16u)
                        {
                            char path[600];
                            std::snprintf(path, sizeof(path), "%s/gstrap_%02u.bin", trapDir, dumps++);
                            if (FILE *f = std::fopen(path, "wb"))
                            {
                                const uint64_t regs[2] = {g_pgsTrapBitbltbuf.load(), g_pgsTrapTrxreg.load()};
                                std::fwrite(regs, 8, 2, f);
                                for (const auto &e : ring)
                                {
                                    const uint32_t hdr[2] = {e.first, static_cast<uint32_t>(e.second.size())};
                                    std::fwrite(hdr, 4, 2, f);
                                    std::fwrite(e.second.data(), 1, e.second.size(), f);
                                }
                                std::fclose(f);
                            }
                            std::fprintf(stderr, "[gstrap] readback bitbltbuf=0x%llx trxreg=0x%llx from a path-%u packet -> %s\n",
                                         (unsigned long long)g_pgsTrapBitbltbuf.load(), (unsigned long long)g_pgsTrapTrxreg.load(), c.path, path);
                        }
                    }
                    break;
                }
                case Command::Kind::Reg:
                    m_iface.write_register(static_cast<ParallelGS::RegisterAddr>(c.reg), c.value);
                    break;
                case Command::Kind::Fifo:
                    g_ps2xPgsWhere.store("readback", std::memory_order_relaxed);
                    if (c.late)
                    {
                        m_iface.read_transfer_fifo(c.late->data(), c.bytes / 16u);
                        std::lock_guard<std::mutex> lock(m_mutex);
                        m_late = c.late;
                        break;
                    }
                    m_iface.read_transfer_fifo(c.dst, c.bytes / 16u);
                    {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        *c.done = true;
                    }
                    m_doneCv.notify_all();
                    break;
                case Command::Kind::Vsync:
                    g_ps2xPgsWhere.store("scanout", std::memory_order_relaxed);
                    Scanout(c);
                    if (m_recordVramTick.load(std::memory_order_acquire) == c.tick + 1u)
                    {
                        m_recordVramTick.store(0, std::memory_order_relaxed);
                        m_iface.flush();
                        const void *vram = m_iface.map_vram_read(0, 4u << 20);
                        if (FILE *v = vram ? std::fopen(m_recordVram.c_str(), "wb") : nullptr)
                        {
                            std::fwrite(vram, 1, 4u << 20, v);
                            std::fclose(v);
                        }
                    }
                    break;
                case Command::Kind::Camera:
                    if (m_temporal)
                        m_temporal->Camera(reinterpret_cast<const float *>(c.data.data()));
                    break;
                case Command::Kind::Stop:
                    return;
                }
                }
            }
        }

        void Scanout(const Command &c)
        {
            auto &priv = m_iface.get_priv_register_state();
            for (int i = 0; i < 15; ++i)
                priv.qwords_lo[i * 2] = c.priv[i];
            // The runtime's GS stubs leave SMODE1 unset; paraLLEl-GS needs the video mode from it: NTSC then.
            const uint32_t cmod = priv.smode1.CMOD, lc = priv.smode1.LC;
            if (cmod != ParallelGS::SMODE1Bits::CMOD_NTSC && cmod != ParallelGS::SMODE1Bits::CMOD_PAL &&
                lc != ParallelGS::SMODE1Bits::LC_VGA && lc != ParallelGS::SMODE1Bits::LC_HDTV && lc != ParallelGS::SMODE1Bits::LC_UNKNOWN_29)
            {
                priv.smode1.CMOD = ParallelGS::SMODE1Bits::CMOD_NTSC;
                priv.smode1.LC = ParallelGS::SMODE1Bits::LC_ANALOG;
            }
            ParallelGS::VSyncInfo info = {};
            info.phase = static_cast<uint32_t>(c.tick & 1u);
            info.dst_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            info.dst_stage = VK_PIPELINE_STAGE_2_COPY_BIT;
            info.dst_access = VK_ACCESS_2_TRANSFER_READ_BIT;
            info.force_progressive = true;
            info.anti_blur = true;
            info.adapt_to_internal_horizontal_resolution = true;
            info.high_resolution_scanout = m_curHiRes && m_curSuperSampling >= 2;
            info.quad_resolution_scanout = m_curQuad && m_curSuperSampling == 16;
            m_iface.flush();
            ParallelGS::ScanoutResult res = m_iface.vsync(info);
            const bool leftOut = m_iface.shown_frame_left_out();
            m_busyNow = m_iface.consume_gpu_busy_ms();
            m_iface.set_half_rate(HalfRate());
            const int upscaler = g_ps2xPgsUpscaler.load(std::memory_order_relaxed);
            const int amd = g_ps2xPgsAmdFrames.load(std::memory_order_relaxed);
            {
                GsTemporal::Options o;
                o.upscaler = upscaler == 2 ? GsTemporal::Upscaler::Fsr2 : upscaler == 3 ? GsTemporal::Upscaler::Fsr3 : upscaler == 4 ? GsTemporal::Upscaler::Fsr4 : GsTemporal::Upscaler::None;
                // 1 performance: 512x448 to 1024x896. 2 quality: 1024x896 to 1536x1344. 3 best: the same from 16 samples to 2048x1792.
                const int level = std::clamp(g_ps2xPgsUpscale.load(std::memory_order_relaxed), 1, 3);
                o.input = level >= 2 && m_curHiRes && (m_curSuperSampling == 4 || m_curSuperSampling == 16) ? 2 : 1;
                o.samples = m_curSuperSampling;
                o.scale = o.input == 1 ? 2 : level + 1;
                // Without FSR: three and more times 512x448. Up to four from the 16 samples themselves; what is above that, and
                // everything on chips with fewer samples, is gathered over several frames.
                m_times = 0;
                if (upscaler == 0 && g_ps2xPgsSuperSampling.load(std::memory_order_relaxed) >= 4)
                {
                    const int times = g_ps2xPgsInternal.load(std::memory_order_relaxed);
                    if (times == 3 && m_curQuad)
                        m_times = 3;
                    else if (times >= 5 && m_curQuad)
                        o.upscaler = GsTemporal::Upscaler::Fsr3, o.input = 4, o.scale = std::min(times, 6);
                    else if (times >= 3 && !m_curQuad && m_curHiRes && m_curSuperSampling == 4)
                        o.upscaler = GsTemporal::Upscaler::Fsr3, o.input = 2, o.scale = std::min(times, 4);
                }
                o.generate = amd == 1 || (amd == 2 && m_half.on);
                if (!m_temporal && (o.upscaler != GsTemporal::Upscaler::None || amd != 0))
                    m_temporal = std::make_unique<GsTemporal::Engine>(m_device, m_iface);
                const bool use = o.upscaler != GsTemporal::Upscaler::None || o.generate;
                m_iface.set_game_frame_listener(use ? m_temporal.get() : nullptr);
                if (m_temporal)
                    m_temporal->SetOptions(o);
            }
            // Pictures of our own (button signs, the wide title): textures/menu/pictures.pak, whatever textures are chosen.
            if (!m_picturesTried && !g_ps2xPgsTexturePack.empty())
            {
                m_picturesTried = true;
                const std::string pack = g_ps2xPgsTexturePack.substr(0, g_ps2xPgsTexturePack.find_last_of("/\\") + 1) + "menu/pictures.pak";
                std::fprintf(stderr, "[pictures] %s\n", m_iface.set_picture_pack(pack.c_str()) ? "open" : "none");
            }
            // New textures switched on or off in the settings menu.
            if (const bool wantTex = g_ps2xPgsNewTextures.load(std::memory_order_relaxed) && !g_ps2xPgsTexturePack.empty(); wantTex != m_newTextures)
            {
                m_newTextures = wantTex;
                const bool open = m_iface.set_texture_pack(wantTex ? g_ps2xPgsTexturePack.c_str() : nullptr);
                std::fprintf(stderr, "[textures] %s\n", !wantTex ? "original" : open ? "new" : "pack not readable");
            }
            // SSAA changed in the settings menu: switch between frames.
            if (g_ps2xPgsDynamicSuperSampling.load(std::memory_order_relaxed))
            {
                const int level = g_ps2xPgsUpscale.load(std::memory_order_relaxed);
                const int asked = upscaler == 0 ? g_ps2xPgsSuperSampling.load(std::memory_order_relaxed) : 
                                  // FSR 2 leaves steps on the edges of what moves unless each point comes smoothed already.
                                  (level >= 3 || (level == 2 && upscaler == 2 && g_ps2xPgsStrong.load())) && g_ps2xPgsMaxSuperSampling.load() >= 16 ? 16 : level >= 2 ? 4 : 1;
                const int step = asked == 0 ? AutoSuperSampling() : 0;
                if (asked != 0) // when it is switched on again it starts to measure from there
                {
                    m_auto = {};
                    m_auto.t0 = std::chrono::steady_clock::now();
                }
                const int want = asked == 0 ? (step == 7 ? 16 : step == 6 ? 8 : step == 3 ? 2 : std::min(step, 4)) : std::max(1, std::min(asked, g_ps2xPgsMaxSuperSampling.load()));
                const bool hiRes = asked == 0 ? step == 3 || step >= 5 : want >= 2 && (upscaler != 0 || g_ps2xPgsHiResScanout.load(std::memory_order_relaxed));
                m_curQuad = asked == 0 ? step == 7 : hiRes && upscaler == 0 && want == 16 && g_ps2xPgsQuadScanout.load(std::memory_order_relaxed);
                if (want != m_curSuperSampling || hiRes != m_curHiRes)
                {
                    m_iface.set_super_sampling_rate(ParallelGS::SuperSampling(want), true, hiRes);
                    std::fprintf(stderr, "[pgs] SSAA %dx -> %dx%s\n", m_curSuperSampling, want, hiRes ? ", double resolution" : "");
                    m_curSuperSampling = want;
                    m_curHiRes = hiRes;
                }
            }
            {
                // [pgsstat] once a second: paraLLEl-GS work per frame and bridge time per frame.
                const ParallelGS::FlushStats fs = m_iface.consume_flush_stats();
                m_auto.prims += fs.num_primitives;
                static uint64_t sPrims = 0, sPasses = 0, sCopies = 0, sPal = 0, sFrames = 0;
                static auto sT0 = std::chrono::steady_clock::now();
                sPrims += fs.num_primitives; sPasses += fs.num_render_passes; sCopies += fs.num_copies; sPal += fs.num_palette_updates;
                if (++sFrames >= 60u)
                {
                    const auto t1 = std::chrono::steady_clock::now();
                    const double ms = std::chrono::duration<double, std::milli>(t1 - sT0).count();
                    std::fprintf(stderr, "[pgsstat] per frame: prims=%llu passes=%llu copies=%llu palettes=%llu | %.1f ms/frame wall\n",
                                 (unsigned long long)(sPrims / sFrames), (unsigned long long)(sPasses / sFrames),
                                 (unsigned long long)(sCopies / sFrames), (unsigned long long)(sPal / sFrames), ms / sFrames);
                    sPrims = sPasses = sCopies = sPal = sFrames = 0;
                    sT0 = t1;
                }
            }

            if (++m_vsyncs == 1800u || m_vsyncs % 18000u == 0u)
                SaveShaders();

            // The previous frame's readback is done by now (a frame of GPU time ago): publish it.
            Publish();
            static uint32_t s_logged = 0;
            if ((c.tick % 300u) == 0u || s_logged < 3u)
            {
                ++s_logged;
                std::fprintf(stderr, "[pgs] vsync tick=%llu pmode=%llx smode1=%llx smode2=%llx dispfb1=%llx display1=%llx dispfb2=%llx display2=%llx image=%ux%u fmt=%d internal=%ux%u frameSum=%llu\n",
                             (unsigned long long)c.tick, (unsigned long long)c.priv[0], (unsigned long long)c.priv[1],
                             (unsigned long long)c.priv[2], (unsigned long long)c.priv[7], (unsigned long long)c.priv[8],
                             (unsigned long long)c.priv[9], (unsigned long long)c.priv[10], res.image ? res.image->get_width() : 0u,
                             res.image ? res.image->get_height() : 0u, res.image ? int(res.image->get_format()) : -1,
                             res.internal_width, res.internal_height, (unsigned long long)m_lastSum);
            }
            if (!res.image || leftOut)
                return;
            GsTemporal::Result made;
            if (m_temporal)
            {
                made = m_temporal->Process(*res.image);
                g_ps2xPgsNoFsr4.store(!m_temporal->Fsr4Works(), std::memory_order_relaxed);
            }
            // The GPU is three frames behind: wait for it and show those instead of dropping them, else a slow scene would
            // never publish a frame at all.
            for (;;)
            {
                Pending *oldest = nullptr;
                int frames = 0;
                for (auto &p : m_pendingRing)
                    if (p.valid)
                    {
                        frames += !p.generated;
                        if (!oldest || p.seq < oldest->seq)
                            oldest = &p;
                    }
                if (frames < 3)
                    break;
                oldest->fence->wait();
                PublishSlot(*oldest);
            }
            uint32_t showW = uint32_t(g_ps2xShowW.load(std::memory_order_relaxed)), showH = uint32_t(g_ps2xShowH.load(std::memory_order_relaxed));
            if (m_times == 3)
                showW = std::min(showW ? showW : 1536u, 1536u), showH = std::min(showH ? showH : 1344u, 1344u);
            if (made.between)
                ReadBack(m_shrinker.Fit(*made.between, showW, showH, 1), true);
            ReadBack(m_shrinker.Fit(made.picture ? *made.picture : *res.image, showW, showH, 0), false);
        }

        // On a thread of its own: it is some ten megabytes.
        void SaveShaders()
        {
            if (m_saving.exchange(true))
                return;
            std::thread([this]
            {
                struct Done { std::atomic<bool> &b; ~Done() { b.store(false); } } done{m_saving};
                const size_t size = m_device.get_pipeline_cache_size();
                if (size <= m_cacheSize + 1024u)
                    return;
                std::vector<uint8_t> data(size);
                if (!m_device.get_pipeline_cache_data(data.data(), size))
                    return;
                const std::filesystem::path part = m_cacheDir / "shaders.part";
                {
                    std::ofstream out(part, std::ios::binary | std::ios::trunc);
                    out.write(reinterpret_cast<const char *>(data.data()), std::streamsize(size));
                    if (!out)
                        return;
                }
                std::error_code ec;
                std::filesystem::rename(part, m_cacheDir / "shaders.bin", ec);
                m_cacheSize = size;
                std::fprintf(stderr, "[pgs] shaders kept for the next start: %.1f MB\n", double(size) / 1048576.0);
            }).detach();
        }

        void ReadBack(const Image &image, bool generated)
        {
            const uint32_t w = image.get_width(), h = image.get_height();
            BufferCreateInfo bi = {};
            bi.size = VkDeviceSize(w) * h * 4u;
            bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            bi.domain = BufferDomain::CachedHost;
            Pending *free = nullptr;
            for (auto &p : m_pendingRing)
                if (!p.valid)
                    free = &p;
            if (!free)
                return;
            Pending &slot = *free;
            slot.buffer = m_device.create_buffer(bi);
            auto cmd = m_device.request_command_buffer();
            cmd->copy_image_to_buffer(*slot.buffer, image, 0, {}, {w, h, 1}, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1});
            cmd->barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                         VK_ACCESS_2_HOST_READ_BIT);
            slot.fence.reset();
            m_device.submit(cmd, &slot.fence);
            slot.w = w;
            slot.h = h;
            slot.seq = ++m_pendingSeq;
            slot.valid = true;
            slot.generated = generated;
        }

        // Every second frame only? Setting: never, always, or by itself, when the graphics chip cannot keep up at the lowest
        // quality; back when it would have plenty of room for all of them. Called once a frame.
        bool HalfRate()
        {
            auto &h = m_half;
            const int want = g_ps2xPgsHalfRate.load(std::memory_order_relaxed);
            bool on = want == 1 || (want == 2 && h.on);
            h.busy += m_busyNow;
            if (want == 2 && ++h.frames >= 15)
            {
                const auto now = std::chrono::steady_clock::now();
                const double wall = std::chrono::duration<double, std::milli>(now - h.t0).count() / h.frames, busy = h.busy / h.frames;
                h.t0 = now;
                h.frames = 0;
                h.busy = 0.0;
                if (!on)
                {
                    h.votes = (m_curSuperSampling == 1 || g_ps2xPgsUpscaler.load(std::memory_order_relaxed) != 0) && wall > 17.6 && busy > (g_ps2xPgsUpscaler.load(std::memory_order_relaxed) ? 9.0 : 14.0) ? // FSR's own time is not in it
                                  h.votes + 1 : 0;
                    if (h.votes >= 4) // a second at the lowest quality and still too slow
                    {
                        on = true;
                        h.votes = 0;
                        h.back = now + std::chrono::seconds(8);
                        std::fprintf(stderr, "[halfrate] on: gpu %.1f ms, frame %.1f ms\n", busy, wall);
                    }
                }
                else
                {
                    h.votes = wall < 17.2 && busy * 2.0 < 10.5 && now > h.back ? h.votes + 1 : 0; // busy = half of the frames
                    if (h.votes >= 8)
                    {
                        on = false;
                        h.votes = 0;
                        std::fprintf(stderr, "[halfrate] off: gpu %.1f ms, frame %.1f ms\n", busy, wall);
                    }
                }
            }
            h.on = on;
            g_ps2xPgsHalfNow.store(on, std::memory_order_relaxed);
            return on;
        }

        // Automatic anti-aliasing: the highest of 1x, 2x and 4x that keeps 60 fps here. Called once a frame. The GPU lowers
        // its clock when it has little to do, so its busy time does not tell how much more it could do: the next level is
        // tried for a moment instead, and given up within a few frames when the pace drops.
        int AutoSuperSampling()
        {
            auto &a = m_auto;
            const int curStep = !m_curHiRes ? m_curSuperSampling : m_curSuperSampling == 2 ? 3 : m_curSuperSampling <= 4 ? 5 : m_curSuperSampling <= 8 ? 6 : 7;
            // A graphics card of its own: 8x and 16x too (steps 6 and 7), and no step back in loading screens.
            const bool strong = g_ps2xPgsStrong.load(std::memory_order_relaxed);
            a.busy += m_busyNow;
            if (++a.frames < 8)
                return curStep;
            const auto now = std::chrono::steady_clock::now();
            const double wall = std::chrono::duration<double, std::milli>(now - a.t0).count() / a.frames;
            const double busy = a.busy / a.frames;
            const double prims = double(a.prims) / a.frames;
            a.t0 = now;
            a.busy = 0.0;
            a.frames = 0;
            a.prims = 0;
            if (m_half.on) // half of the frames are left out already: no room for more
            {
                a.calm = a.slow = a.since = 0;
                return 1;
            }
            // Steps: 1x, 2x, 3 = 2x shown at double resolution (a checkerboard with the gaps filled in), 5 = 4x shown
            // at double resolution. Plain 4x costs more than 3 and looks softer.
            const auto up = [](int v) { return v == 3 ? 5 : v + 1; };
            const auto down = [](int v) { return v >= 6 ? v - 1 : v >= 4 ? 3 : v - 1; };
            const int cur = curStep, maxSS = g_ps2xPgsMaxSuperSampling.load() < 4 ? 3 : !strong ? 5 : g_ps2xPgsMaxSuperSampling.load() >= 16 ? 7 : 5;
            if (++a.logged >= 38)
            {
                a.logged = 0;
                std::fprintf(stderr, "[autoaa] %dx gpu %.1f ms, frame %.1f ms, prims %.0f\n", cur, busy, wall, prims);
            }
            a.since++;
            // Loading screens: the next place starts at what the last one held, 2x or 2x at double resolution.
            if (prims < 200.0)
            {
                a.calm = a.slow = a.since = 0;
                a.arrival = true;
                a.hold = 5.0;
                a.blocked = now;
                return strong ? std::max(cur, 3) : std::clamp(cur, 2, 3);
            }
            // Before it gets slow: a camera cut to a much larger view at 4x, or arriving in a full place.
            if (!strong && (cur == 5 && prims > 6000.0 && prims > a.upPrims * 1.4) || (!strong && cur == 3 && a.arrival && prims > 15000.0))
            {
                a.hold = 3.0;
                a.blocked = now + std::chrono::seconds(3);
                a.blockedPrims = prims;
                a.calm = a.slow = a.since = 0;
                std::fprintf(stderr, "[autoaa] %dx -> %dx ahead of time: gpu %.1f ms, frame %.1f ms, prims %.0f\n", cur, down(cur), busy, wall, prims);
                return down(cur);
            }
            // Slow because of the GPU? Right after a step up it may still be speeding up.
            const bool slow = wall > 17.4 && busy > 14.5;
            a.slow = slow ? a.slow + 1 : 0;
            const int patience = cur >= 5 ? 4 : 2; // the first frames of a new mode may also build shaders
            if (cur > 1 && ((a.slow >= 3 && a.since >= patience) || (a.slow >= 2 && wall > 21.0 && a.since >= patience)))
            {
                const int next = wall > 27.0 && a.since >= 40 ? 1 : down(cur); // a failed try: the step before was fine
                if (a.arrival) // the first moments of a place (textures, effects) say little about the rest
                    a.hold = 3.0;
                else if (a.since < 40) // the try failed: longer until the next one each time
                    a.hold = std::min(180.0, a.hold * 2.0);
                else
                    a.hold = 10.0;
                a.blocked = now + std::chrono::milliseconds(int(a.hold * 1000.0));
                a.blockedPrims = prims;
                a.calm = a.slow = a.since = 0;
                std::fprintf(stderr, "[autoaa] %dx -> %dx: gpu %.1f ms, frame %.1f ms, prims %.0f\n", cur, next, busy, wall, prims);
                return next;
            }
            // Menus and loading screens say nothing about the place that follows.
            if (prims < (strong ? 1000.0 : 3000.0) || wall > 17.2 || cur >= maxSS || busy > (cur >= 5 ? 6.0 : cur == 3 ? 11.0 : 14.0))
            {
                a.calm = 0;
                return cur;
            }
            // A much lighter view than the one where it failed: another place.
            if (now < a.blocked && prims > a.blockedPrims * 0.6)
                return cur;
            if (++a.calm < (cur >= 3 && !strong ? 24 : 8)) // about one second, three before 4x
                return cur;
            if (now > a.blocked + std::chrono::seconds(30))
                a.hold = 5.0;
            a.calm = a.slow = a.since = 0;
            a.arrival = false;
            a.upPrims = prims;
            std::fprintf(stderr, "[autoaa] %dx -> %dx: gpu %.1f ms, frame %.1f ms, prims %.0f\n", cur, up(cur), busy, wall, prims);
            return up(cur);
        }

        void Publish()
        {
            // Publish the finished readbacks in order without blocking on the GPU.
            for (;;)
            {
                Pending *next = nullptr;
                for (auto &p : m_pendingRing)
                    if (p.valid && p.fence && (!next || p.seq < next->seq))
                        next = &p;
                if (!next || !next->fence->wait_timeout(0))
                    return;
                PublishSlot(*next);
            }
        }

        template <typename P> void PublishSlot(P &pend) // P = Pending (declared below)
        {
            if (!pend.valid || pend.seq <= m_publishedSeq)
            {
                pend.valid = false;
                return;
            }
            m_publishedSeq = pend.seq;
            pend.valid = false;
            const auto *px = static_cast<const uint8_t *>(m_device.map_host_buffer(*pend.buffer, MEMORY_ACCESS_READ_BIT));
            if (!px)
                return;
            const size_t bytes = size_t(pend.w) * pend.h * 4u;
            std::vector<uint8_t> m_frame;
            {
                std::lock_guard<std::mutex> lock(m_frameMutex);
                for (auto &s : m_spare)
                    if (s.size() == bytes)
                    {
                        m_frame = std::move(s);
                        s = std::move(m_spare.back());
                        m_spare.pop_back();
                        break;
                    }
                if (m_frame.empty() && m_spare.size() >= 4) // of another size
                    m_spare.clear();
            }
            m_frame.resize(bytes);
            {
                const auto *from = reinterpret_cast<const uint32_t *>(px);
                auto *to = reinterpret_cast<uint32_t *>(m_frame.data());
                for (size_t i = 0; i < bytes / 4u; ++i)
                    to[i] = from[i] | 0xff000000u;
            }
            std::lock_guard<std::mutex> lock(m_frameMutex);
            while (std::count_if(m_ready.begin(), m_ready.end(), [](const Ready &r) { return !r.generated; }) >= 3) // the display is behind (hidden window)
                m_ready.pop_front();
            if ((m_frameSerial & 63u) == 0u) // for the log: is there a picture at all
            {
                uint64_t sum = 0;
                for (size_t i = 0; i + 3 < bytes; i += 64)
                    sum += uint64_t(m_frame[i]) + m_frame[i + 1] + m_frame[i + 2];
                m_lastSum = sum;
            }
            m_ready.emplace_back();
            m_ready.back().px = std::move(m_frame);
            m_ready.back().w = pend.w;
            m_ready.back().h = pend.h;
            m_ready.back().generated = pend.generated;
            ++m_frameSerial;
            m_frameCv.notify_all();
            pend.buffer.reset();
            pend.fence.reset();
        }

        GSRegisters *m_regs = nullptr;
        std::thread m_thread;
        std::mutex m_mutex;
        std::condition_variable m_cv, m_space, m_initCv, m_doneCv;
        std::deque<Command> m_queue;
        size_t m_queuedBytes = 0;
        uint64_t m_lastQueuedTick = ~0ull;
        bool m_initDone = false, m_initOk = false;

        int m_curSuperSampling = 1;
        bool m_curQuad = false; // 2048x1792 from the samples of 16x
        bool m_curHiRes = false; // 1024x896 from the samples of 4x and up
        struct
        {
            std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now(), blocked{};
            double busy = 0.0, hold = 5.0, blockedPrims = 0.0, upPrims = 0.0;
            bool arrival = true; // no step up yet since the last loading screen
            uint64_t prims = 0;
            int frames = 0, calm = 0, slow = 0, since = 0, logged = 0;
        } m_auto;
        double m_busyNow = 0.0; // the graphics chip's work since the last vsync, ms
        struct
        {
            std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now(), back{};
            double busy = 0.0;
            int frames = 0, votes = 0;
            bool on = false;
        } m_half;
        Context m_ctx;
        Device m_device;
        ParallelGS::GSInterface m_iface;
        std::unique_ptr<GsTemporal::Engine> m_temporal; // FSR 2 and 3, made when first wanted
        GsTemporal::Shrinker m_shrinker{m_device};
        int m_times = 0; // 3: the 16 samples make 1536x1344
        std::filesystem::path m_cacheDir;
        size_t m_cacheSize = 0;
        uint32_t m_vsyncs = 0;
        std::atomic<bool> m_saving{false};
        bool m_picturesTried = false;
        bool m_newTextures = false;
        struct Pending
        {
            BufferHandle buffer;
            Fence fence;
            uint32_t w = 0, h = 0;
            uint64_t seq = 0;
            bool valid = false;
            bool generated = false; // goes before the next real one
        };
        static constexpr uint32_t kPendingSlots = 8;
        Pending m_pendingRing[kPendingSlots];
        uint64_t m_pendingSeq = 0;
        uint64_t m_publishedSeq = 0;

        std::mutex m_frameMutex;
        struct Ready
        {
            std::vector<uint8_t> px;
            uint32_t w = 0, h = 0;
            bool generated = false;
        };
        std::deque<Ready> m_ready; // finished, not shown yet
        std::vector<std::vector<uint8_t>> m_spare;
        std::condition_variable m_frameCv;
        uint64_t m_shownSerial = 0;
        uint64_t m_frameSerial = 0;
        uint64_t m_lastSum = 0;
    };

    Bridge *g_bridge = nullptr;
    std::atomic<bool> g_active{false};
}

namespace
{
    thread_local bool t_batching = false;
    thread_local bool t_batchHas = false;
    thread_local Command t_batch;
}

namespace GSPgs
{
    bool Requested()
    {
        static const bool on = []() { const char *v = std::getenv("PS2X_GS_PGS"); return v && v[0] == '1'; }();
        return on;
    }

    bool Start(GSRegisters *regs)
    {
        if (!Requested() || g_bridge)
            return g_active.load();
        g_bridge = new Bridge(); // lives for the process
        const bool ok = g_bridge->Start(regs);
        g_active.store(ok);
        if (!ok)
            std::fprintf(stderr, "[pgs] falling back to the built-in GS renderer\n");
        return ok;
    }

    bool Active()
    {
        return g_active.load(std::memory_order_relaxed);
    }

    void Gif(uint32_t path, const uint8_t *data, uint32_t bytes)
    {
        // The runtime hands GIF traffic over packet by packet; paraLLEl-GS wants each path's raw stream.
        static std::mutex s_normMutex;
        static GifPathNormalizer s_norm[4];
        uint32_t skip;
        {
            std::lock_guard<std::mutex> lock(s_normMutex);
            skip = s_norm[path & 3u].Feed(data, bytes);
        }
        // The VIF1 interpreter no longer synthesises IMAGE tags under paraLLEl-GS, so nothing is ever skipped
        // now: a skip would drop a real quadword and desynchronise the path for good. Logged to catch it.
        if (skip)
        {
            static uint32_t s_logged = 0;
            if (s_logged++ < 20)
                std::fprintf(stderr, "[pgs] GIF normalizer wanted to skip a qword on path %u (kept)\n", path);
            skip = 0;
        }
        if (path == 2u && !t_batching)
        {
            // Path-2 data from a thread other than the VU1/VIF1 worker: who sends it (diagnostic).
            static std::atomic<uint32_t> s_seen{0};
            const uint32_t n = s_seen.fetch_add(1);
            if (n < 6u)
            {
                std::fprintf(stderr, "[gif2-offthread] #%u %u bytes, stack:\n", n, bytes);
#if (defined(__APPLE__) || defined(__linux__)) && !defined(__ANDROID__)
                void *frames[24];
                const int depth = backtrace(frames, 24);
                backtrace_symbols_fd(frames, depth, 2);
#endif
            }
        }
        if (bytes <= skip)
            return;
        data += skip;
        bytes -= skip;
        if (t_batching)
        {
            if (t_batchHas && (t_batch.path != path || t_batch.data.size() + bytes > (512u << 10)))
                FlushThreadBatch();
            if (!t_batchHas)
            {
                t_batch.kind = Command::Kind::Gif;
                t_batch.path = path;
                t_batch.producer = 1u;
                t_batch.data.clear();
                t_batchHas = true;
            }
            t_batch.data.insert(t_batch.data.end(), data, data + bytes);
            return;
        }
        Command c;
        c.kind = Command::Kind::Gif;
        c.path = path;
        c.data.assign(data, data + bytes);
        g_bridge->Push(std::move(c));
    }

    void BeginThreadBatch()
    {
        t_batching = Active();
    }

    void FlushThreadBatch()
    {
        if (!t_batchHas)
            return;
        t_batchHas = false;
        g_bridge->Push(std::move(t_batch));
        t_batch = Command();
    }

    void WriteRegister(uint8_t reg, uint64_t value)
    {
        FlushThreadBatch();
        Command c;
        c.kind = Command::Kind::Reg;
        c.reg = reg;
        c.value = value;
        g_bridge->Push(std::move(c));
    }

    uint32_t ReadFifo(uint8_t *dst, uint32_t bytes)
    {
        FlushThreadBatch();
        return g_bridge->ReadFifo(dst, bytes);
    }

    void SetSpriteHook(bool (*hook)(const GSSpriteHookInfo &, GSSpriteHookResult &))
    {
        if (g_bridge)
            g_bridge->SetSpriteHook(hook);
    }

    void SetSpriteHookWorld(bool world)
    {
        if (g_bridge)
            g_bridge->SetSpriteHookWorld(world);
    }

    // How soft the picture behind a menu is, 0 to 1: the finished frame, or only a picture of a whole screen (title).
    void SetSoftFrame(float amount, float picture)
    {
        if (g_bridge)
            g_bridge->SetSoftFrame(amount, picture);
    }

    // The camera of the frame the game begins to build (game thread).
    void Camera(const float *worldToScreen)
    {
        if (!g_bridge || !g_active.load(std::memory_order_relaxed))
            return;
        FlushThreadBatch();
        Command c;
        c.kind = Command::Kind::Camera;
        const auto *b = reinterpret_cast<const uint8_t *>(worldToScreen);
        c.data.assign(b, b + 64);
        g_bridge->Push(std::move(c));
    }

    uint32_t ReadFifoLate(uint8_t *dst, uint32_t bytes)
    {
        FlushThreadBatch();
        return g_bridge->ReadFifoLate(dst, bytes);
    }

    bool LatestFrame(std::vector<uint8_t> &rgba, uint32_t &width, uint32_t &height, uint64_t &serial)
    {
        return g_bridge && g_bridge->LatestFrame(rgba, width, height, serial);
    }

    bool WaitFrame(int ms) { return g_bridge && g_bridge->WaitFrame(ms); }
    bool TakeBetween(std::vector<uint8_t> &rgba, uint32_t &width, uint32_t &height) { return g_bridge && g_bridge->TakeBetween(rgba, width, height); }
}

#else // !PS2X_WITH_PARALLEL_GS

namespace GSPgs
{
    bool Requested() { return false; }
    bool Start(GSRegisters *) { return false; }
    bool Active() { return false; }
    void Gif(uint32_t, const uint8_t *, uint32_t) {}
    void WriteRegister(uint8_t, uint64_t) {}
    void BeginThreadBatch() {}
    void FlushThreadBatch() {}
    uint32_t ReadFifo(uint8_t *, uint32_t) { return 0; }
    uint32_t ReadFifoLate(uint8_t *, uint32_t) { return 0; }
    void SetSpriteHook(bool (*)(const GSSpriteHookInfo &, GSSpriteHookResult &)) {}
    void SetSpriteHookWorld(bool) {}
    void SetSoftFrame(float, float) {}
    void Camera(const float *) {}
    bool LatestFrame(std::vector<uint8_t> &, uint32_t &, uint32_t &, uint64_t &) { return false; }
    bool WaitFrame(int) { return false; }
    bool TakeBetween(std::vector<uint8_t> &, uint32_t &, uint32_t &) { return false; }
}

#endif
