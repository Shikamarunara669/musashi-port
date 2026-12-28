#include <vector>
#include <map>
#include <chrono>
#include "runtime/ps2_vu1.h"
#include "runtime/gs/ps2_gif_arbiter.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/ps2_memory.h"
#include "ps2_vu1_detail.h"

#include <algorithm>
#include <cfenv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <ps2_log.h>

// The VU does not fuse multiply-add: keep the host compiler from contracting a*b+c into FMA.
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

#include <atomic>
std::atomic<int> g_ps2xVuDiagFrames{0};
std::atomic<bool> g_ps2xBadVertex{false};

// Per-pipeline earliest completion cycle, so commitReadyPipelines() scans a pipeline only when something in it is due,
// and finds the new minimum in the same pass. Index: 0 flags, 1 fdiv, 2 efu, 3 stores, 4 vf, 5 vi, 6 acc.
// Kept per interpreter instance outside the class so ps2_vu1.h (and the runner) stay untouched.
// PS2X_PERF_LOG: VU interpreter throughput every ~5 s (calls, instruction pairs, total cycles, cycles spent waiting
// for operands before issuing a pair).
struct VuRunStats
{
    uint64_t calls = 0, pairs = 0, cycles = 0, stallCycles = 0, ended = 0;
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
};
static VuRunStats g_vuStats;

// PS2X_VU_CENSUS=<dir>: identify the microprograms the game runs. Each distinct VU1 code image (hashed when the code
// generation changes, i.e. after an MPG upload) is written once to <dir>/vu1_<hash>.bin; calls and pairs are counted
// per (hash, start pc) and the top entries are printed every ~10 s.
struct VuCensusKey
{
    uint64_t hash;
    uint32_t pc;
    bool operator<(const VuCensusKey &o) const { return hash != o.hash ? hash < o.hash : pc < o.pc; }
};
struct VuCensusVal
{
    uint64_t calls = 0, pairs = 0;
};
static std::map<VuCensusKey, VuCensusVal> g_vuCensus;
static uint64_t g_vuCensusGen = ~0ull, g_vuCensusHash = 0;
static std::chrono::steady_clock::time_point g_vuCensusLast = std::chrono::steady_clock::now();


static uint64_t *vuPipeNext(const void *self)
{
    struct Slot
    {
        const void *owner;
        uint64_t next[7];
    };
    static Slot slots[8] = {};
    for (Slot &slot : slots)
        if (slot.owner == self)
            return slot.next;
    for (Slot &slot : slots)
        if (slot.owner == nullptr)
        {
            slot.owner = self;
            return slot.next;
        }
    static uint64_t fallback[7] = {};
    for (uint64_t &v : fallback)
        v = 0;
    return fallback;
}


namespace
{
    constexpr uint8_t laneForComponent(uint32_t component)
    {
        return static_cast<uint8_t>(1u << (3u - component));
    }
}

void VU1Interpreter::addVfRead(InstructionUsage &usage, uint8_t reg, uint8_t lanes)
{
    if (lanes == 0u)
        return;
    for (uint32_t index = 0; index < usage.vfReadCount; ++index)
    {
        if (usage.vfRead[index].reg == reg)
        {
            usage.vfRead[index].lanes |= lanes;
            return;
        }
    }
    if (usage.vfReadCount < usage.vfRead.size())
        usage.vfRead[usage.vfReadCount++] = {reg, lanes};
}

void VU1Interpreter::addVfWrite(InstructionUsage &usage, uint8_t reg, uint8_t lanes)
{
    if (reg == 0u || lanes == 0u)
        return;
    if (usage.vfWrite.reg == 0u)
        usage.vfWrite = {reg, lanes};
    else if (usage.vfWrite.reg == reg)
        usage.vfWrite.lanes |= lanes;
}

uint8_t VU1Interpreter::vfReadLanes(const InstructionUsage &usage, uint8_t reg)
{
    for (uint32_t index = 0; index < usage.vfReadCount; ++index)
    {
        if (usage.vfRead[index].reg == reg)
            return usage.vfRead[index].lanes;
    }
    return 0u;
}

VU1Interpreter::VU1Interpreter(Unit unit)
    : m_unit(unit)
{
    reset();
}

void VU1Interpreter::resetScheduler()
{
    m_flagPipeline = {};
    for (uint32_t k = 0; k < 7u; ++k)
        vuPipeNext(this)[k] = 0;
    m_fdiv = {};
    m_efu = {};
    m_storePipeline = {};
    m_vfWritePipeline = {};
    m_viWritePipeline = {};
    m_accWritePipeline = {};
    m_xgkick = {};
    m_vfReady = {};
    m_viReady = {};
    m_accReady = {};
    m_vfLatestWrite = {};
    m_viLatestWrite = {};
    m_accLatestWrite = {};
    m_nextWriteSequence = 0;
    m_efuResourceReady = 0;
    m_workingClip = m_state.clip;
    m_viBranchBackupValue = 0;
    m_viBranchBackupReg = 0;
    m_viBranchBackupValid = false;
    m_stopRequested = false;
    m_pendingHaltD = false;
    m_pendingHaltT = false;
}

void VU1Interpreter::reset()
{
    resetState();
    resetScheduler();
}

void VU1Interpreter::resetState()
{
    std::memset(&m_state, 0, sizeof(m_state));
    m_state.vf[0][3] = 1.0f;
    m_state.q = 1.0f;
    m_state.r = 0x3F800000u;
    m_cycle = 0;
}

float VU1Interpreter::broadcast(const float *vf, uint8_t bc)
{
    return normalizeOperand(vf[bc & 3u]);
}

float VU1Interpreter::normalizeOperand(float value) const
{
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const uint32_t exponent = (bits >> 23) & 0xFFu;
    if (exponent == 0u)
    {
        bits &= 0x80000000u;
    }
    else if (exponent == 0xFFu)
    {
        bits = (bits & 0x80000000u) | 0x7F7FFFFFu;
    }
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

float VU1Interpreter::normalizeResult(float value, uint32_t &laneFlags) const
{
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const uint32_t sign = bits & 0x80000000u;
    const uint32_t magnitude = bits & 0x7FFFFFFFu;
    const uint32_t exponent = (bits >> 23) & 0xFFu;

    laneFlags = sign != 0u ? 0x2u : 0u;
    if (magnitude == 0u)
    {
        laneFlags |= 0x1u;
    }
    else if (exponent == 0u)
    {
        laneFlags |= 0x5u;
        bits = sign;
    }
    else if (exponent == 0xFFu)
    {
        laneFlags |= 0x8u;
        bits = sign | 0x7F7FFFFFu;
    }

    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

uint32_t VU1Interpreter::microAddressMask() const
{
    return m_unit == Unit::VU1 ? 0x3FFFu : 0x0FFFu;
}

int32_t VU1Interpreter::readBranchVi(uint8_t reg) const
{
    if (reg == 0u)
        return 0;
    if (m_viBranchBackupValid &&
        m_viBranchBackupReg == reg)
    {
        return m_viBranchBackupValue;
    }
    return m_state.vi[reg];
}

void VU1Interpreter::recordViWriteForBranch(uint8_t reg, int32_t oldValue)
{
    if (reg == 0u)
        return;
    m_viBranchBackupValue = oldValue;
    m_viBranchBackupReg = reg;
    m_viBranchBackupValid = true;
}

void VU1Interpreter::applyDest(float *dst, const float *result, uint8_t dest)
{
    if (dest & 0x8u)
        dst[0] = result[0];
    if (dest & 0x4u)
        dst[1] = result[1];
    if (dest & 0x2u)
        dst[2] = result[2];
    if (dest & 0x1u)
        dst[3] = result[3];
}

void VU1Interpreter::applyDestAcc(const float *result, uint8_t dest)
{
    applyDest(m_state.acc, result, dest);
}

void VU1Interpreter::normalizeFmacResult(float *result, uint8_t dest,
                                         uint8_t laneFlags[4])
{
    for (uint32_t component = 0; component < 4u; ++component)
    {
        laneFlags[component] = 0u;
        if ((dest & laneForComponent(component)) == 0u)
            continue;

        // Fast path: a finite float result with FLT_MIN <= |r| < FLT_MAX has the same sign as the exact result and
        // is left unchanged by normalizeFmacExactResult (which then only reports the sign), so skip the exact
        // double-precision recomputation. Zero, denormal, infinite and +-FLT_MAX results still take the exact path.
        {
            const float r = result[component];
            const float mag = std::fabs(r);
            if (mag >= std::numeric_limits<float>::min() && mag < std::numeric_limits<float>::max())
            {
                laneFlags[component] = std::signbit(r) ? 0x2u : 0u;
                continue;
            }
        }
        long double exactResult = 0.0L;
        if (calculateFmacExactResult(component, exactResult))
        {
            laneFlags[component] = normalizeFmacExactResult(result[component], exactResult);
            continue;
        }

        uint32_t flags = 0u;
        result[component] = normalizeResult(result[component], flags);
        laneFlags[component] = static_cast<uint8_t>(flags);
    }
}

bool VU1Interpreter::calculateFmacExactResult(uint32_t component,
                                               long double &result) const
{
    const uint32_t upper = m_currentUpperInstruction;
    const uint8_t op = static_cast<uint8_t>(upper & 0x3Fu);
    const uint8_t special = op >= 0x3Cu
                                ? static_cast<uint8_t>((upper & 3u) | ((upper >> 4) & 0x7Cu))
                                : 0xFFu;
    const uint8_t fs = FS(upper);
    const uint8_t ft = FT(upper);

    const auto operand = [this](float value)
    {
        return static_cast<long double>(normalizeOperand(value));
    };
    const auto vs = [&](uint32_t lane)
    {
        return operand(m_state.vf[fs][lane]);
    };
    const auto vt = [&](uint32_t lane)
    {
        return operand(m_state.vf[ft][lane]);
    };
    const auto acc = [&](uint32_t lane)
    {
        return operand(m_state.acc[lane]);
    };

    const long double q = operand(m_state.q);
    const long double i = operand(m_state.i);

    if (op < 0x3Cu)
    {
        if (op <= 0x03u)
            result = vs(component) + vt(op & 3u);
        else if (op <= 0x07u)
            result = vs(component) - vt(op & 3u);
        else if (op <= 0x0Bu)
            result = acc(component) + vs(component) * vt(op & 3u);
        else if (op <= 0x0Fu)
            result = acc(component) - vs(component) * vt(op & 3u);
        else if (op >= 0x18u && op <= 0x1Bu)
            result = vs(component) * vt(op & 3u);
        else
        {
            switch (op)
            {
            case 0x1Cu:
                result = vs(component) * q;
                break;
            case 0x1Eu:
                result = vs(component) * i;
                break;
            case 0x20u:
                result = vs(component) + q;
                break;
            case 0x21u:
                result = acc(component) + vs(component) * q;
                break;
            case 0x22u:
                result = vs(component) + i;
                break;
            case 0x23u:
                result = acc(component) + vs(component) * i;
                break;
            case 0x24u:
                result = vs(component) - q;
                break;
            case 0x25u:
                result = acc(component) - vs(component) * q;
                break;
            case 0x26u:
                result = vs(component) - i;
                break;
            case 0x27u:
                result = acc(component) - vs(component) * i;
                break;
            case 0x28u:
                result = vs(component) + vt(component);
                break;
            case 0x29u:
                result = acc(component) + vs(component) * vt(component);
                break;
            case 0x2Au:
                result = vs(component) * vt(component);
                break;
            case 0x2Cu:
                result = vs(component) - vt(component);
                break;
            case 0x2Du:
                result = acc(component) - vs(component) * vt(component);
                break;
            case 0x2Eu:
            {
                static constexpr uint8_t left[4] = {1u, 2u, 0u, 3u};
                static constexpr uint8_t right[4] = {2u, 0u, 1u, 3u};
                result = component == 3u
                             ? 0.0L
                             : acc(component) - vs(left[component]) * vt(right[component]);
                break;
            }
            default:
                return false;
            }
        }
        return true;
    }

    if (special <= 0x03u)
        result = vs(component) + vt(special & 3u);
    else if (special <= 0x07u)
        result = vs(component) - vt(special & 3u);
    else if (special <= 0x0Bu)
        result = acc(component) + vs(component) * vt(special & 3u);
    else if (special <= 0x0Fu)
        result = acc(component) - vs(component) * vt(special & 3u);
    else if (special >= 0x18u && special <= 0x1Bu)
        result = vs(component) * vt(special & 3u);
    else
    {
        switch (special)
        {
        case 0x1Cu:
            result = vs(component) * q;
            break;
        case 0x1Eu:
            result = vs(component) * i;
            break;
        case 0x20u:
            result = vs(component) + q;
            break;
        case 0x21u:
            result = acc(component) + vs(component) * q;
            break;
        case 0x22u:
            result = vs(component) + i;
            break;
        case 0x23u:
            result = acc(component) + vs(component) * i;
            break;
        case 0x24u:
            result = vs(component) - q;
            break;
        case 0x25u:
            result = acc(component) - vs(component) * q;
            break;
        case 0x26u:
            result = vs(component) - i;
            break;
        case 0x27u:
            result = acc(component) - vs(component) * i;
            break;
        case 0x28u:
            result = vs(component) + vt(component);
            break;
        case 0x29u:
            result = acc(component) + vs(component) * vt(component);
            break;
        case 0x2Au:
            result = vs(component) * vt(component);
            break;
        case 0x2Cu:
            result = vs(component) - vt(component);
            break;
        case 0x2Du:
            result = acc(component) - vs(component) * vt(component);
            break;
        case 0x2Eu:
        {
            static constexpr uint8_t left[4] = {1u, 2u, 0u, 3u};
            static constexpr uint8_t right[4] = {2u, 0u, 1u, 3u};
            result = component == 3u
                         ? 0.0L
                         : vs(left[component]) * vt(right[component]);
            break;
        }
        default:
            return false;
        }
    }
    return true;
}

uint8_t VU1Interpreter::normalizeFmacExactResult(float &value,
                                                  long double exactResult) const
{
    const bool negative = std::signbit(exactResult);
    const long double magnitude = std::fabs(exactResult);
    const long double maximum = static_cast<long double>(std::numeric_limits<float>::max());
    const long double minimum = static_cast<long double>(std::numeric_limits<float>::min());
    uint8_t flags = negative ? 0x2u : 0u;

    uint32_t bits = negative ? 0x80000000u : 0u;
    if (magnitude == 0.0L)
    {
        flags |= 0x1u;
        std::memcpy(&value, &bits, sizeof(value));
    }
    else if (magnitude > maximum)
    {
        flags |= 0x8u;
        bits |= 0x7F7FFFFFu;
        std::memcpy(&value, &bits, sizeof(value));
    }
    else if (magnitude < minimum)
    {
        flags |= 0x5u;
        std::memcpy(&value, &bits, sizeof(value));
    }

    return flags;
}

uint32_t VU1Interpreter::calculateFmacProductSticky(uint8_t dest) const
{
    uint32_t extraSticky = 0u;
    const uint32_t upper = m_currentUpperInstruction;
    const uint8_t op = static_cast<uint8_t>(upper & 0x3Fu);
    const uint8_t special = op >= 0x3Cu ? static_cast<uint8_t>((upper & 3u) | ((upper >> 4) & 0x7Cu)) : 0xFFu;
    const bool productSum =
        (op >= 0x08u && op <= 0x0Fu) ||
        op == 0x21u || op == 0x23u || op == 0x25u || op == 0x27u ||
        op == 0x29u || op == 0x2Du || op == 0x2Eu ||
        (special >= 0x08u && special <= 0x0Fu) ||
        special == 0x21u || special == 0x23u || special == 0x25u ||
        special == 0x27u || special == 0x29u || special == 0x2Du;
    if (!productSum)
        return 0u;

    const uint8_t fs = FS(upper);
    const uint8_t ft = FT(upper);
    for (uint32_t component = 0; component < 4u; ++component)
    {
        if ((dest & laneForComponent(component)) == 0u)
            continue;
        static constexpr uint8_t crossLeft[4] = {1u, 2u, 0u, 3u};
        static constexpr uint8_t crossRight[4] = {2u, 0u, 1u, 3u};
        const uint8_t leftComponent = op == 0x2Eu ? crossLeft[component] : static_cast<uint8_t>(component);
        const float left = normalizeOperand(m_state.vf[fs][leftComponent]);
        float right = 0.0f;
        if ((op >= 0x08u && op <= 0x0Fu) || (special >= 0x08u && special <= 0x0Fu))
        {
            right = normalizeOperand(m_state.vf[ft][(op >= 0x08u && op <= 0x0Fu ? op : special) & 3u]);
        }
        else if (op == 0x21u || op == 0x25u || special == 0x21u || special == 0x25u)
        {
            right = normalizeOperand(m_state.q);
        }
        else if (op == 0x23u || op == 0x27u || special == 0x23u || special == 0x27u)
        {
            right = normalizeOperand(m_state.i);
        }
        else if (op == 0x2Eu)
        {
            right = normalizeOperand(m_state.vf[ft][crossRight[component]]);
        }
        else
        {
            right = normalizeOperand(m_state.vf[ft][component]);
        }

        float product = left * right;
        const long double exactProduct = static_cast<long double>(left) * static_cast<long double>(right);
        const uint8_t productFlags = normalizeFmacExactResult(product, exactProduct);
        // Product-sum instructions report Z/S/U/O from the add/subtract result
        // as current flags, while every product condition accumulates into the
        // corresponding sticky flag.
        extraSticky |= productFlags & 0xFu;
    }
    return extraSticky;
}

void VU1Interpreter::updateFmacFlags(const uint8_t laneFlags[4], uint8_t dest,
                                     uint32_t extraSticky)
{
    if (dest == 0u)
        return;

    uint32_t mac = 0u;
    uint32_t status = 0u;
    for (uint32_t component = 0; component < 4u; ++component)
    {
        const uint8_t lane = laneForComponent(component);
        if ((dest & lane) == 0u)
            continue;

        const uint32_t flags = laneFlags[component];
        if ((flags & 0x1u) != 0u)
            mac |= lane;
        if ((flags & 0x2u) != 0u)
            mac |= static_cast<uint32_t>(lane) << 4;
        if ((flags & 0x4u) != 0u)
            mac |= static_cast<uint32_t>(lane) << 8;
        if ((flags & 0x8u) != 0u)
            mac |= static_cast<uint32_t>(lane) << 12;
        status |= flags;
    }

    FlagPipelineEntry *entry = nullptr;
    for (FlagPipelineEntry &candidate : m_flagPipeline)
    {
        if (!candidate.valid)
        {
            entry = &candidate;
            break;
        }
    }
    if (!entry)
    {
        reportReservedInstruction(true, 0xFFFFFFFFu);
        return;
    }

    *entry = {};
    entry->valid = true;
    entry->issueCycle = m_cycle;
    entry->readyCycle = m_cycle + kFmacLatency; vuPipeNext(this)[0] = std::min<uint64_t>(vuPipeNext(this)[0], entry->readyCycle);
    entry->mac = mac;
    entry->status = status;
    entry->extraSticky = extraSticky;
    entry->writesMac = true;
    entry->writesStatus = true;
}

void VU1Interpreter::applyFmacDest(float *dst, float *result, uint8_t dest)
{
    uint8_t laneFlags[4]{};
    normalizeFmacResult(result, dest, laneFlags);
    updateFmacFlags(laneFlags, dest, calculateFmacProductSticky(dest));
    applyDest(dst, result, dest);
}

void VU1Interpreter::applyFmacDestAcc(float *result, uint8_t dest)
{
    uint8_t laneFlags[4]{};
    normalizeFmacResult(result, dest, laneFlags);
    updateFmacFlags(laneFlags, dest, calculateFmacProductSticky(dest));
    applyDestAcc(result, dest);
}

void VU1Interpreter::queueFsset(uint16_t immediate)
{
    for (FlagPipelineEntry &entry : m_flagPipeline)
    {
        if (entry.valid && entry.issueCycle == m_cycle)
            entry.writesStatus = false;
    }

    for (FlagPipelineEntry &entry : m_flagPipeline)
    {
        if (!entry.valid)
        {
            entry = {};
            entry.valid = true;
            entry.issueCycle = m_cycle;
            entry.readyCycle = m_cycle + kFmacLatency; vuPipeNext(this)[0] = std::min<uint64_t>(vuPipeNext(this)[0], entry.readyCycle);
            entry.status = static_cast<uint32_t>(immediate) & 0xFC0u;
            entry.writesSticky = true;
            return;
        }
    }
    reportReservedInstruction(false, 0xFFFFFFFEu);
}

void VU1Interpreter::queueClip(uint32_t clip)
{
    m_workingClip = ((m_workingClip << 6) | (clip & 0x3Fu)) & 0xFFFFFFu;
    for (FlagPipelineEntry &entry : m_flagPipeline)
    {
        if (!entry.valid)
        {
            entry = {};
            entry.valid = true;
            entry.issueCycle = m_cycle;
            entry.readyCycle = m_cycle + kFmacLatency; vuPipeNext(this)[0] = std::min<uint64_t>(vuPipeNext(this)[0], entry.readyCycle);
            entry.clip = m_workingClip;
            entry.writesClip = true;
            return;
        }
    }
    reportReservedInstruction(true, 0xFFFFFFFDu);
}

void VU1Interpreter::queueFcset(uint32_t clip)
{
    m_workingClip = clip & 0xFFFFFFu;
    for (FlagPipelineEntry &entry : m_flagPipeline)
    {
        if (entry.valid && entry.issueCycle == m_cycle)
            entry.writesClip = false;
    }
    for (FlagPipelineEntry &entry : m_flagPipeline)
    {
        if (!entry.valid)
        {
            entry = {};
            entry.valid = true;
            entry.issueCycle = m_cycle;
            entry.readyCycle = m_cycle + kFmacLatency; vuPipeNext(this)[0] = std::min<uint64_t>(vuPipeNext(this)[0], entry.readyCycle);
            entry.clip = m_workingClip;
            entry.writesClip = true;
            return;
        }
    }
    reportReservedInstruction(false, 0xFFFFFFFAu);
}

void VU1Interpreter::queueQ(float value, uint32_t latency, uint32_t statusDi)
{
    uint32_t ignoredFlags = 0u;
    value = normalizeResult(value, ignoredFlags);
    m_fdiv.valid = true;
    m_fdiv.readyCycle = m_cycle + latency; vuPipeNext(this)[1] = std::min<uint64_t>(vuPipeNext(this)[1], m_fdiv.readyCycle);
    m_fdiv.value = value;
    m_fdiv.statusDi = statusDi & 0x30u;
}

void VU1Interpreter::queueP(float value, uint32_t latency)
{
    uint32_t ignoredFlags = 0u;
    value = normalizeResult(value, ignoredFlags);
    for (ScalarPipelineEntry &entry : m_efu)
    {
        if (!entry.valid)
        {
            entry.valid = true;
            entry.readyCycle = m_cycle + latency; vuPipeNext(this)[2] = std::min<uint64_t>(vuPipeNext(this)[2], entry.readyCycle);
            entry.value = value;
            // EFU throughput is one cycle shorter than result visibility.
            m_efuResourceReady = m_cycle + (latency > 0u ? latency - 1u : 0u);
            return;
        }
    }
    reportReservedInstruction(false, 0xFFFFFFF9u);
}

void VU1Interpreter::queueStore(uint32_t address, const uint32_t words[4], uint8_t laneMask)
{
    for (PendingStore &store : m_storePipeline)
    {
        if (!store.valid)
        {
            store.valid = true;
            store.readyCycle = m_cycle + 1u; vuPipeNext(this)[3] = std::min<uint64_t>(vuPipeNext(this)[3], store.readyCycle);
            store.address = address;
            store.laneMask = laneMask;
            std::copy(words, words + 4, store.words.begin());
            return;
        }
    }
    reportReservedInstruction(false, 0xFFFFFFFCu);
}

void VU1Interpreter::queueVfWrite(uint8_t reg, uint8_t laneMask,
                                  const float value[4], uint32_t latency)
{
    if (reg == 0u || laneMask == 0u)
        return;
    for (PendingVfWrite &write : m_vfWritePipeline)
    {
        if (!write.valid)
        {
            write = {};
            write.valid = true;
            write.readyCycle = m_cycle + latency; vuPipeNext(this)[4] = std::min<uint64_t>(vuPipeNext(this)[4], write.readyCycle);
            write.sequence = ++m_nextWriteSequence;
            write.reg = reg;
            write.laneMask = laneMask;
            std::copy(value, value + 4, write.value.begin());
            for (uint32_t component = 0; component < 4u; ++component)
            {
                if ((laneMask & laneForComponent(component)) != 0u)
                    m_vfLatestWrite[reg][component] = write.sequence;
            }
            return;
        }
    }
    reportReservedInstruction(false, 0xFFFFFFF7u);
}

void VU1Interpreter::queueViWrite(uint8_t reg, int32_t value, uint32_t latency)
{
    if (reg == 0u)
        return;
    for (PendingViWrite &write : m_viWritePipeline)
    {
        if (!write.valid)
        {
            write = {};
            write.valid = true;
            write.readyCycle = m_cycle + latency; vuPipeNext(this)[5] = std::min<uint64_t>(vuPipeNext(this)[5], write.readyCycle);
            write.sequence = ++m_nextWriteSequence;
            write.reg = reg;
            write.value = value;
            m_viLatestWrite[reg] = write.sequence;
            return;
        }
    }
    reportReservedInstruction(false, 0xFFFFFFF6u);
}

void VU1Interpreter::queueAccWrite(uint8_t laneMask, const float value[4], uint32_t latency)
{
    if (laneMask == 0u)
        return;
    for (PendingAccWrite &write : m_accWritePipeline)
    {
        if (!write.valid)
        {
            write = {};
            write.valid = true;
            write.readyCycle = m_cycle + latency; vuPipeNext(this)[6] = std::min<uint64_t>(vuPipeNext(this)[6], write.readyCycle);
            write.sequence = ++m_nextWriteSequence;
            write.laneMask = laneMask;
            std::copy(value, value + 4, write.value.begin());
            for (uint32_t component = 0; component < 4u; ++component)
            {
                if ((laneMask & laneForComponent(component)) != 0u)
                    m_accLatestWrite[component] = write.sequence;
            }
            return;
        }
    }
    reportReservedInstruction(true, 0xFFFFFFF5u);
}

void VU1Interpreter::commitReadyPipelines()
{
    uint64_t *const pipeNext = vuPipeNext(this);
    if (m_cycle >= pipeNext[0])
    {
    uint64_t mn = UINT64_MAX;
    for (FlagPipelineEntry &entry : m_flagPipeline)
    {
        if (!entry.valid)
            continue;
        if (entry.readyCycle > m_cycle)
        {
            mn = std::min<uint64_t>(mn, entry.readyCycle);
            continue;
        }

        if (entry.writesMac)
            m_state.mac = entry.mac;
        if (entry.writesStatus)
        {
            const uint32_t current = entry.status & 0xFu;
            m_state.status = (m_state.status & 0xFF0u) | current | ((current | entry.extraSticky) << 6);
        }
        if (entry.writesSticky)
        {
            m_state.status = (m_state.status & 0x03Fu) | (entry.status & 0xFC0u);
        }
        if (entry.writesClip)
            m_state.clip = entry.clip;
        entry = {};
    }

    pipeNext[0] = mn;
    }
    if (m_cycle >= pipeNext[1])
    {
    uint64_t mn = UINT64_MAX;
    if (m_fdiv.valid && m_fdiv.readyCycle <= m_cycle)
    {
        m_state.q = m_fdiv.value;
        const uint32_t currentDi = m_fdiv.statusDi & 0x30u;
        m_state.status = (m_state.status & 0xFCFu) | currentDi | (currentDi << 6);
        m_fdiv = {};
    }
    if (m_fdiv.valid)
        mn = std::min<uint64_t>(mn, m_fdiv.readyCycle);

    pipeNext[1] = mn;
    }
    if (m_cycle >= pipeNext[2])
    {
    uint64_t mn = UINT64_MAX;
    for (ScalarPipelineEntry &entry : m_efu)
    {
        if (entry.valid && entry.readyCycle <= m_cycle)
        {
            m_state.p = entry.value;
            entry = {};
        }
        else if (entry.valid)
            mn = std::min<uint64_t>(mn, entry.readyCycle);
    }

    pipeNext[2] = mn;
    }
    if (m_cycle >= pipeNext[3])
    {
    uint64_t mn = UINT64_MAX;
    for (PendingStore &store : m_storePipeline)
    {
        if (!store.valid)
            continue;
        if (store.readyCycle > m_cycle)
        {
            mn = std::min<uint64_t>(mn, store.readyCycle);
            continue;
        }
        if (m_activeVuData && store.address + 16u <= m_activeVuDataSize)
        {
            uint32_t oldWords[4]{};
            std::memcpy(oldWords, m_activeVuData + store.address, sizeof(oldWords));
            for (uint32_t component = 0; component < 4u; ++component)
            {
                if ((store.laneMask & laneForComponent(component)) != 0u)
                    oldWords[component] = store.words[component];
            }
            std::memcpy(m_activeVuData + store.address, oldWords, sizeof(oldWords));
        }
        store = {};
    }

    pipeNext[3] = mn;
    }
    if (m_cycle >= pipeNext[4])
    {
    uint64_t mn = UINT64_MAX;
    for (PendingVfWrite &write : m_vfWritePipeline)
    {
        if (!write.valid)
            continue;
        if (write.readyCycle > m_cycle)
        {
            mn = std::min<uint64_t>(mn, write.readyCycle);
            continue;
        }
        for (uint32_t component = 0; component < 4u; ++component)
        {
            if ((write.laneMask & laneForComponent(component)) != 0u &&
                m_vfLatestWrite[write.reg][component] == write.sequence)
            {
                m_state.vf[write.reg][component] = write.value[component];
            }
        }
        write = {};
    }

    pipeNext[4] = mn;
    }
    if (m_cycle >= pipeNext[5])
    {
    uint64_t mn = UINT64_MAX;
    for (PendingViWrite &write : m_viWritePipeline)
    {
        if (!write.valid)
            continue;
        if (write.readyCycle > m_cycle)
        {
            mn = std::min<uint64_t>(mn, write.readyCycle);
            continue;
        }
        if (m_viLatestWrite[write.reg] == write.sequence)
            m_state.vi[write.reg] = static_cast<int16_t>(write.value);
        write = {};
    }

    pipeNext[5] = mn;
    }
    if (m_cycle >= pipeNext[6])
    {
    uint64_t mn = UINT64_MAX;
    for (PendingAccWrite &write : m_accWritePipeline)
    {
        if (!write.valid)
            continue;
        if (write.readyCycle > m_cycle)
        {
            mn = std::min<uint64_t>(mn, write.readyCycle);
            continue;
        }
        for (uint32_t component = 0; component < 4u; ++component)
        {
            if ((write.laneMask & laneForComponent(component)) != 0u &&
                m_accLatestWrite[component] == write.sequence)
            {
                m_state.acc[component] = write.value[component];
            }
        }
        write = {};
    }
    pipeNext[6] = mn;
    }
}

void VU1Interpreter::progressXgkick()
{
    if (!m_xgkick.active || !m_activeVuData || m_activeVuDataSize == 0u)
        return;

    ++m_xgkick.cycleCredit;
    while (m_xgkick.active && m_xgkick.cycleCredit >= 2u)
    {
        m_xgkick.cycleCredit -= 2u;
        if (m_xgkick.copiedBytes > XgkickPipeline::kBufferSize - 16u)
        {
            reportReservedInstruction(false, 0xFFFFFFFBu);
            m_xgkick.active = false;
            return;
        }

        const uint32_t qwordOffset = m_xgkick.copiedBytes;
        for (uint32_t i = 0; i < 16u; ++i)
        {
            const uint32_t source = (m_xgkick.sourceAddress + m_xgkick.copiedBytes + i) % m_activeVuDataSize;
            m_xgkick.packet[m_xgkick.copiedBytes + i] = m_activeVuData[source];
        }
        m_xgkick.copiedBytes += 16u;

        if (m_xgkick.currentTagEnd == 0u)
        {
            uint64_t tagLo = 0;
            std::memcpy(&tagLo, m_xgkick.packet.data() + qwordOffset, sizeof(tagLo));
            const uint32_t nloop = static_cast<uint32_t>(tagLo & 0x7FFFu);
            const uint32_t format = static_cast<uint32_t>((tagLo >> 58) & 0x3u);
            uint32_t nreg = static_cast<uint32_t>((tagLo >> 60) & 0xFu);
            if (nreg == 0u)
                nreg = 16u;

            uint64_t tagBytes = 16u;
            if (format == 0u)
                tagBytes += static_cast<uint64_t>(nloop) * nreg * 16u;
            else if (format == 1u)
                tagBytes += ((static_cast<uint64_t>(nloop) * nreg + 1u) & ~1ull) * 8u;
            else if (format == 2u || format == 3u) // FLG=3 ("disabled" in the GS manual) behaves exactly like IMAGE: NLOOP qwords of image data.
                tagBytes += static_cast<uint64_t>(nloop) * 16u;
            else
            {
                reportReservedInstruction(false, 0xFFFFFFF8u);
                m_xgkick.active = false;
                return;
            }

            if (tagBytes > XgkickPipeline::kBufferSize - qwordOffset)
            {
                reportReservedInstruction(false, 0xFFFFFFFBu);
                m_xgkick.active = false;
                return;
            }
            m_xgkick.currentTagEnd = qwordOffset + static_cast<uint32_t>(tagBytes);
            m_xgkick.currentTagEop = ((tagLo >> 15) & 1u) != 0u;
            if (m_xgkick.currentTagEop)
                m_xgkick.totalBytes = m_xgkick.currentTagEnd;
        }

        if (m_xgkick.copiedBytes >= m_xgkick.currentTagEnd)
        {
            if (m_xgkick.currentTagEop)
                finishXgkick();
            else
            {
                // The next transferred qword is another GIFtag.
                m_xgkick.currentTagEnd = 0u;
                m_xgkick.currentTagEop = false;
            }
        }
    }
}

void VU1Interpreter::finishXgkick()
{
    if (!m_xgkick.active)
        return;

    if (m_activeMemory)
        m_activeMemory->submitGifPacket(GifPathId::Path1, m_xgkick.packet.data(), m_xgkick.totalBytes);
    else if (m_activeGs)
        m_activeGs->processGIFPacket(m_xgkick.packet.data(), m_xgkick.totalBytes);
    m_xgkick.active = false;
}

void VU1Interpreter::startXgkick(uint32_t qwordAddress)
{
    if (m_unit != Unit::VU1 || !m_activeVuData || m_activeVuDataSize < 16u)
        return;

    const uint32_t sourceAddress = (qwordAddress * 16u) % m_activeVuDataSize;
    m_xgkick = {};
    m_xgkick.active = true;
    m_xgkick.sourceAddress = sourceAddress;
    m_xgkick.cycleCredit = 1u; // XGKICK's issue cycle counts toward PATH1.
    m_xgkick.issueCycle = m_cycle;
}

void VU1Interpreter::advanceOneCycle()
{
    ++m_cycle;
    m_state.cycles = m_cycle;
    // LSU commits become visible at the cycle boundary before PATH1 consumes
    // its next qword from VU memory.
    commitReadyPipelines();
    progressXgkick();
}

void VU1Interpreter::advanceTo(uint64_t targetCycle)
{
    while (m_cycle < targetCycle)
        advanceOneCycle();
}

bool VU1Interpreter::pipelinesPending() const
{
    if (m_fdiv.valid || m_xgkick.active)
        return true;
    for (const ScalarPipelineEntry &entry : m_efu)
        if (entry.valid)
            return true;
    for (const FlagPipelineEntry &entry : m_flagPipeline)
        if (entry.valid)
            return true;
    for (const PendingStore &store : m_storePipeline)
        if (store.valid)
            return true;
    for (const PendingVfWrite &write : m_vfWritePipeline)
        if (write.valid)
            return true;
    for (const PendingViWrite &write : m_viWritePipeline)
        if (write.valid)
            return true;
    for (const PendingAccWrite &write : m_accWritePipeline)
        if (write.valid)
            return true;
    return false;
}

void VU1Interpreter::flushPipelines()
{
    while (pipelinesPending())
        advanceOneCycle();
}

uint64_t VU1Interpreter::calculatePairReadyCycle(const DecodedInstructionPair &decoded) const
{
    uint64_t ready = m_cycle;
    const InstructionUsage *usages[2] = {
        &decoded.upperUsage,
        &decoded.lowerUsage};
    for (const InstructionUsage *usage : usages)
    {
        if (!usage)
            continue;
        for (uint32_t index = 0; index < usage->vfReadCount; ++index)
        {
            const VfAccess &access = usage->vfRead[index];
            for (uint32_t component = 0; component < 4u; ++component)
            {
                if ((access.lanes & laneForComponent(component)) != 0u)
                    ready = std::max(ready, m_vfReady[access.reg][component]);
            }
        }
        for (uint32_t reg = 1; reg < m_viReady.size(); ++reg)
        {
            if ((usage->viRead & (1u << reg)) != 0u)
                ready = std::max(ready, m_viReady[reg]);
        }
        for (uint32_t component = 0; component < 4u; ++component)
        {
            if ((usage->accRead & laneForComponent(component)) != 0u)
                ready = std::max(ready, m_accReady[component]);
        }
    }

    if (decoded.lowerUsage.pipeline == PipelineFdiv && m_fdiv.valid)
        ready = std::max(ready, m_fdiv.readyCycle);
    if (decoded.lowerUsage.pipeline == PipelineEfu)
        ready = std::max(ready, m_efuResourceReady);
    if (decoded.lowerUsage.waitQ && m_fdiv.valid)
        ready = std::max(ready, m_fdiv.readyCycle);
    if (decoded.lowerUsage.waitP)
    {
        for (const ScalarPipelineEntry &entry : m_efu)
            if (entry.valid)
                ready = std::max(ready, entry.readyCycle);
    }
    if (decoded.lowerUsage.pipeline == PipelineXgkick && m_xgkick.active)
        ready = std::max(ready, m_cycle + 1u);
    return ready;
}

void VU1Interpreter::markPairWrites(const DecodedInstructionPair &decoded)
{
    const VfAccess lowerWrite = decoded.lowerUsage.vfWrite;
    if (lowerWrite.reg != 0u &&
        decoded.suppressedLowerVf != lowerWrite.reg)
    {
        const uint32_t latency = decoded.lowerUsage.vfLatency != 0u
                                     ? decoded.lowerUsage.vfLatency
                                     : decoded.lowerUsage.latency;
        for (uint32_t component = 0; component < 4u; ++component)
        {
            if ((lowerWrite.lanes & laneForComponent(component)) != 0u)
                m_vfReady[lowerWrite.reg][component] = m_cycle + latency;
        }
    }

    const VfAccess upperWrite = decoded.upperUsage.vfWrite;
    if (upperWrite.reg != 0u)
    {
        const uint32_t latency = decoded.upperUsage.vfLatency != 0u
                                     ? decoded.upperUsage.vfLatency
                                     : decoded.upperUsage.latency;
        for (uint32_t component = 0; component < 4u; ++component)
        {
            if ((upperWrite.lanes & laneForComponent(component)) != 0u)
                m_vfReady[upperWrite.reg][component] = m_cycle + latency;
        }
    }

    for (uint32_t reg = 1; reg < m_viReady.size(); ++reg)
    {
        if ((decoded.lowerUsage.viWrite & (1u << reg)) != 0u)
            m_viReady[reg] = m_cycle + (decoded.lowerUsage.viLatency != 0u ? decoded.lowerUsage.viLatency : decoded.lowerUsage.latency);
    }
    for (uint32_t component = 0; component < 4u; ++component)
    {
        if ((decoded.upperUsage.accWrite & laneForComponent(component)) != 0u)
            m_accReady[component] = m_cycle + kAccForwardLatency;
    }
}

VU1Interpreter::InstructionUsage VU1Interpreter::decodeUpperUsage(uint32_t upper) const
{
    InstructionUsage usage;
    usage.pipeline = PipelineFmac;
    usage.latency = kFmacLatency;

    const uint8_t op = static_cast<uint8_t>(upper & 0x3Fu);
    const uint8_t dest = DEST(upper);
    const uint8_t fs = FS(upper);
    const uint8_t ft = FT(upper);
    const uint8_t fd = FD(upper);

    if (op <= 0x2Fu)
    {
        addVfRead(usage, fs, dest);
        addVfWrite(usage, fd, dest);
        if (op <= 0x1Bu)
            addVfRead(usage, ft, laneForComponent(op & 3u));
        else if (op >= 0x28u)
            addVfRead(usage, ft, op == 0x2Eu ? 0xEu : dest);
        if (op == 0x08u || op == 0x09u || op == 0x0Au || op == 0x0Bu ||
            op == 0x0Cu || op == 0x0Du || op == 0x0Eu || op == 0x0Fu ||
            op == 0x21u || op == 0x23u || op == 0x25u || op == 0x27u ||
            op == 0x29u || op == 0x2Du || op == 0x2Eu)
        {
            usage.accRead = dest;
        }
        return usage;
    }

    if (op >= 0x3Cu)
    {
        const uint8_t special = static_cast<uint8_t>((upper & 3u) | ((upper >> 4) & 0x7Cu));
        const bool writesAcc =
            special <= 0x0Fu ||
            (special >= 0x18u && special <= 0x1Cu) ||
            special == 0x1Eu ||
            (special >= 0x20u && special <= 0x2Au) ||
            (special >= 0x2Cu && special <= 0x2Eu);
        if (writesAcc)
        {
            addVfRead(usage, fs, dest);
            if (special <= 0x1Bu)
                addVfRead(usage, ft, laneForComponent(special & 3u));
            else if ((special >= 0x28u && special <= 0x2Eu))
                addVfRead(usage, ft, special == 0x2Eu ? 0xEu : dest);
            usage.accWrite = dest;
            if ((special >= 0x08u && special <= 0x0Fu) ||
                special == 0x21u || special == 0x23u || special == 0x25u ||
                special == 0x27u || special == 0x29u || special == 0x2Du)
            {
                usage.accRead = dest;
            }
        }
        else if (special >= 0x10u && special <= 0x17u)
        {
            addVfRead(usage, fs, dest);
            addVfWrite(usage, ft, dest);
        }
        else if (special == 0x1Du)
        {
            addVfRead(usage, fs, dest);
            addVfWrite(usage, ft, dest);
        }
        else if (special == 0x1Fu)
        {
            addVfRead(usage, fs, 0xEu);
            addVfRead(usage, ft, 0x1u);
            usage.writesClip = true;
        }
        else if (special != 0x2Fu && special != 0x30u)
        {
            usage.reserved = true;
        }
        return usage;
    }

    usage.reserved = true;
    return usage;
}

VU1Interpreter::InstructionUsage VU1Interpreter::decodeLowerUsage(uint32_t lower) const
{
    InstructionUsage usage;
    if (lower == 0u || lower == 0x8000033Cu)
        return usage;

    const uint8_t opHi = static_cast<uint8_t>((lower >> 25) & 0x7Fu);
    const uint8_t vfT = FT(lower);
    const uint8_t vfS = FS(lower);
    const uint8_t viT = VIT(lower);
    const uint8_t viS = VIS(lower);
    const uint8_t viD = VID(lower);
    const uint8_t dest = DEST(lower);
    auto readVi = [&](uint8_t reg)
    {
        if (reg != 0u)
            usage.viRead |= static_cast<uint16_t>(1u << reg);
    };
    auto writeVi = [&](uint8_t reg)
    {
        if (reg != 0u)
            usage.viWrite |= static_cast<uint16_t>(1u << reg);
    };

    switch (opHi)
    {
    case 0x00:
        usage.pipeline = PipelineLsu;
        usage.latency = 4u;
        readVi(viS);
        addVfWrite(usage, vfT, dest);
        return usage;
    case 0x01:
        usage.pipeline = PipelineLsu;
        usage.latency = 1u;
        readVi(viT);
        addVfRead(usage, vfS, dest);
        return usage;
    case 0x04:
        usage.pipeline = PipelineLsu;
        usage.latency = 4u;
        readVi(viS);
        writeVi(viT);
        return usage;
    case 0x05:
        usage.pipeline = PipelineLsu;
        usage.latency = 1u;
        readVi(viS);
        readVi(viT);
        return usage;
    case 0x08:
    case 0x09:
        usage.pipeline = PipelineIalu;
        usage.latency = 1u;
        usage.delaysNextBranchRead = true;
        readVi(viS);
        writeVi(viT);
        return usage;
    case 0x10:
    case 0x12:
    case 0x13:
        usage.pipeline = PipelineIalu;
        usage.latency = 1u;
        usage.readsClip = true;
        writeVi(1u);
        return usage;
    case 0x11:
        usage.pipeline = PipelineFmac;
        usage.latency = kFmacLatency;
        usage.writesClip = true;
        return usage;
    case 0x14:
    case 0x16:
    case 0x17:
        usage.pipeline = PipelineIalu;
        usage.latency = 1u;
        writeVi(viT);
        return usage;
    case 0x15:
        usage.pipeline = PipelineFmac;
        usage.latency = kFmacLatency;
        return usage;
    case 0x18:
    case 0x1A:
    case 0x1B:
        usage.pipeline = PipelineIalu;
        usage.latency = 1u;
        readVi(viS);
        writeVi(viT);
        return usage;
    case 0x1C:
        usage.pipeline = PipelineIalu;
        usage.latency = 1u;
        usage.readsClip = true;
        writeVi(viT);
        return usage;
    case 0x20:
        usage.pipeline = PipelineBranch;
        return usage;
    case 0x21:
        usage.pipeline = PipelineBranch;
        usage.latency = 1u;
        writeVi(viT);
        return usage;
    case 0x24:
        usage.pipeline = PipelineBranch;
        readVi(viS);
        return usage;
    case 0x25:
        usage.pipeline = PipelineBranch;
        usage.latency = 1u;
        readVi(viS);
        writeVi(viT);
        return usage;
    case 0x28:
    case 0x29:
        usage.pipeline = PipelineBranch;
        readVi(viS);
        readVi(viT);
        return usage;
    case 0x2C:
    case 0x2D:
    case 0x2E:
    case 0x2F:
        usage.pipeline = PipelineBranch;
        readVi(viS);
        return usage;
    case 0x40:
        break;
    default:
        usage.reserved = true;
        return usage;
    }

    const uint8_t direct = static_cast<uint8_t>(lower & 0x3Fu);
    if (direct == 0x30u || direct == 0x31u || direct == 0x34u || direct == 0x35u)
    {
        usage.pipeline = PipelineIalu;
        usage.latency = 1u;
        usage.delaysNextBranchRead = true;
        readVi(viS);
        readVi(viT);
        writeVi(viD);
        return usage;
    }
    if (direct == 0x32u)
    {
        usage.pipeline = PipelineIalu;
        usage.latency = 1u;
        usage.delaysNextBranchRead = true;
        readVi(viS);
        writeVi(viT);
        return usage;
    }
    if (direct < 0x3Cu)
    {
        usage.reserved = true;
        return usage;
    }

    const uint8_t special = static_cast<uint8_t>((lower & 3u) | ((lower >> 4) & 0x7Cu));
    switch (special)
    {
    case 0x30:
    case 0x31:
        usage.pipeline = PipelineFmac;
        usage.latency = 4u;
        addVfRead(usage, vfS, special == 0x31u ? 0xFu : dest);
        addVfWrite(usage, vfT, dest);
        break;
    case 0x34:
    case 0x36:
        usage.pipeline = PipelineLsu;
        usage.latency = 4u;
        usage.viLatency = 1u;
        usage.delaysNextBranchRead = true;
        readVi(viS);
        writeVi(viS);
        addVfWrite(usage, vfT, dest);
        break;
    case 0x35:
    case 0x37:
        usage.pipeline = PipelineLsu;
        usage.latency = 1u;
        usage.delaysNextBranchRead = true;
        readVi(viT);
        writeVi(viT);
        addVfRead(usage, vfS, dest);
        break;
    case 0x38:
        usage.pipeline = PipelineFdiv;
        usage.latency = 7u;
        addVfRead(usage, vfS, laneForComponent((lower >> 21) & 3u));
        addVfRead(usage, vfT, laneForComponent((lower >> 23) & 3u));
        break;
    case 0x39:
        usage.pipeline = PipelineFdiv;
        usage.latency = 7u;
        addVfRead(usage, vfT, laneForComponent((lower >> 23) & 3u));
        break;
    case 0x3A:
        usage.pipeline = PipelineFdiv;
        usage.latency = 13u;
        addVfRead(usage, vfS, laneForComponent((lower >> 21) & 3u));
        addVfRead(usage, vfT, laneForComponent((lower >> 23) & 3u));
        break;
    case 0x3B:
        usage.pipeline = PipelineFdiv;
        usage.waitQ = true;
        break;
    case 0x3C:
        usage.pipeline = PipelineIalu;
        usage.latency = 1u;
        usage.delaysNextBranchRead = true;
        addVfRead(usage, vfS, laneForComponent((lower >> 21) & 3u));
        writeVi(viT);
        break;
    case 0x3D:
        usage.pipeline = PipelineFmac;
        usage.latency = 4u;
        readVi(viS);
        addVfWrite(usage, vfT, dest);
        break;
    case 0x3E:
        usage.pipeline = PipelineLsu;
        usage.latency = 4u;
        readVi(viS);
        writeVi(viT);
        break;
    case 0x3F:
        usage.pipeline = PipelineLsu;
        usage.latency = 1u;
        readVi(viS);
        readVi(viT);
        break;
    case 0x40:
    case 0x41:
        usage.pipeline = PipelineFmac;
        usage.latency = 4u;
        addVfWrite(usage, vfT, dest);
        break;
    case 0x42:
    case 0x43:
        usage.pipeline = PipelineIalu;
        usage.latency = 1u;
        addVfRead(usage, vfS, laneForComponent((lower >> 21) & 3u));
        break;
    case 0x64:
        if (m_unit == Unit::VU0)
        {
            usage.reserved = true;
            break;
        }
        usage.pipeline = PipelineFmac;
        usage.latency = 4u;
        addVfWrite(usage, vfT, dest);
        break;
    case 0x68:
    case 0x69:
        usage.pipeline = PipelineIalu;
        usage.latency = 1u;
        writeVi(viT);
        break;
    case 0x6C:
        if (m_unit == Unit::VU0)
        {
            usage.reserved = true;
            break;
        }
        usage.pipeline = PipelineXgkick;
        usage.latency = 2u;
        readVi(viS);
        break;
    case 0x70:
    case 0x71:
    case 0x72:
    case 0x73:
    case 0x74:
    case 0x75:
    case 0x76:
    case 0x78:
    case 0x79:
    case 0x7A:
    case 0x7C:
    case 0x7D:
    case 0x7E:
        if (m_unit == Unit::VU0)
        {
            usage.reserved = true;
            break;
        }
        usage.pipeline = PipelineEfu;
        switch (special)
        {
        case 0x70:
            usage.latency = 11u;
            break;
        case 0x71:
        case 0x72:
        case 0x79: // ERSQRT
            usage.latency = 18u;
            break;
        case 0x73:
            usage.latency = 24u;
            break;
        case 0x74:
        case 0x75:
        case 0x7D: // EATAN
            usage.latency = 54u;
            break;
        case 0x76:
        case 0x78:
        case 0x7A:
            usage.latency = 12u;
            break;
        case 0x7C: // ESIN
            usage.latency = 29u;
            break;
        case 0x7E: // EEXP
            usage.latency = 44u;
            break;
        default:
            break;
        }
        if (special >= 0x70u && special <= 0x73u)
            addVfRead(usage, vfS, 0xEu);
        else if (special == 0x74u)
            addVfRead(usage, vfS, 0xCu);
        else if (special == 0x75u)
            addVfRead(usage, vfS, 0xAu);
        else if (special == 0x76u)
            addVfRead(usage, vfS, 0xFu);
        else
            addVfRead(usage, vfS, laneForComponent((lower >> 21) & 3u));
        break;
    case 0x7B:
        if (m_unit == Unit::VU0)
        {
            usage.reserved = true;
            break;
        }
        usage.pipeline = PipelineEfu;
        usage.waitP = true;
        break;
    default:
        usage.reserved = true;
        break;
    }
    return usage;
}

VU1Interpreter::DecodedInstructionPair VU1Interpreter::decodeInstructionPair(const uint8_t *vuCode, uint32_t pc) const
{
    DecodedInstructionPair decoded;
    std::memcpy(&decoded.lower, vuCode + pc, sizeof(decoded.lower));
    std::memcpy(&decoded.upper, vuCode + pc + sizeof(decoded.lower), sizeof(decoded.upper));
    decoded.iBit = (decoded.upper & 0x80000000u) != 0u;
    decoded.eBit = (decoded.upper & 0x40000000u) != 0u;
    decoded.mBit = (decoded.upper & 0x20000000u) != 0u;
    decoded.dBit = (decoded.upper & 0x10000000u) != 0u;
    decoded.tBit = (decoded.upper & 0x08000000u) != 0u;
    decoded.upperUsage = decodeUpperUsage(decoded.upper);
    if (!decoded.iBit)
        decoded.lowerUsage = decodeLowerUsage(decoded.lower);

    const uint8_t upperWriteReg = decoded.upperUsage.vfWrite.reg;
    if (upperWriteReg != 0u && (vfReadLanes(decoded.lowerUsage, upperWriteReg) != 0u || decoded.lowerUsage.vfWrite.reg == upperWriteReg))
    {
        decoded.upperVfShadowReg = upperWriteReg;
        if (decoded.lowerUsage.vfWrite.reg == upperWriteReg)
            decoded.suppressedLowerVf = upperWriteReg;
    }
    return decoded;
}

void VU1Interpreter::rebuildDecodedCodeCache(const uint8_t *vuCode, uint32_t codeSize,
                                             const PS2Memory *memory, uint64_t generation)
{
    const uint32_t pairCount = std::min<uint32_t>(codeSize / 8u, kMaxDecodedPairs);
    for (uint32_t i = 0; i < pairCount; ++i)
        m_decodedCodeCache[i] = decodeInstructionPair(vuCode, i * 8u);

    m_cachedVuCode = vuCode;
    m_cachedMemory = memory;
    m_cachedCodeSize = codeSize;
    m_cachedCodeGeneration = generation;
    m_decodedCodeCacheValid = true;
}

VU1Interpreter::DecodedInstructionPair VU1Interpreter::getDecodedInstructionPairForPc(
    const uint8_t *vuCode, uint32_t codeSize, PS2Memory *memory, uint32_t pc)
{
    if ((pc & 7u) != 0u)
        return decodeInstructionPair(vuCode, pc);

    const bool trackedVu1Code = memory != nullptr &&
                                ((m_unit == Unit::VU1 && vuCode == memory->getVU1Code()) ||
                                 (m_unit == Unit::VU0 && vuCode == memory->getVU0Code()));
    if (!trackedVu1Code)
        return decodeInstructionPair(vuCode, pc);

    const uint64_t generation = m_unit == Unit::VU1 ? memory->getVU1CodeGeneration() : memory->getVU0CodeGeneration();
    if (!m_decodedCodeCacheValid ||
        m_cachedVuCode != vuCode ||
        m_cachedMemory != memory ||
        m_cachedCodeSize != codeSize ||
        m_cachedCodeGeneration != generation)
    {
        rebuildDecodedCodeCache(vuCode, codeSize, memory, generation);
    }
    const uint32_t pairIndex = pc / 8u;
    if (pairIndex >= kMaxDecodedPairs)
        return decodeInstructionPair(vuCode, pc);
    return m_decodedCodeCache[pairIndex];
}

void VU1Interpreter::reportReservedInstruction(bool upper, uint32_t instruction)
{
    RUNTIME_ERROR(
        "[VU" << (m_unit == Unit::VU1 ? "1" : "0")
              << " reserved " << (upper ? "upper" : "lower")
              << "] cycle=" << m_cycle
              << " pc=0x" << std::hex << m_state.pc
              << " instruction=0x" << instruction
              << std::dec << '\n');
    m_stopRequested = true;
}

// ---- Compiled VU1 microprograms (console/tools/vu1gen.py). PS2X_VU_COMPILED=1 runs a translated program when the
// loaded code image is one we have; PS2X_VU_VERIFY=1 also runs the interpreter and compares VU memory and registers.
#include "vu1_compiled_common.h"
#include "vu1_compiled_v2.h"
using VuCompiledFn = bool (*)(VuCompiledCtx &, uint32_t);
static VuCompiledFn vu1CompiledLookup(uint64_t hash);
static VuCompiledFn vu0CompiledLookup(uint64_t hash);
namespace
{
    struct VuKickUser
    {
        uint8_t *mem;
        uint32_t size;
        PS2Memory *memory;
        GS *gs;
        bool send;
        uint64_t packets;
        uint64_t hash;
    };
    void vuCompiledKickImpl(void *userPtr, uint32_t qwordAddress);
    thread_local uint64_t g_vuKickNs = 0;
    void vuCompiledKick(void *userPtr, uint32_t qwordAddress)
    {
        static const bool timed = std::getenv("PS2X_VU_STAT") != nullptr;
        if (!timed)
            return vuCompiledKickImpl(userPtr, qwordAddress);
        const auto t0 = std::chrono::steady_clock::now();
        vuCompiledKickImpl(userPtr, qwordAddress);
        g_vuKickNs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    }
    void vuCompiledKickImpl(void *userPtr, uint32_t qwordAddress)
    {
        // Gathers the GIF packet XGKICK sends from VU1 data memory (wrapping at its end). Copies whole
        // runs; byte by byte with a modulo per byte (and a diagnostic hash) it was ~18% of the game thread.
        VuKickUser &u = *static_cast<VuKickUser *>(userPtr);
        // Fixed buffer (packets are capped at 64 KB below): no zero-fill and no reallocation per kick.
        struct KickBuf { uint8_t *p = new uint8_t[0x10000u + 0x4000u]; size_t n = 0; size_t size() const { return n; }
                         bool empty() const { return n == 0; } uint8_t *data() { return p; } ~KickBuf() { delete[] p; } };
        static thread_local KickBuf packet;
        packet.n = 0;
        auto copyWrapped = [&](uint32_t from, uint64_t bytes)
        {
            uint8_t *dst = packet.data() + packet.n;
            packet.n += bytes;
            while (bytes != 0u)
            {
                const uint32_t run = static_cast<uint32_t>(std::min<uint64_t>(bytes, u.size - from));
                std::memcpy(dst, u.mem + from, run);
                dst += run;
                bytes -= run;
                from = 0u;
            }
        };
        uint32_t addr = (qwordAddress * 16u) % u.size;
        for (int guard = 0; guard < 4096; ++guard)
        {
            uint8_t tag[16];
            for (uint32_t k = 0; k < 16u; ++k)
                tag[k] = u.mem[(addr + k) % u.size];
            uint64_t lo;
            std::memcpy(&lo, tag, 8);
            const uint32_t nloop = static_cast<uint32_t>(lo & 0x7FFFu);
            const uint32_t fmt = static_cast<uint32_t>((lo >> 58) & 3u);
            uint32_t nreg = static_cast<uint32_t>((lo >> 60) & 0xFu);
            if (nreg == 0u)
                nreg = 16u;
            uint64_t bytes = 16u;
            if (fmt == 0u)
                bytes += static_cast<uint64_t>(nloop) * nreg * 16u;
            else if (fmt == 1u)
                bytes += ((static_cast<uint64_t>(nloop) * nreg + 1u) & ~1ull) * 8u;
            else
                bytes += static_cast<uint64_t>(nloop) * 16u;
            if (packet.size() + bytes > 0x10000u)
                break;
            copyWrapped(addr, bytes);
            addr = static_cast<uint32_t>((addr + bytes) % u.size);
            if ((lo >> 15) & 1u)
                break;
        }
        ++u.packets;
        if (!u.send)
        {
            // Verification runs compare packets by hash.
            for (size_t k = 0; k < packet.n; ++k)
                u.hash = (u.hash ^ packet.p[k]) * 1099511628211ull;
            return;
        }
        if (packet.empty())
            return;
        if (u.memory)
            u.memory->submitGifPacket(GifPathId::Path1, packet.data(), static_cast<uint32_t>(packet.size()));
        else if (u.gs)
            u.gs->processGIFPacket(packet.data(), static_cast<uint32_t>(packet.size()));
    }
}

// VU1 only: true when the last execute()/resume() ran to a normal program end (E bit).
static bool g_vu1LastEnded = false;

void VU1Interpreter::execute(uint8_t *vuCode, uint32_t codeSize,
                             uint8_t *vuData, uint32_t dataSize,
                             GS &gs, PS2Memory *memory,
                             uint32_t startPC, uint32_t top, uint32_t itop,
                             uint32_t maxCycles)
{
    // resetScheduler() (several KB of pipeline state cleared per call, ~5% of the game thread) only runs
    // when the interpreter does: compiled programs do not use the pipeline model.
    m_state.pc = startPC & microAddressMask();
    m_state.ebit = false;
    m_state.haltAfterDelaySlot = false;
    m_state.stoppedByD = false;
    m_state.stoppedByT = false;
    m_state.top = top;
    m_state.itop = itop;
    m_state.branchPending = false;
    m_state.branchTarget = 0;
    m_state.branchDelay = 0;
    m_state.vf[0][0] = 0.0f;
    m_state.vf[0][1] = 0.0f;
    m_state.vf[0][2] = 0.0f;
    m_state.vf[0][3] = 1.0f;
    static const bool compiledOn = []() { const char *v = std::getenv("PS2X_VU_COMPILED"); return v && v[0] == '1'; }();
    static const bool verifyOn = []() { const char *v = std::getenv("PS2X_VU_VERIFY"); return v && v[0] == '1'; }();
    // Artifact hunt (PS2X_RED_FDUMP): for a few frames every call is verified and calls that emit a
    // perspective vertex with |Q| < 1e-20 have their input saved (bad<n>_in_data/state.bin in PS2X_VU_SNAP).
    const bool diagNow = g_ps2xVuDiagFrames.load(std::memory_order_relaxed) > 0;
    const bool verifyNow = verifyOn || diagNow;
    // VU0 microprograms (VCALLMS) the generator has compiled (vu0c_*.inc, tools/vu1gen.py --vu0).
    if (compiledOn && !verifyNow && m_unit == Unit::VU0 && memory && vuCode && codeSize >= 8u)
    {
        static uint64_t lastGen0 = ~0ull;
        static VuCompiledFn fn0 = nullptr;
        const uint64_t gen = memory->getVU0CodeGeneration();
        if (gen != lastGen0)
        {
            lastGen0 = gen;
            uint64_t h = 1469598103934665603ull;
            for (uint32_t k = 0; k < codeSize; ++k)
                h = (h ^ vuCode[k]) * 1099511628211ull;
            fn0 = vu0CompiledLookup(h);
            static int logged = 0;
            if (logged < 40 && []() { const char *v = std::getenv("PS2X_PERF_LOG"); return v && v[0] == '2'; }())
            {
                ++logged;
                std::fprintf(stderr, "[vucompiled] VU0 code image %016llx -> %s\n", static_cast<unsigned long long>(h),
                             fn0 ? "compiled" : "interpreter");
            }
        }
        if (fn0)
        {
            const int prevRound = std::fegetround();
            std::fesetround(FE_TOWARDZERO);
            VuCompiledCtx ctx;
            ctx.state = &m_state;
            ctx.mem = vuData;
            ctx.kick = nullptr;
            ctx.user = nullptr;
            const bool done = fn0(ctx, m_state.pc);
            if (prevRound != -1)
                std::fesetround(prevRound);
            m_cycle += ctx.pairs;
            m_state.cycles = m_cycle;
            if (done)
            {
                m_state.ebit = false;
                return;
            }
            static int fails = 0;
            if (fails++ < 20)
                std::fprintf(stderr, "[vucompiled] VU0 fell back to the interpreter at pc=0x%x (start 0x%x)\n", ctx.failPc, startPC);
            m_state.pc = ctx.failPc;
        }
    }
    if ((compiledOn || verifyNow) && m_unit == Unit::VU1 && memory && vuCode && codeSize >= 8u)
    {
        static uint64_t lastGen = ~0ull;
        static VuCompiledFn fn = nullptr;
        static uint64_t fnHash = 0;
        const uint64_t gen = memory->getVU1CodeGeneration();
        if (gen != lastGen)
        {
            lastGen = gen;
            // The game re-uploads its microprograms constantly (thousands of times a second) though only a few
            // images exist: match against copies of images already seen (memcmp) before hashing byte by byte.
            struct SeenImage { std::vector<uint8_t> code; uint64_t hash; VuCompiledFn fn; };
            static std::vector<SeenImage> seen;
            const SeenImage *hit = nullptr;
            for (const SeenImage &si : seen)
                if (si.code.size() == codeSize && std::memcmp(si.code.data(), vuCode, codeSize) == 0)
                {
                    hit = &si;
                    break;
                }
            if (hit)
            {
                fnHash = hit->hash;
                fn = hit->fn;
            }
            else
            {
                uint64_t h = 1469598103934665603ull;
                for (uint32_t k = 0; k < codeSize; ++k)
                    h = (h ^ vuCode[k]) * 1099511628211ull;
                fnHash = h;
                fn = vu1CompiledLookup(h);
                if (seen.size() < 16u)
                    seen.push_back(SeenImage{std::vector<uint8_t>(vuCode, vuCode + codeSize), h, fn});
                if ([]() { const char *v = std::getenv("PS2X_PERF_LOG"); return v && v[0] == '2'; }())
                    std::fprintf(stderr, "[vucompiled] code image %016llx -> %s\n", static_cast<unsigned long long>(h), fn ? "compiled" : "interpreter");
            }
        }
        static const long snapEvery = []() { const char *v = std::getenv("PS2X_VU_SNAPALL"); return v ? std::atol(v) : 0L; }();
        if (fn && snapEvery > 0)
        {
            static long snapCalls = 0, snapFiles = 0;
            static const char *snapDir = std::getenv("PS2X_VU_SNAP");
            if (snapDir && (snapCalls++ % snapEvery) == 0 && snapFiles < 600)
            {
                char path[1024];
                std::snprintf(path, sizeof(path), "%s/all_%016llx_%03ld_in_data.bin", snapDir, static_cast<unsigned long long>(fnHash), snapFiles);
                if (FILE *f = std::fopen(path, "wb")) { std::fwrite(vuData, 1, dataSize, f); std::fclose(f); }
                std::snprintf(path, sizeof(path), "%s/all_%016llx_%03ld_in_state.bin", snapDir, static_cast<unsigned long long>(fnHash), snapFiles);
                if (FILE *f = std::fopen(path, "wb")) { std::fwrite(&m_state, 1, sizeof(m_state), f); std::fclose(f); }
                ++snapFiles;
            }
        }
        if (fn && !verifyNow)
        {
            const int prevRound = std::fegetround();
            std::fesetround(FE_TOWARDZERO);
            VuKickUser user{vuData, dataSize, memory, &gs, true, 0, 0};
            VuCompiledCtx ctx;
            ctx.state = &m_state;
            ctx.mem = vuData;
            ctx.kick = &vuCompiledKick;
            ctx.user = &user;
            static const bool statOn = std::getenv("PS2X_VU_STAT") != nullptr;
            const auto t0 = statOn ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            const bool done = fn(ctx, m_state.pc);
            if (prevRound != -1)
                std::fesetround(prevRound);
            if (statOn)
            {
                // [vu1stat]: compiled VU1 calls, pairs and wall time per second (includes XGKICK forwarding).
                static uint64_t sCalls = 0, sPairs = 0, sNs = 0;
                static auto sLast = std::chrono::steady_clock::now();
                const auto t1 = std::chrono::steady_clock::now();
                ++sCalls;
                sPairs += ctx.pairs;
                sNs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
                const double el = std::chrono::duration<double>(t1 - sLast).count();
                if (el >= 2.0)
                {
                    std::fprintf(stderr, "[vu1stat] calls/s=%.0f Mpairs/s=%.2f busy=%.0f%% kick=%.0f%% ns/pair=%.2f\n", sCalls / el, sPairs / el / 1e6,
                                 100.0 * sNs / (el * 1e9), 100.0 * g_vuKickNs / (el * 1e9), sPairs ? double(sNs - std::min<uint64_t>(sNs, g_vuKickNs)) / double(sPairs) : 0.0);
                    g_vuKickNs = 0;
                    sCalls = sPairs = sNs = 0;
                    sLast = t1;
                }
            }
            m_cycle += ctx.pairs;
            m_state.cycles = m_cycle;
            if (done)
            {
                m_state.ebit = false;
                g_vu1LastEnded = true;
                return;
            }
            static int fails = 0;
            if (fails++ < 20)
                std::fprintf(stderr, "[vucompiled] fell back to the interpreter at pc=0x%x (start 0x%x)\n", ctx.failPc, startPC);
            m_state.pc = ctx.failPc;
        }
        else if (fn && verifyNow)
        {
            // Compiled run on copies (no GIF output), then the interpreter for real, then compare.
            static std::vector<uint8_t> memCopy;
            memCopy.assign(vuData, vuData + dataSize);
            VU1State cst = m_state;
            static std::vector<uint8_t> inData;
            inData.assign(vuData, vuData + dataSize);
            const VU1State inState = m_state;
            const int prevRound = std::fegetround();
            std::fesetround(FE_TOWARDZERO);
            VuKickUser user{memCopy.data(), dataSize, memory, &gs, false, 0, 0};
            VuCompiledCtx ctx;
            ctx.state = &cst;
            ctx.mem = memCopy.data();
            ctx.kick = &vuCompiledKick;
            ctx.user = &user;
            const bool done = fn(ctx, m_state.pc);
            if (prevRound != -1)
                std::fesetround(prevRound);
            const uint64_t startCycle = m_cycle;
            g_ps2xBadVertex.store(false, std::memory_order_relaxed);
            { const uint32_t pcKeep = m_state.pc; resetScheduler(); m_state.pc = pcKeep; } run(vuCode, codeSize, vuData, dataSize, gs, memory, maxCycles);
            const bool interpDone = (m_cycle - startCycle) < maxCycles;
            if (diagNow && g_ps2xBadVertex.exchange(false, std::memory_order_relaxed))
            {
                static int nBad = 0;
                static const char *badDir = std::getenv("PS2X_VU_SNAP");
                if (nBad < 8 && badDir)
                {
                    char path[1024];
                    std::snprintf(path, sizeof(path), "%s/bad%d_in_data.bin", badDir, nBad);
                    if (FILE *f = std::fopen(path, "wb")) { std::fwrite(inData.data(), 1, inData.size(), f); std::fclose(f); }
                    std::snprintf(path, sizeof(path), "%s/bad%d_in_state.bin", badDir, nBad);
                    if (FILE *f = std::fopen(path, "wb")) { std::fwrite(&inState, 1, sizeof(inState), f); std::fclose(f); }
                    if (nBad == 0)
                        if (const char *ramPath = std::getenv("PS2X_RAMDUMP_BAD"))
                            if (FILE *f = std::fopen(ramPath, "wb")) { std::fwrite(memory->getRDRAM(), 1, 32u * 1024u * 1024u, f); std::fclose(f); }
                    std::fprintf(stderr, "[vubad] #%d start=0x%x hash=%016llx end pc=0x%x (input saved)\n", nBad, startPC,
                                 static_cast<unsigned long long>(fnHash), m_state.pc);
                }
                ++nBad;
            }
            static uint64_t calls = 0, bad = 0;
            ++calls;
            if (done && interpDone)
            {
                // Words that differ by a few ulp (or by a small integer step after FTOI)
                // count as equal: the interpreter's MADD is fused by the host compiler
                // (one rounding), the compiled code rounds the product separately.
                static const uint32_t tol = []() { const char *v = std::getenv("PS2X_VU_VERIFY_TOL"); return v ? static_cast<uint32_t>(std::strtoul(v, nullptr, 0)) : 0u; }();
                auto nearWord = [](const void *pa, const void *pb) {
                    uint32_t a, b;
                    std::memcpy(&a, pa, 4);
                    std::memcpy(&b, pb, 4);
                    if (a == b) return true;
                    if ((a ^ b) & 0x80000000u) return ((a | b) & 0x7FFFFFFFu) <= tol;
                    const uint32_t d = a > b ? a - b : b - a;
                    return d <= tol;
                };
                int memDiff = -1;
                for (uint32_t k = 0; k < dataSize; k += 4)
                    if (!nearWord(memCopy.data() + k, vuData + k)) { memDiff = static_cast<int>(k); break; }
                int vfDiff = -1, viDiff = -1;
                for (int r = 1; r < 32 && vfDiff < 0; ++r)
                    for (int c = 0; c < 4; ++c)
                        if (!nearWord(&cst.vf[r][c], &m_state.vf[r][c])) { vfDiff = r; break; }
                for (int r = 1; r < 16 && viDiff < 0; ++r)
                    if ((cst.vi[r] & 0xFFFF) != (m_state.vi[r] & 0xFFFF)) viDiff = r;
                const bool accDiff = !nearWord(&cst.acc[0], &m_state.acc[0]) || !nearWord(&cst.acc[1], &m_state.acc[1]) || !nearWord(&cst.acc[2], &m_state.acc[2]) || !nearWord(&cst.acc[3], &m_state.acc[3]);
                const bool clipDiff = (cst.clip & 0xFFFFFFu) != (m_state.clip & 0xFFFFFFu) || cst.pc != m_state.pc;
                if (cst.pc != m_state.pc) { static int np = 0; if (np++ < 8) std::fprintf(stderr, "[vuverify] end pc compiled=0x%x interp=0x%x\n", cst.pc, m_state.pc); }
                if (memDiff >= 0 || vfDiff >= 0 || viDiff >= 0 || accDiff || clipDiff)
                {
                    ++bad;
                    static uint32_t seenPc[32] = {}; static int seenCnt[32] = {}; static int seenN = 0;
                    int slot = -1;
                    for (int q = 0; q < seenN; ++q) if (seenPc[q] == startPC) { slot = q; break; }
                    if (slot < 0 && seenN < 32) { slot = seenN++; seenPc[slot] = startPC; }
                    static int snaps = 0;
                    static const char *snapDir = std::getenv("PS2X_VU_SNAP");
                    static uint32_t snapPcs[8]; static int snapPcN = 0;
                    bool snapNew = true;
                    for (int q = 0; q < snapPcN; ++q) if (snapPcs[q] == startPC) snapNew = false;
                    if (snapDir && snaps < 8 && snapNew)
                    {
                        auto put = [&](const char *name, const void *p, size_t n) {
                            char path[1024];
                            std::snprintf(path, sizeof(path), "%s/snap%d_%s.bin", snapDir, snaps, name);
                            if (FILE *f = std::fopen(path, "wb")) { std::fwrite(p, 1, n, f); std::fclose(f); }
                        };
                        put("in_data", inData.data(), inData.size());
                        put("in_state", &inState, sizeof(inState));
                        put("comp_data", memCopy.data(), memCopy.size());
                        put("comp_state", &cst, sizeof(cst));
                        put("interp_data", vuData, dataSize);
                        put("interp_state", &m_state, sizeof(m_state));
                        std::fprintf(stderr, "[vuverify] snapshot %d written (start 0x%x, sizeof state %zu)\n", snaps, startPC, sizeof(VU1State));
                        snapPcs[snapPcN++] = startPC;
                        ++snaps;
                    }
                    if (slot >= 0 && ++seenCnt[slot] <= 4)
                    {
                        std::fprintf(stderr, "[vuverify] MISMATCH start=0x%x pairs=%llu mem@0x%x vf%d vi%d acc=%d clip=%d\n", startPC,
                                     static_cast<unsigned long long>(ctx.pairs), memDiff, vfDiff, viDiff, accDiff ? 1 : 0, clipDiff ? 1 : 0);
                        if (memDiff >= 0)
                        {
                            uint32_t a, b;
                            std::memcpy(&a, memCopy.data() + memDiff, 4);
                            std::memcpy(&b, vuData + memDiff, 4);
                            std::fprintf(stderr, "[vuverify]   mem compiled=%08x interp=%08x\n", a, b);
                        }
                        if (vfDiff >= 0)
                            std::fprintf(stderr, "[vuverify]   vf%d compiled=(%g %g %g %g) interp=(%g %g %g %g)\n", vfDiff, cst.vf[vfDiff][0], cst.vf[vfDiff][1], cst.vf[vfDiff][2], cst.vf[vfDiff][3], m_state.vf[vfDiff][0], m_state.vf[vfDiff][1], m_state.vf[vfDiff][2], m_state.vf[vfDiff][3]);
                        if (viDiff >= 0)
                            std::fprintf(stderr, "[vuverify]   vi%d compiled=%d interp=%d\n", viDiff, cst.vi[viDiff], m_state.vi[viDiff]);
                    }
                }
            }
            else if (!done)
            {
                static int nf = 0;
                if (nf++ < 20)
                    std::fprintf(stderr, "[vuverify] compiled stopped at pc=0x%x (start 0x%x)\n", ctx.failPc, startPC);
            }
            if ((calls % 20000u) == 0u)
                std::fprintf(stderr, "[vuverify] %llu calls, %llu mismatches\n", static_cast<unsigned long long>(calls), static_cast<unsigned long long>(bad));
            return;
        }
    }
    { const uint32_t pcKeep = m_state.pc; resetScheduler(); m_state.pc = pcKeep; } run(vuCode, codeSize, vuData, dataSize, gs, memory, maxCycles);
}

void VU1Interpreter::resume(uint8_t *vuCode, uint32_t codeSize,
                            uint8_t *vuData, uint32_t dataSize,
                            GS &gs, PS2Memory *memory,
                            uint32_t top, uint32_t itop, uint32_t maxCycles)
{
    // MSCNT after a normal program end (E bit): the pipeline is drained, so this is the same as a
    // fresh start at the current pc and can go through the compiled-program path in execute().
    static const bool compiledPath = []() {
        const char *a = std::getenv("PS2X_VU_COMPILED");
        const char *b = std::getenv("PS2X_VU_VERIFY");
        return (a && a[0] == '1') || (b && b[0] == '1');
    }();
    if (compiledPath && m_unit == Unit::VU1 && g_vu1LastEnded && !m_state.stoppedByD && !m_state.stoppedByT && !m_state.branchPending)
    {
        execute(vuCode, codeSize, vuData, dataSize, gs, memory, m_state.pc, top, itop, maxCycles);
        return;
    }
    m_state.top = top;
    m_state.itop = itop;
    m_state.stoppedByD = false;
    m_state.stoppedByT = false;
    run(vuCode, codeSize, vuData, dataSize, gs, memory, maxCycles);
}

void VU1Interpreter::run(uint8_t *vuCode, uint32_t codeSize,
                         uint8_t *vuData, uint32_t dataSize,
                         GS &gs, PS2Memory *memory, uint32_t maxCycles)
{
    m_activeVuData = vuData;
    m_activeVuDataSize = dataSize;
    m_activeGs = &gs;
    m_activeMemory = memory;

    const int previousRoundingMode = std::fegetround();
    const bool useVuRounding = std::fesetround(FE_TOWARDZERO) == 0;
    const uint64_t budgetEnd = m_cycle + maxCycles;
    bool programEnded = false;
    static const bool vuStatsOn = []() { const char *v = std::getenv("PS2X_PERF_LOG"); return v && v[0] == '2'; }();
    // PS2X_VU_FAST=1: VF/VI/ACC results are written at once instead of through the latency queues. The hazard
    // stalls (m_vfReady via markPairWrites), the delayed MAC/status/clip flags, Q/P, stores and the branch VI quirk
    // are kept, so a pair that reads a register still waits for it as before.
    static const bool vuFast = []() { const char *v = std::getenv("PS2X_VU_FAST"); return v && v[0] == '1'; }();
    const uint64_t statsStartCycle = m_cycle;
    ++g_vuStats.calls;
    static const char *censusDir = std::getenv("PS2X_VU_CENSUS");
    VuCensusVal *censusEntry = nullptr;
    const uint64_t censusPairsStart = g_vuStats.pairs;
    if (censusDir && memory)
    {
        // VU0 images too (vu0_<hash>.bin), to compile the VU0 microprograms the game runs.
        const bool vu0 = m_unit == Unit::VU0;
        static uint64_t vu0CensusGen = ~0ull, vu0CensusHash = 0;
        uint64_t &censusGen = vu0 ? vu0CensusGen : g_vuCensusGen;
        uint64_t &censusHash = vu0 ? vu0CensusHash : g_vuCensusHash;
        const uint64_t gen = vu0 ? memory->getVU0CodeGeneration() : memory->getVU1CodeGeneration();
        if (gen != censusGen)
        {
            censusGen = gen;
            uint64_t h = 1469598103934665603ull;
            for (uint32_t k = 0; k < codeSize; ++k)
                h = (h ^ vuCode[k]) * 1099511628211ull;
            censusHash = h;
            char path[512];
            std::snprintf(path, sizeof(path), "%s/%s_%016llx.bin", censusDir, vu0 ? "vu0" : "vu1", static_cast<unsigned long long>(h));
            if (FILE *existing = std::fopen(path, "rb"))
                std::fclose(existing);
            else if (FILE *f = std::fopen(path, "wb"))
            {
                std::fwrite(vuCode, 1, codeSize, f);
                std::fclose(f);
                std::fprintf(stderr, "[vucensus] new %s code image %016llx (%u bytes)\n", vu0 ? "VU0" : "VU1",
                             static_cast<unsigned long long>(h), codeSize);
            }
        }
        censusEntry = &g_vuCensus[VuCensusKey{censusHash, m_state.pc}];
        ++censusEntry->calls;
    }
    while (m_cycle < budgetEnd && !m_stopRequested)
    {
        commitReadyPipelines();
        if (m_state.pc + 8u > codeSize)
            break;

        const DecodedInstructionPair decoded = getDecodedInstructionPairForPc(vuCode, codeSize, memory, m_state.pc);
        if (decoded.upperUsage.reserved || decoded.lowerUsage.reserved)
        {
            reportReservedInstruction(decoded.upperUsage.reserved, decoded.upperUsage.reserved ? decoded.upper : decoded.lower);
            break;
        }

        uint64_t readyCycle = calculatePairReadyCycle(decoded);
        ++g_vuStats.pairs;
        if (readyCycle > m_cycle)
            g_vuStats.stallCycles += std::min<uint64_t>(readyCycle, budgetEnd) - m_cycle;
        while (readyCycle > m_cycle)
        {
            if (readyCycle >= budgetEnd)
            {
                advanceTo(budgetEnd);
                break;
            }
            advanceTo(readyCycle);
            readyCycle = calculatePairReadyCycle(decoded);
        }
        if (m_cycle >= budgetEnd)
            break;

        uint8_t writtenVi = 0u;
        int32_t oldVi = 0;
        for (uint32_t reg = 1; reg < 16u; ++reg)
        {
            if ((decoded.lowerUsage.viWrite & (1u << reg)) != 0u)
            {
                writtenVi = static_cast<uint8_t>(reg);
                oldVi = m_state.vi[reg];
                break;
            }
        }

        const VfAccess upperWrite = decoded.upperUsage.vfWrite;
        const VfAccess lowerWrite = decoded.lowerUsage.vfWrite;
        const bool hasUpperWrite = !vuFast && upperWrite.reg != 0u;
        const bool hasLowerWrite = !vuFast && lowerWrite.reg != 0u && decoded.suppressedLowerVf != lowerWrite.reg;
        const bool hasDistinctLowerWrite = hasLowerWrite && (!hasUpperWrite || lowerWrite.reg != upperWrite.reg);
        float oldUpperVf[4]{};
        float newUpperVf[4]{};
        float oldLowerVf[4]{};
        float newLowerVf[4]{};
        float oldAcc[4]{};
        float newAcc[4]{};
        if (hasUpperWrite)
            std::memcpy(oldUpperVf, m_state.vf[upperWrite.reg], sizeof(oldUpperVf));
        if (hasDistinctLowerWrite)
            std::memcpy(oldLowerVf, m_state.vf[lowerWrite.reg], sizeof(oldLowerVf));
        if (!vuFast && decoded.upperUsage.accWrite != 0u)
            std::memcpy(oldAcc, m_state.acc, sizeof(oldAcc));

        if (decoded.iBit)
        {
            execUpper(decoded.upper);
            float immediate = 0.0f;
            std::memcpy(&immediate, &decoded.lower, sizeof(immediate));
            m_state.i = normalizeOperand(immediate);
        }
        else if (decoded.upperVfShadowReg != 0u)
        {
            float oldVf[4]{};
            float upperVf[4]{};
            std::memcpy(oldVf,
                        m_state.vf[decoded.upperVfShadowReg],
                        sizeof(oldVf));
            execUpper(decoded.upper);
            std::memcpy(upperVf,
                        m_state.vf[decoded.upperVfShadowReg],
                        sizeof(upperVf));
            std::memcpy(m_state.vf[decoded.upperVfShadowReg],
                        oldVf,
                        sizeof(oldVf));
            execLower(decoded.lower, vuData, dataSize, gs, memory, decoded.upper);
            std::memcpy(m_state.vf[decoded.upperVfShadowReg],
                        upperVf,
                        sizeof(upperVf));
        }
        else
        {
            execUpper(decoded.upper);
            execLower(decoded.lower, vuData, dataSize, gs, memory, decoded.upper);
        }

        m_viBranchBackupValid = false;

        if (hasUpperWrite)
        {
            std::memcpy(newUpperVf, m_state.vf[upperWrite.reg], sizeof(newUpperVf));
            std::memcpy(m_state.vf[upperWrite.reg], oldUpperVf, sizeof(oldUpperVf));
            const uint32_t latency =
                decoded.upperUsage.vfLatency != 0u
                    ? decoded.upperUsage.vfLatency
                    : decoded.upperUsage.latency;
            queueVfWrite(upperWrite.reg, upperWrite.lanes, newUpperVf, latency);
        }
        if (hasDistinctLowerWrite)
        {
            std::memcpy(newLowerVf, m_state.vf[lowerWrite.reg], sizeof(newLowerVf));
            std::memcpy(m_state.vf[lowerWrite.reg], oldLowerVf, sizeof(oldLowerVf));
            const uint32_t latency = decoded.lowerUsage.vfLatency != 0u
                                         ? decoded.lowerUsage.vfLatency
                                         : decoded.lowerUsage.latency;
            queueVfWrite(lowerWrite.reg, lowerWrite.lanes, newLowerVf, latency);
        }
        if (!vuFast && decoded.upperUsage.accWrite != 0u)
        {
            std::memcpy(newAcc, m_state.acc, sizeof(newAcc));
            std::memcpy(m_state.acc, oldAcc, sizeof(oldAcc));
            // ACC is forwarded to the next upper instruction. Its arithmetic
            // flags still use the normal four-cycle FMAC timeline.
            queueAccWrite(decoded.upperUsage.accWrite, newAcc,
                          kAccForwardLatency);
        }
        if (!vuFast && writtenVi != 0u)
        {
            const int32_t newVi = m_state.vi[writtenVi];
            m_state.vi[writtenVi] = oldVi;
            const uint32_t latency =
                decoded.lowerUsage.viLatency != 0u
                    ? decoded.lowerUsage.viLatency
                    : decoded.lowerUsage.latency;
            queueViWrite(writtenVi, newVi, latency);
        }

        markPairWrites(decoded);
        if (writtenVi != 0u && decoded.lowerUsage.delaysNextBranchRead)
            recordViWriteForBranch(writtenVi, oldVi);

        m_state.vf[0][0] = 0.0f;
        m_state.vf[0][1] = 0.0f;
        m_state.vf[0][2] = 0.0f;
        m_state.vf[0][3] = 1.0f;
        m_state.vi[0] = 0;

        uint32_t nextPc = m_state.pc + 8u;
        if (nextPc >= codeSize)
            nextPc = 0u;
        m_state.pc = nextPc;

        if (m_state.branchPending)
        {
            if (m_state.branchDelay == 0u)
            {
                m_state.pc = m_state.branchTarget & microAddressMask();
                m_state.branchPending = false;
            }
            else
            {
                --m_state.branchDelay;
            }
        }

        const bool dHalt = decoded.dBit && m_state.dBitEnabled;
        const bool tHalt = decoded.tBit && m_state.tBitEnabled;
        const bool haltBit = dHalt || tHalt;
        const bool haltBranch = haltBit && decoded.lowerUsage.pipeline == PipelineBranch;

        if (m_state.haltAfterDelaySlot)
        {
            m_state.stoppedByD = m_pendingHaltD;
            m_state.stoppedByT = m_pendingHaltT;
            programEnded = true;
        }
        else if (m_state.ebit)
            programEnded = true;
        else if (haltBit && !haltBranch)
        {
            m_state.stoppedByD = dHalt;
            m_state.stoppedByT = tHalt;
            programEnded = true;
        }
        else if (decoded.eBit)
            m_state.ebit = true;
        else if (haltBranch)
        {
            m_state.haltAfterDelaySlot = true;
            m_pendingHaltD = dHalt;
            m_pendingHaltT = tHalt;
        }

        advanceOneCycle();
        if (programEnded)
            break;
    }

    if (programEnded)
    {
        flushPipelines();
        m_state.ebit = false;
        m_state.haltAfterDelaySlot = false;
        m_pendingHaltD = false;
        m_pendingHaltT = false;
    }
    g_vuStats.cycles += m_cycle - statsStartCycle;
    if (censusEntry)
    {
        censusEntry->pairs += g_vuStats.pairs - censusPairsStart;
        const auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration<double>(now - g_vuCensusLast).count() >= 10.0)
        {
            g_vuCensusLast = now;
            std::vector<std::pair<VuCensusKey, VuCensusVal>> rows(g_vuCensus.begin(), g_vuCensus.end());
            std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second.pairs > b.second.pairs; });
            uint64_t total = 0;
            for (const auto &r : rows)
                total += r.second.pairs;
            std::fprintf(stderr, "[vucensus] %zu (program,pc) entries, %llu pairs total; top:\n", rows.size(),
                         static_cast<unsigned long long>(total));
            for (size_t k = 0; k < rows.size() && k < 15; ++k)
                std::fprintf(stderr, "[vucensus]   %016llx pc=0x%04x calls=%llu pairs=%llu (%.1f%%)\n",
                             static_cast<unsigned long long>(rows[k].first.hash), rows[k].first.pc,
                             static_cast<unsigned long long>(rows[k].second.calls),
                             static_cast<unsigned long long>(rows[k].second.pairs),
                             total ? 100.0 * rows[k].second.pairs / total : 0.0);
        }
    }
    if (programEnded)
        ++g_vuStats.ended;
    if (m_unit == Unit::VU1)
        g_vu1LastEnded = programEnded && !m_state.stoppedByD && !m_state.stoppedByT;
    if (vuStatsOn)
    {
        const auto now = std::chrono::steady_clock::now();
        const double secs = std::chrono::duration<double>(now - g_vuStats.last).count();
        if (secs >= 5.0)
        {
            std::fprintf(stderr, "[vustats] per s: calls=%.0f ended=%.0f pairs=%.0f cycles=%.0f stall=%.0f (%.0f%%) unit=%d\n",
                         g_vuStats.calls / secs, g_vuStats.ended / secs, g_vuStats.pairs / secs, g_vuStats.cycles / secs,
                         g_vuStats.stallCycles / secs,
                         g_vuStats.cycles ? 100.0 * g_vuStats.stallCycles / g_vuStats.cycles : 0.0, static_cast<int>(m_unit));
            g_vuStats = VuRunStats{};
            g_vuStats.last = now;
        }
    }
    m_state.cycles = m_cycle;
    if (useVuRounding && previousRoundingMode != -1)
        std::fesetround(previousRoundingMode);
}

// ---- generated VU1 programs (musashi/tools/vu1gen.py). They come from the game, so they are not in the
// repository; without them the VU interpreter runs instead.
#if defined(PS2X_GAME_LIBRARY)
VuCompiledFn ps2xGameVu(uint64_t hash, int unit); // src/lib/ps2x_game_host.cpp: they are in the game library
#elif __has_include("vu1c_b28250a155671b4f.inc") && __has_include("vu1c_e2b76fbd360e40ff.inc")
#define PS2X_HAVE_VU1C 1
#include "vu1c_b28250a155671b4f.inc"
#include "vu1c_e2b76fbd360e40ff.inc"
#endif
static VuCompiledFn vu1CompiledLookup(uint64_t hash)
{
    (void)hash;
#ifdef PS2X_GAME_LIBRARY
    return ps2xGameVu(hash, 1);
#endif
#ifdef PS2X_HAVE_VU1C
    if (hash == 0xb28250a155671b4full)
        return &vu1c_b28250a155671b4f::run;
    if (hash == 0xe2b76fbd360e40ffull)
        return &vu1c_e2b76fbd360e40ff::run;
#endif
    return nullptr;
}

// ---- generated VU0 programs (tools/vu1gen.py --vu0)
#if !defined(PS2X_GAME_LIBRARY) && __has_include("vu0c_registry.inc")
#include "vu0c_registry.inc" // includes the vu0c_*.inc files and defines VU0_COMPILED_TABLE
#endif
#ifndef VU0_COMPILED_TABLE
#define VU0_COMPILED_TABLE
#endif
static VuCompiledFn vu0CompiledLookup(uint64_t hash)
{
    (void)hash;
#ifdef PS2X_GAME_LIBRARY
    return ps2xGameVu(hash, 0);
#endif
    VU0_COMPILED_TABLE
    return nullptr;
}

#if defined(__clang__)
#pragma STDC FP_CONTRACT DEFAULT
#endif
