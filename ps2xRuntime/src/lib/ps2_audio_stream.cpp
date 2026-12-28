#include "ps2_audio_stream.h"

#include "ps2_host_backend.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <vector>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

Spu2FrameRing::Spu2FrameRing(size_t capacityFrames, size_t prebufferFrames, size_t maxLatencyFrames, size_t targetLatencyFrames)
    : m_samples((capacityFrames + 1u) * 2u),
      m_capacity(capacityFrames + 1u),
      m_prebuffer(std::min(prebufferFrames, capacityFrames)),
      m_maxLatency(std::min(maxLatencyFrames, capacityFrames)),
      m_targetLatency(std::min(targetLatencyFrames, capacityFrames))
{
}

size_t Spu2FrameRing::available() const noexcept
{
    const size_t write = m_writeIndex.load(std::memory_order_acquire);
    const size_t read = m_readIndex.load(std::memory_order_acquire);
    return (write + m_capacity - read) % m_capacity;
}

size_t Spu2FrameRing::push(const int16_t *samples, size_t frames)
{
    const size_t write = m_writeIndex.load(std::memory_order_relaxed);
    const size_t read = m_readIndex.load(std::memory_order_acquire);
    const size_t free = m_capacity - 1u - (write + m_capacity - read) % m_capacity;
    const size_t count = std::min(frames, free);
    for (size_t i = 0; i < count;)
    {
        const size_t index = (write + i) % m_capacity;
        const size_t run = std::min(count - i, m_capacity - index);
        std::memcpy(&m_samples[index * 2u], samples + i * 2u, run * 2u * sizeof(int16_t));
        i += run;
    }
    m_writeIndex.store((write + count) % m_capacity, std::memory_order_release);
    return count;
}

size_t Spu2FrameRing::popRaw(int16_t *out, size_t maxFrames)
{
    const size_t read = m_readIndex.load(std::memory_order_relaxed);
    const size_t write = m_writeIndex.load(std::memory_order_acquire);
    const size_t queued = (write + m_capacity - read) % m_capacity;
    const size_t count = std::min(maxFrames, queued);
    for (size_t i = 0; i < count;)
    {
        const size_t index = (read + i) % m_capacity;
        const size_t run = std::min(count - i, m_capacity - index);
        std::memcpy(out + i * 2u, &m_samples[index * 2u], run * 2u * sizeof(int16_t));
        i += run;
    }
    m_readIndex.store((read + count) % m_capacity, std::memory_order_release);
    m_starving = false;
    m_phase = 0.0;
    return count;
}

size_t Spu2FrameRing::pop(int16_t *out, size_t frames)
{
    size_t read = m_readIndex.load(std::memory_order_relaxed);
    const size_t write = m_writeIndex.load(std::memory_order_acquire);
    size_t queued = (write + m_capacity - read) % m_capacity;

    if (m_starving && queued < m_prebuffer)
    {
        std::memset(out, 0, frames * 2u * sizeof(int16_t));
        return 0u;
    }
    m_starving = false;

    if (queued > m_maxLatency)
    {
        m_latencyDroppedFrames.fetch_add(queued - m_maxLatency, std::memory_order_relaxed);
        read = (read + queued - m_maxLatency) % m_capacity;
        queued = m_maxLatency;
    }

    // Playback rate: 1.0 within 10% of the target, otherwise up to 5% faster (queue long) or slower
    // (queue short). The rate only moves with the fill level, so steady producers converge quietly.
    double ratio = 1.0;
    if (m_targetLatency != 0u)
    {
        constexpr double kDeadBand = 0.1;
        constexpr double kMaxDeviation = 0.05;
        const double deviation = (static_cast<double>(queued) - static_cast<double>(m_targetLatency)) /
                                 static_cast<double>(m_targetLatency);
        if (deviation > kDeadBand || deviation < -kDeadBand)
            ratio = 1.0 + std::clamp(deviation, -1.0, 1.0) * kMaxDeviation;
    }

    size_t produced = 0u;
    double phase = (ratio == 1.0) ? 0.0 : m_phase;
    while (produced < frames)
    {
        const size_t base = static_cast<size_t>(phase);
        const double frac = phase - static_cast<double>(base);
        if (base >= queued || (frac > 0.0 && base + 1u >= queued))
            break;
        const size_t index0 = (read + base) % m_capacity;
        const size_t index1 = (read + base + 1u) % m_capacity;
        for (size_t channel = 0; channel < 2u; ++channel)
        {
            const int16_t s0 = m_samples[index0 * 2u + channel];
            const int16_t s1 = (frac > 0.0) ? m_samples[index1 * 2u + channel] : s0;
            out[produced * 2u + channel] = static_cast<int16_t>(std::lrint(s0 + (s1 - s0) * frac));
        }
        ++produced;
        phase += ratio;
    }
    size_t consumed = static_cast<size_t>(phase);
    if (consumed > queued)
        consumed = queued;
    m_phase = (ratio == 1.0) ? 0.0 : phase - static_cast<double>(consumed);
    m_readIndex.store((read + consumed) % m_capacity, std::memory_order_release);

    if (produced < frames)
    {
        std::memset(out + produced * 2u, 0, (frames - produced) * 2u * sizeof(int16_t));
        m_starving = true;
        m_phase = 0.0;
        m_underruns.fetch_add(1u, std::memory_order_relaxed);
    }
    return produced;
}

namespace
{
    constexpr unsigned int kSpu2SampleRate = 48000u;
    // 250 ms of headroom, 40 ms to (re)start, playback rate held around 100 ms of queue, and never more
    // than 200 ms behind the game. A 5% rate swing covers the few percent the IOP's emulated 48 kHz
    // drifts from the device (fast at the title, slow when the EE misses vblanks) without cutting audio.
    constexpr size_t kRingFrames = kSpu2SampleRate / 4u;
    constexpr size_t kPrebufferFrames = kSpu2SampleRate / 25u;
    constexpr size_t kTargetLatencyFrames = kSpu2SampleRate / 10u;
    constexpr size_t kMaxLatencyFrames = kSpu2SampleRate / 5u;

    // raylib audio callbacks carry no user pointer.
    std::atomic<Spu2FrameRing *> g_activeRing{nullptr};

    // Pitch-preserving time stretch (WSOLA). The SPU2 mixes in emulated time, so while the game runs below
    // full speed it produces fewer than 48000 frames per second; played as is, the host buffer runs dry over
    // and over (choppy audio). Stretched to the rate it actually arrives at, it plays continuously, slower
    // but at the right pitch. At full speed the stretcher is bypassed and audio is untouched.
    class Wsola
    {
    public:
        static constexpr size_t kSeq = 2048;    // segment, ~43 ms
        static constexpr size_t kOverlap = 512; // crossfade, ~11 ms
        static constexpr size_t kSeek = 768;    // search window, ~16 ms

        void reset()
        {
            m_in.clear();
            m_mid.assign(kOverlap * 2u, 0.0f);
            m_haveMid = false;
            m_out.clear();
            m_outRead = 0;
            m_frac = 0.0;
        }

        size_t bufferedInput() const { return m_in.size() / 2u; }

        // Fills `frames` stereo frames, pulling input from the ring; returns the frames that were real audio.
        size_t produce(Spu2FrameRing &ring, int16_t *out, size_t frames, double tempo)
        {
            size_t done = 0;
            while (done < frames)
            {
                if (m_outRead < m_out.size() / 2u)
                {
                    const size_t n = std::min(frames - done, m_out.size() / 2u - m_outRead);
                    std::memcpy(out + done * 2u, m_out.data() + m_outRead * 2u, n * 2u * sizeof(int16_t));
                    m_outRead += n;
                    done += n;
                    continue;
                }
                m_out.clear();
                m_outRead = 0;
                refill(ring);
                if (!iterate(tempo))
                    break;
            }
            if (done < frames)
                std::memset(out + done * 2u, 0, (frames - done) * 2u * sizeof(int16_t));
            return done;
        }

    private:
        void refill(Spu2FrameRing &ring)
        {
            const size_t want = kSeq + kSeek + 2048u;
            if (bufferedInput() >= want)
                return;
            int16_t tmp[4096 * 2];
            const size_t got = ring.popRaw(tmp, std::min<size_t>(want - bufferedInput(), 4096u));
            const size_t old = m_in.size();
            m_in.resize(old + got * 2u);
            for (size_t i = 0; i < got * 2u; ++i)
                m_in[old + i] = static_cast<float>(tmp[i]);
        }

        bool iterate(double tempo)
        {
            if (bufferedInput() < kSeq + kSeek)
                return false;
            size_t best = 0;
            if (m_haveMid)
            {
                // Offset where the new segment best continues what was played (normalized cross-correlation, mono).
                float bestScore = -1e30f;
                for (size_t k = 0; k < kSeek; k += 2)
                {
                    float corr = 0.0f, energy = 1e-3f;
                    for (size_t i = 0; i < kOverlap; i += 4)
                    {
                        const float a = m_mid[i * 2u] + m_mid[i * 2u + 1u];
                        const float b = m_in[(k + i) * 2u] + m_in[(k + i) * 2u + 1u];
                        corr += a * b;
                        energy += b * b;
                    }
                    const float score = corr / std::sqrt(energy);
                    if (score > bestScore)
                    {
                        bestScore = score;
                        best = k;
                    }
                }
            }
            const size_t outFrames = kSeq - kOverlap;
            m_out.resize(outFrames * 2u);
            for (size_t i = 0; i < kOverlap; ++i)
            {
                const float w = static_cast<float>(i) / static_cast<float>(kOverlap);
                for (size_t c = 0; c < 2u; ++c)
                {
                    const float nv = m_in[(best + i) * 2u + c];
                    const float v = m_haveMid ? m_mid[i * 2u + c] * (1.0f - w) + nv * w : nv;
                    m_out[i * 2u + c] = toS16(v);
                }
            }
            for (size_t i = kOverlap; i < outFrames; ++i)
                for (size_t c = 0; c < 2u; ++c)
                    m_out[i * 2u + c] = toS16(m_in[(best + i) * 2u + c]);
            std::memcpy(m_mid.data(), m_in.data() + (best + outFrames) * 2u, kOverlap * 2u * sizeof(float));
            m_haveMid = true;
            m_frac += static_cast<double>(outFrames) * tempo;
            const size_t advance = std::min(static_cast<size_t>(m_frac), bufferedInput());
            m_frac -= static_cast<double>(advance);
            m_in.erase(m_in.begin(), m_in.begin() + static_cast<std::ptrdiff_t>(advance * 2u));
            return true;
        }

        static int16_t toS16(float v)
        {
            return static_cast<int16_t>(std::lrint(std::clamp(v, -32768.0f, 32767.0f)));
        }

        std::vector<float> m_in;
        std::vector<float> m_mid = std::vector<float>(kOverlap * 2u, 0.0f);
        bool m_haveMid = false;
        std::vector<int16_t> m_out;
        size_t m_outRead = 0;
        double m_frac = 0.0;
    };

#if !defined(PLATFORM_VITA)
    std::atomic<uint64_t> g_pushedForStretch{0};

    void fillHostAudio(void *buffer, unsigned int frames)
    {
        Spu2FrameRing *ring = g_activeRing.load(std::memory_order_acquire);
        int16_t *out = static_cast<int16_t *>(buffer);
        if (!ring)
        {
            std::memset(buffer, 0, static_cast<size_t>(frames) * 2u * sizeof(int16_t));
            return;
        }
        // Rate the SPU2 produces at, relative to real time, averaged over ~1 s (PS2X_AUDIO_STRETCH=0 disables).
        static const bool stretchOn = []() { const char *v = std::getenv("PS2X_AUDIO_STRETCH"); return !v || v[0] != '0'; }();
        static Wsola wsola;
        static bool stretching = false;
        static double speed = 1.0, fastFor = 0.0;
        static uint64_t lastPushed = g_pushedForStretch.load(std::memory_order_relaxed);
        static auto last = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        const double dt = std::chrono::duration<double>(now - last).count();
        if (dt >= 0.1)
        {
            const uint64_t pushed = g_pushedForStretch.load(std::memory_order_relaxed);
            const double inst = static_cast<double>(pushed - lastPushed) / (dt * static_cast<double>(kSpu2SampleRate));
            lastPushed = pushed;
            last = now;
            const double a = std::min(1.0, dt / 1.0);
            speed += a * (std::min(inst, 1.5) - speed);
            if (!stretching && stretchOn && speed < 0.93 && speed > 0.05)
            {
                stretching = true;
                wsola.reset();
            }
            fastFor = (stretching && speed > 0.98) ? fastFor + dt : 0.0;
            if (stretching && (fastFor >= 1.5 || speed <= 0.05))
                stretching = false; // back to full speed (or no audio at all): plain playback
        }
        if (!stretching)
        {
            ring->pop(out, frames);
            return;
        }
        // Tempo follows the production rate, nudged to keep ~100 ms queued.
        const double queued = static_cast<double>(ring->available() + wsola.bufferedInput());
        const double target = static_cast<double>(kTargetLatencyFrames);
        const double correction = std::clamp(1.0 + 0.4 * (queued - target) / target, 0.8, 1.25);
        const double tempo = std::clamp(speed * correction, 0.25, 1.05);
        wsola.produce(*ring, out, frames, tempo);
    }
#endif
}

namespace
{
    std::atomic<uint64_t> g_pushedFrames{0};
}

extern std::atomic<bool> g_ps2xHurrying; // Kernel/EeScheduler.cpp
std::atomic<int> g_ps2xLoadingPeak{0}; // tests: loudest sample since LoadingHook asked

uint64_t spu2AudioPushedFrames()
{
    return g_pushedFrames.load(std::memory_order_relaxed);
}

uint64_t spu2AudioUnderruns()
{
    const Spu2FrameRing *ring = g_activeRing.load(std::memory_order_acquire);
    return ring ? ring->underruns() : 0u;
}

uint64_t spu2AudioLatencyDroppedFrames()
{
    const Spu2FrameRing *ring = g_activeRing.load(std::memory_order_acquire);
    return ring ? ring->latencyDroppedFrames() : 0u;
}

struct Spu2AudioOutput::Impl
{
    Spu2FrameRing ring{kRingFrames, kPrebufferFrames, kMaxLatencyFrames, kTargetLatencyFrames};
    bool started = false;
    bool unavailable = false;
#if !defined(PLATFORM_VITA)
    AudioStream stream{};
#endif

    void start()
    {
#if defined(PLATFORM_VITA)
        unavailable = true;
#else
        // The device is opened with the window; until then audio is dropped, like on a muted TV.
        if (!IsAudioDeviceReady())
            return;
        stream = LoadAudioStream(kSpu2SampleRate, 16u, 2u);
        if (!IsAudioStreamValid(stream))
        {
            unavailable = true;
            return;
        }
        g_activeRing.store(&ring, std::memory_order_release);
        SetAudioStreamCallback(stream, &fillHostAudio);
        PlayAudioStream(stream);
        started = true;
#endif
    }

    ~Impl()
    {
#if !defined(PLATFORM_VITA)
        if (started)
        {
            StopAudioStream(stream);
            g_activeRing.store(nullptr, std::memory_order_release);
            UnloadAudioStream(stream);
        }
#endif
    }
};

Spu2AudioOutput::Spu2AudioOutput() : m_impl(std::make_unique<Impl>())
{
}

Spu2AudioOutput::~Spu2AudioOutput() = default;

namespace
{
    // PS2X_AUDIO_CAPTURE=<file.wav> records the SPU2 mix as the runtime produces it, independent
    // of the host device, so audio regressions can be compared offline.
    class Spu2WavCapture
    {
    public:
        Spu2WavCapture()
        {
            const char *path = std::getenv("PS2X_AUDIO_CAPTURE");
            if (!path || !*path)
                return;
            m_file = std::fopen(path, "wb");
            if (!m_file)
            {
                std::fprintf(stderr, "[audio] PS2X_AUDIO_CAPTURE: cannot open '%s' for writing\n", path);
                return;
            }
            writeHeader();
        }

        ~Spu2WavCapture()
        {
            if (m_file)
                std::fclose(m_file);
        }

        void append(const int16_t *samples, size_t frames)
        {
            if (!m_file || frames == 0u)
                return;
            std::fwrite(samples, sizeof(int16_t) * 2u, frames, m_file);
            m_dataBytes += static_cast<uint32_t>(frames * sizeof(int16_t) * 2u);
            // Keep the header valid so a killed process still leaves a playable file.
            writeHeader();
            std::fseek(m_file, 0, SEEK_END);
        }

    private:
        static void put32(uint8_t *p, uint32_t v)
        {
            p[0] = static_cast<uint8_t>(v);
            p[1] = static_cast<uint8_t>(v >> 8u);
            p[2] = static_cast<uint8_t>(v >> 16u);
            p[3] = static_cast<uint8_t>(v >> 24u);
        }

        void writeHeader()
        {
            uint8_t h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ',
                             16, 0, 0, 0, 1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 16, 0,
                             'd', 'a', 't', 'a', 0, 0, 0, 0};
            put32(h + 4, 36u + m_dataBytes);
            put32(h + 24, kSpu2SampleRate);
            put32(h + 28, kSpu2SampleRate * 4u);
            put32(h + 40, m_dataBytes);
            std::fseek(m_file, 0, SEEK_SET);
            std::fwrite(h, 1, sizeof(h), m_file);
        }

        std::FILE *m_file = nullptr;
        uint32_t m_dataBytes = 0u;
    };
}

void Spu2AudioOutput::submit(const int16_t *samples, size_t frames)
{
    static Spu2WavCapture capture;
    capture.append(samples, frames);
    for (size_t i = 0; i < frames * 2u; ++i)
        if (const int a = std::abs(int(samples[i])); a > g_ps2xLoadingPeak.load(std::memory_order_relaxed))
            g_ps2xLoadingPeak.store(a, std::memory_order_relaxed);
    if (!m_impl->started && !m_impl->unavailable)
        m_impl->start();
    if (m_impl->started)
    {
        // A loading screen that runs faster than real time (LoadingHook) makes several times the sound: it fades out, silence
        // keeps the queue at its length, and the sound fades in again afterwards.
        static float gain = 1.0f;
        static std::vector<int16_t> faded;
        const bool hurry = g_ps2xHurrying.load(std::memory_order_relaxed);
        if (hurry || gain < 1.0f)
        {
            if (hurry && gain == 0.0f && m_impl->ring.available() >= kTargetLatencyFrames)
                return;
            faded.resize(frames * 2u);
            const float step = hurry ? -1.0f / 1024.0f : 1.0f / 2048.0f;
            for (size_t i = 0; i < frames; ++i)
            {
                gain = std::clamp(gain + step, 0.0f, 1.0f);
                faded[i * 2u] = static_cast<int16_t>(samples[i * 2u] * gain);
                faded[i * 2u + 1u] = static_cast<int16_t>(samples[i * 2u + 1u] * gain);
            }
            samples = faded.data();
        }
        g_pushedFrames.fetch_add(frames, std::memory_order_relaxed);
#if !defined(PLATFORM_VITA)
        g_pushedForStretch.fetch_add(frames, std::memory_order_relaxed);
#endif
        m_impl->ring.push(samples, frames);
    }
}
