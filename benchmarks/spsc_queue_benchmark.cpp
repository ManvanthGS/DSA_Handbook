/**
 * @file spsc_queue_benchmark.cpp
 * @brief Lightweight multi-run standalone benchmark harness for SPSCQueue.
 *
 * Scenarios covered:
 * 1. Ping-Pong Round-Trip Latency (RTT / 2 for one-way core-to-core latency)
 * 2. Sustained Peak Concurrent Throughput (M ops/s and GiB/s)
 * 3. Uncontended Single-Thread Push / Pop (throughput and isolated per-op latency)
 * 4. Empty / Full Boundary Behavior (failed try_push/try_pop + empty-spin contention)
 *
 * Every scenario executes across N runs (default: 5, override via --runs=N) and reports
 * the median across runs along with run-to-run spread% ((max - min) / median * 100).
 */

#include "data_structures/queue/spsc_queue.hpp"
#include "tsc_timer.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

namespace
{

using namespace dsa_handbook::bench;

template <std::size_t Bytes>
struct Payload
{
    static_assert(Bytes >= sizeof(uint64_t), "Payload must be at least 8 bytes");
    uint64_t seq{0};
    std::array<uint8_t, Bytes - sizeof(uint64_t)> data{};
};

template <>
struct Payload<sizeof(uint64_t)>
{
    uint64_t seq{0};
};

static_assert(sizeof(Payload<8>) == 8);
static_assert(sizeof(Payload<64>) == 64);
static_assert(sizeof(Payload<256>) == 256);
static_assert(sizeof(Payload<1024>) == 1024);
static_assert(sizeof(Payload<4096>) == 4096);
static_assert(std::is_trivially_copyable_v<Payload<8>>);
static_assert(std::is_trivially_copyable_v<Payload<4096>>);

struct ThroughputResult
{
    std::string label;
    double nsPerOp{0.0};
    double mOpsPerSec{0.0};
    double bytesPerSec{0.0};
    double spreadPct{0.0};
};

struct LatencyRow
{
    std::string label;
    LatencyStats stats;
    double p50SpreadPct{0.0};
};

std::string formatPayloadName(std::size_t bytes)
{
    if (bytes >= 1024 && (bytes % 1024 == 0))
    {
        return std::to_string(bytes / 1024) + "KB";
    }
    return std::to_string(bytes) + "B";
}

std::string formatBytesPerSec(double bytesPerSec)
{
    std::ostringstream os;
    os << std::fixed << std::setprecision(2);
    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
    constexpr double kMiB = 1024.0 * 1024.0;
    if (bytesPerSec >= kGiB)
    {
        os << (bytesPerSec / kGiB) << " GiB/s";
    }
    else
    {
        os << (bytesPerSec / kMiB) << " MiB/s";
    }
    return os.str();
}

void printSectionHeader(const std::string& title)
{
    std::cout << "\n=== " << title << " ===\n";
}

void printThroughputTable(const std::vector<ThroughputResult>& rows, bool showBandwidth)
{
    std::cout << std::left << std::setw(26) << "Case" << std::right << std::setw(12)
              << "ns/op" << std::setw(12) << "M ops/s";
    if (showBandwidth)
    {
        std::cout << std::setw(14) << "Bandwidth";
    }
    std::cout << std::setw(11) << "spread" << "\n"
              << std::string(showBandwidth ? 75 : 61, '-') << "\n";

    std::cout << std::fixed << std::setprecision(2);
    for (const auto& r : rows)
    {
        std::cout << std::left << std::setw(26) << r.label << std::right << std::setw(12)
                  << r.nsPerOp << std::setw(12) << r.mOpsPerSec;
        if (showBandwidth)
        {
            std::cout << std::setw(14) << formatBytesPerSec(r.bytesPerSec);
        }
        std::cout << std::setw(10) << r.spreadPct << "%\n";
    }
}

void printLatencyTable(const std::vector<LatencyRow>& rows)
{
    std::cout << std::left << std::setw(30) << "Case" << std::right << std::setw(11)
              << "mean (ns)" << std::setw(11) << "p50 (ns)" << std::setw(11)
              << "p99 (ns)" << std::setw(11) << "p99.9 (ns)" << std::setw(13)
              << "max (ns)" << std::setw(11) << "p50 sprd" << "\n"
              << std::string(108, '-') << "\n";

    std::cout << std::fixed << std::setprecision(2);
    for (const auto& r : rows)
    {
        std::cout << std::left << std::setw(30) << r.label << std::right << std::setw(11)
                  << r.stats.mean_ns << std::setw(11) << r.stats.p50_ns << std::setw(11)
                  << r.stats.p99_ns << std::setw(11) << r.stats.p999_ns << std::setw(13)
                  << r.stats.max_ns << std::setw(10) << r.p50SpreadPct << "%\n";
    }
}

double medianAndSpread(std::vector<double>& values, double& spreadPct)
{
    if (values.empty())
    {
        spreadPct = 0.0;
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const double median = values[values.size() / 2];
    spreadPct = (median > 0.0) ? ((values.back() - values.front()) / median * 100.0) : 0.0;
    return median;
}

template <typename MemberFn>
double medianStatField(const std::vector<LatencyStats>& runs, MemberFn&& getter)
{
    std::vector<double> vals;
    vals.reserve(runs.size());
    for (const auto& r : runs)
    {
        vals.push_back(getter(r));
    }
    std::sort(vals.begin(), vals.end());
    return vals[vals.size() / 2];
}

LatencyRow aggregateLatencyRuns(const std::string& label,
                                const std::vector<LatencyStats>& runs)
{
    std::vector<double> p50s;
    p50s.reserve(runs.size());
    for (const auto& r : runs)
    {
        p50s.push_back(r.p50_ns);
    }

    double p50Spread = 0.0;
    const double medianP50 = medianAndSpread(p50s, p50Spread);

    LatencyStats agg;
    agg.mean_ns = medianStatField(runs, [](const LatencyStats& s) { return s.mean_ns; });
    agg.p50_ns = medianP50;
    agg.p90_ns = medianStatField(runs, [](const LatencyStats& s) { return s.p90_ns; });
    agg.p99_ns = medianStatField(runs, [](const LatencyStats& s) { return s.p99_ns; });
    agg.p999_ns = medianStatField(runs, [](const LatencyStats& s) { return s.p999_ns; });
    agg.min_ns = medianStatField(runs, [](const LatencyStats& s) { return s.min_ns; });
    agg.max_ns = medianStatField(runs, [](const LatencyStats& s) { return s.max_ns; });

    return {label, agg, p50Spread};
}

ThroughputResult makeThroughputResultFromRuns(const std::string& label,
                                              uint64_t items,
                                              std::size_t payloadBytes,
                                              const std::vector<uint64_t>& runCycles,
                                              const TscCalibration& cal)
{
    std::vector<double> nsPerOps;
    nsPerOps.reserve(runCycles.size());
    for (uint64_t c : runCycles)
    {
        const double elapsedNs = cycles_to_ns(c, cal.ns_per_cycle);
        nsPerOps.push_back((items > 0) ? (elapsedNs / static_cast<double>(items)) : 0.0);
    }

    double spreadPct = 0.0;
    const double medianNsPerOp = medianAndSpread(nsPerOps, spreadPct);
    const double opsPerSec = (medianNsPerOp > 0.0) ? (1e9 / medianNsPerOp) : 0.0;
    return {
        label,
        medianNsPerOp,
        opsPerSec / 1e6,
        opsPerSec * static_cast<double>(payloadBytes),
        spreadPct,
    };
}

template <typename PayloadT>
constexpr std::size_t latencySampleCount()
{
    return (sizeof(PayloadT) <= 256) ? 50000U : 20000U;
}

template <typename PayloadT>
constexpr uint64_t concurrentTransferCount()
{
    if constexpr (sizeof(PayloadT) <= 256)
    {
        return 250000ULL;
    }
    else if constexpr (sizeof(PayloadT) == 1024)
    {
        return 100000ULL;
    }
    else
    {
        return 50000ULL;
    }
}

template <typename PayloadT>
constexpr uint64_t singleThreadThroughputItems()
{
    if constexpr (sizeof(PayloadT) <= 256)
    {
        return 524288ULL;
    }
    else if constexpr (sizeof(PayloadT) == 1024)
    {
        return 262144ULL;
    }
    else
    {
        return 131072ULL;
    }
}

// ============================================================================
// 1. Ping-Pong Round-Trip Latency (One-Way = RTT / 2)
// ============================================================================

template <typename PayloadT>
LatencyRow benchPingPongOneWay(std::size_t numRuns, const TscCalibration& cal)
{
    const auto [coreA, coreB] = pick_distinct_cores();
    constexpr std::size_t kSamples = latencySampleCount<PayloadT>();
    constexpr std::size_t kWarmup = 2048;

    alignas(64) SPSCQueue<PayloadT> q1(64);
    alignas(64) SPSCQueue<PayloadT> q2(64);
    std::vector<uint32_t> rttCycles(kSamples, 0);
    std::vector<LatencyStats> runStats;
    runStats.reserve(numRuns);

    alignas(64) std::atomic<bool> threadBReady{false};

    std::thread threadB([&]() {
        pin_current_thread(coreB);
        elevate_benchmark_thread();
        threadBReady.store(true, std::memory_order_release);

        PayloadT msg{};
        const std::size_t totalHops = kWarmup + (numRuns * kSamples);
        for (std::size_t i = 0; i < totalHops; ++i)
        {
            while (!q1.try_pop(msg))
            {
            }
            while (!q2.try_push(msg))
            {
            }
        }
    });

    pin_current_thread(coreA);
    elevate_benchmark_thread();
    while (!threadBReady.load(std::memory_order_acquire))
    {
    }

    PayloadT outbound{};
    PayloadT reply{};
    for (std::size_t i = 1; i <= kWarmup; ++i)
    {
        outbound.seq = i;
        while (!q1.try_push(outbound))
        {
        }
        while (!q2.try_pop(reply))
        {
        }
        do_not_optimize(reply);
    }

    for (std::size_t r = 0; r < numRuns; ++r)
    {
        for (std::size_t i = 0; i < kSamples; ++i)
        {
            outbound.seq = i + 1;
            const uint64_t t0 = read_tsc_start();
            while (!q1.try_push(outbound))
            {
            }
            while (!q2.try_pop(reply))
            {
            }
            const uint64_t t1 = read_tsc_end();
            do_not_optimize(reply);
            rttCycles[i] =
                static_cast<uint32_t>(net_cycles(t0, t1, cal.timer_overhead_cycles));
        }
        runStats.push_back(compute_latency_stats(rttCycles, cal.ns_per_cycle * 0.5));
    }

    threadB.join();
    return aggregateLatencyRuns(formatPayloadName(sizeof(PayloadT)) + " (cap=64)",
                                runStats);
}

// ============================================================================
// 2. Sustained Peak Concurrent Throughput
// ============================================================================

template <typename PayloadT>
ThroughputResult benchConcurrentThroughput(uint32_t capacity,
                                           std::size_t numRuns,
                                           const TscCalibration& cal)
{
    constexpr uint64_t kWarmupItems = 4096;
    constexpr uint64_t kItems = concurrentTransferCount<PayloadT>();
    const auto [coreA, coreB] = pick_distinct_cores();

    SPSCQueue<PayloadT> queue(capacity);
    std::vector<uint64_t> runCycles;
    runCycles.reserve(numRuns);

    alignas(64) std::atomic<bool> consumerReady{false};
    alignas(64) std::atomic<uint64_t> runRequest{0};
    alignas(64) std::atomic<uint64_t> consumerPrepared{0};
    alignas(64) std::atomic<uint64_t> runDone{0};
    alignas(64) uint64_t endTsc{0};

    std::thread consumer([&]() {
        pin_current_thread(coreB);
        elevate_benchmark_thread();
        consumerReady.store(true, std::memory_order_release);

        PayloadT item{};
        for (uint64_t i = 0; i < kWarmupItems; ++i)
        {
            while (!queue.try_pop(item))
            {
            }
            do_not_optimize(item);
        }

        for (std::size_t r = 1; r <= numRuns; ++r)
        {
            while (runRequest.load(std::memory_order_acquire) != r)
            {
            }
            consumerPrepared.store(r, std::memory_order_release);

            for (uint64_t i = 0; i < kItems; ++i)
            {
                while (!queue.try_pop(item))
                {
                }
                do_not_optimize(item);
            }

            endTsc = read_tsc_end();
            runDone.store(r, std::memory_order_release);
        }
    });

    pin_current_thread(coreA);
    elevate_benchmark_thread();
    while (!consumerReady.load(std::memory_order_acquire))
    {
    }

    PayloadT item{};
    for (uint64_t i = 1; i <= kWarmupItems; ++i)
    {
        item.seq = i;
        while (!queue.try_push(item))
        {
        }
    }
    while (!queue.empty())
    {
    }

    for (std::size_t r = 1; r <= numRuns; ++r)
    {
        runRequest.store(r, std::memory_order_release);
        while (consumerPrepared.load(std::memory_order_acquire) != r)
        {
        }

        const uint64_t startTsc = read_tsc_start();
        for (uint64_t i = 1; i <= kItems; ++i)
        {
            item.seq = i;
            while (!queue.try_push(item))
            {
            }
        }
        while (runDone.load(std::memory_order_acquire) != r)
        {
        }
        runCycles.push_back(net_cycles(startTsc, endTsc));
    }

    consumer.join();

    const std::string label =
        formatPayloadName(sizeof(PayloadT)) + " / cap=" + std::to_string(capacity);
    return makeThroughputResultFromRuns(
        label, kItems, sizeof(PayloadT), runCycles, cal);
}

// ============================================================================
// 3. Uncontended Single-Thread Push / Pop
// ============================================================================

template <typename PayloadT>
ThroughputResult benchSingleThreadThroughput(uint32_t capacity,
                                             std::size_t numRuns,
                                             const TscCalibration& cal)
{
    constexpr uint64_t kTargetItems = singleThreadThroughputItems<PayloadT>();
    const uint64_t batches = std::max<uint64_t>(1, (kTargetItems + capacity - 1) / capacity);
    const uint64_t totalItems = batches * capacity;

    SPSCQueue<PayloadT> queue(capacity);
    PayloadT item{};
    PayloadT out{};

    const uint32_t warmCount = std::min<uint32_t>(capacity, 4096U);
    for (uint32_t i = 1; i <= warmCount; ++i)
    {
        item.seq = i;
        const bool pushed = queue.try_push(item);
        do_not_optimize(pushed);
    }
    for (uint32_t i = 0; i < warmCount; ++i)
    {
        const bool popped = queue.try_pop(out);
        do_not_optimize(popped);
        do_not_optimize(out);
    }

    std::vector<uint64_t> runCycles;
    runCycles.reserve(numRuns);
    for (std::size_t r = 0; r < numRuns; ++r)
    {
        const uint64_t t0 = read_tsc_start();
        for (uint64_t b = 0; b < batches; ++b)
        {
            for (uint32_t i = 1; i <= capacity; ++i)
            {
                item.seq = i;
                const bool pushed = queue.try_push(item);
                do_not_optimize(pushed);
            }
            for (uint32_t i = 0; i < capacity; ++i)
            {
                const bool popped = queue.try_pop(out);
                do_not_optimize(popped);
                do_not_optimize(out);
            }
        }
        const uint64_t t1 = read_tsc_end();
        runCycles.push_back(net_cycles(t0, t1, cal.timer_overhead_cycles));
    }

    const std::string label =
        formatPayloadName(sizeof(PayloadT)) + " / cap=" + std::to_string(capacity);
    return makeThroughputResultFromRuns(
        label, totalItems, sizeof(PayloadT), runCycles, cal);
}

template <typename PayloadT>
std::pair<LatencyRow, LatencyRow> benchSingleThreadIsolatedLatency(
    uint32_t capacity,
    std::size_t numRuns,
    const TscCalibration& cal)
{
    const std::size_t targetSamples = latencySampleCount<PayloadT>();
    const std::size_t batchesPerRound =
        (capacity <= 1024) ? std::max<std::size_t>(1, 1024 / capacity) : 1;
    const std::size_t roundSamples = batchesPerRound * capacity;
    const std::size_t numRounds =
        std::max<std::size_t>(1, (targetSamples + roundSamples - 1) / roundSamples);
    const std::size_t totalSamples = numRounds * roundSamples;

    SPSCQueue<PayloadT> queue(capacity);
    std::vector<uint32_t> roundPush(roundSamples, 0);
    std::vector<uint32_t> roundPop(roundSamples, 0);
    std::vector<uint32_t> allPush;
    std::vector<uint32_t> allPop;
    allPush.reserve(totalSamples);
    allPop.reserve(totalSamples);

    PayloadT item{};
    PayloadT out{};
    auto warmupQueue = [&]() {
        const uint32_t warmCount = std::min<uint32_t>(capacity, 1024U);
        for (uint32_t i = 1; i <= warmCount; ++i)
        {
            item.seq = i;
            const bool pushed = queue.try_push(item);
            do_not_optimize(pushed);
        }
        for (uint32_t i = 0; i < warmCount; ++i)
        {
            const bool popped = queue.try_pop(out);
            do_not_optimize(popped);
            do_not_optimize(out);
        }
    };

    std::vector<LatencyStats> pushRunStats;
    std::vector<LatencyStats> popRunStats;
    pushRunStats.reserve(numRuns);
    popRunStats.reserve(numRuns);

    warmupQueue();

    for (std::size_t run = 0; run < numRuns; ++run)
    {
        allPush.clear();
        allPop.clear();

        for (std::size_t r = 0; r < numRounds; ++r)
        {
            std::size_t base = 0;
            for (std::size_t b = 0; b < batchesPerRound; ++b)
            {
                for (uint32_t i = 0; i < capacity; ++i)
                {
                    item.seq = i + 1;
                    const uint64_t t0 = read_tsc_start();
                    const bool pushed = queue.try_push(item);
                    do_not_optimize(pushed);
                    const uint64_t t1 = read_tsc_end();
                    roundPush[base + i] = static_cast<uint32_t>(
                        net_cycles(t0, t1, cal.timer_overhead_cycles));
                }
                for (uint32_t i = 0; i < capacity; ++i)
                {
                    const uint64_t t0 = read_tsc_start();
                    const bool popped = queue.try_pop(out);
                    do_not_optimize(popped);
                    do_not_optimize(out);
                    const uint64_t t1 = read_tsc_end();
                    roundPop[base + i] = static_cast<uint32_t>(
                        net_cycles(t0, t1, cal.timer_overhead_cycles));
                }
                base += capacity;
            }

            allPush.insert(allPush.end(), roundPush.begin(), roundPush.end());
            allPop.insert(allPop.end(), roundPop.begin(), roundPop.end());
            if (r + 1 < numRounds)
            {
                warmupQueue();
            }
        }

        pushRunStats.push_back(compute_latency_stats(allPush, cal.ns_per_cycle));
        popRunStats.push_back(compute_latency_stats(allPop, cal.ns_per_cycle));
    }

    const std::string tag =
        formatPayloadName(sizeof(PayloadT)) + " / cap=" + std::to_string(capacity);
    return {
        aggregateLatencyRuns("push " + tag, pushRunStats),
        aggregateLatencyRuns("pop  " + tag, popRunStats),
    };
}

// ============================================================================
// 4. Empty / Full Boundary Behavior
// ============================================================================

template <typename PayloadT>
void benchBoundaryBehavior(std::size_t numRuns,
                           const TscCalibration& cal,
                           std::vector<ThroughputResult>& tpRows,
                           std::vector<LatencyRow>& latRows)
{
    constexpr uint64_t kThroughputOps = 2000000ULL;
    constexpr std::size_t kRoundSamples = 2048;
    constexpr std::size_t kRounds = 25;

    SPSCQueue<PayloadT> fullQueue(64);
    PayloadT item{};
    item.seq = 1;
    while (fullQueue.try_push(item))
    {
    }

    SPSCQueue<PayloadT> emptyQueue(64);
    PayloadT out{};
    const std::string pName = formatPayloadName(sizeof(PayloadT));

    // Throughput: failed try_push on full
    {
        for (int i = 0; i < 4096; ++i)
        {
            const bool pushed = fullQueue.try_push(item);
            do_not_optimize(pushed);
        }
        std::vector<uint64_t> runCycles;
        runCycles.reserve(numRuns);
        for (std::size_t r = 0; r < numRuns; ++r)
        {
            const uint64_t t0 = read_tsc_start();
            for (uint64_t i = 0; i < kThroughputOps; ++i)
            {
                const bool pushed = fullQueue.try_push(item);
                do_not_optimize(pushed);
            }
            const uint64_t t1 = read_tsc_end();
            runCycles.push_back(net_cycles(t0, t1, cal.timer_overhead_cycles));
        }
        tpRows.push_back(makeThroughputResultFromRuns(
            "full_push " + pName, kThroughputOps, sizeof(PayloadT), runCycles, cal));
    }

    // Throughput: failed try_pop on empty
    {
        for (int i = 0; i < 4096; ++i)
        {
            const bool popped = emptyQueue.try_pop(out);
            do_not_optimize(popped);
        }
        std::vector<uint64_t> runCycles;
        runCycles.reserve(numRuns);
        for (std::size_t r = 0; r < numRuns; ++r)
        {
            const uint64_t t0 = read_tsc_start();
            for (uint64_t i = 0; i < kThroughputOps; ++i)
            {
                const bool popped = emptyQueue.try_pop(out);
                do_not_optimize(popped);
            }
            const uint64_t t1 = read_tsc_end();
            runCycles.push_back(net_cycles(t0, t1, cal.timer_overhead_cycles));
        }
        tpRows.push_back(makeThroughputResultFromRuns(
            "empty_pop " + pName, kThroughputOps, sizeof(PayloadT), runCycles, cal));
    }

    // Isolated per-op latency across numRuns runs
    std::vector<uint32_t> roundFullPush(kRoundSamples, 0);
    std::vector<uint32_t> roundEmptyPop(kRoundSamples, 0);
    std::vector<uint32_t> allFullPush;
    std::vector<uint32_t> allEmptyPop;
    allFullPush.reserve(kRoundSamples * kRounds);
    allEmptyPop.reserve(kRoundSamples * kRounds);

    std::vector<LatencyStats> fullPushRuns;
    std::vector<LatencyStats> emptyPopRuns;
    fullPushRuns.reserve(numRuns);
    emptyPopRuns.reserve(numRuns);

    for (std::size_t run = 0; run < numRuns; ++run)
    {
        allFullPush.clear();
        allEmptyPop.clear();

        for (std::size_t r = 0; r < kRounds; ++r)
        {
            for (std::size_t i = 0; i < kRoundSamples; ++i)
            {
                const uint64_t t0 = read_tsc_start();
                const bool pushed = fullQueue.try_push(item);
                do_not_optimize(pushed);
                const uint64_t t1 = read_tsc_end();
                roundFullPush[i] =
                    static_cast<uint32_t>(net_cycles(t0, t1, cal.timer_overhead_cycles));
            }
            for (std::size_t i = 0; i < kRoundSamples; ++i)
            {
                const uint64_t t0 = read_tsc_start();
                const bool popped = emptyQueue.try_pop(out);
                do_not_optimize(popped);
                const uint64_t t1 = read_tsc_end();
                roundEmptyPop[i] =
                    static_cast<uint32_t>(net_cycles(t0, t1, cal.timer_overhead_cycles));
            }
            allFullPush.insert(allFullPush.end(), roundFullPush.begin(), roundFullPush.end());
            allEmptyPop.insert(allEmptyPop.end(), roundEmptyPop.begin(), roundEmptyPop.end());
        }

        fullPushRuns.push_back(compute_latency_stats(allFullPush, cal.ns_per_cycle));
        emptyPopRuns.push_back(compute_latency_stats(allEmptyPop, cal.ns_per_cycle));
    }

    latRows.push_back(aggregateLatencyRuns("full_push " + pName, fullPushRuns));
    latRows.push_back(aggregateLatencyRuns("empty_pop " + pName, emptyPopRuns));
}

LatencyRow benchEmptySpinContention(std::size_t numRuns, const TscCalibration& cal)
{
    const auto [coreA, coreB] = pick_distinct_cores();
    constexpr std::size_t kSamples = 10000;

    SPSCQueue<Payload<64>> queue(64);
    std::vector<uint32_t> pushCycles(kSamples, 0);
    std::vector<LatencyStats> runStats;
    runStats.reserve(numRuns);

    alignas(64) std::atomic<bool> consumerReady{false};
    alignas(64) std::atomic<bool> stop{false};

    std::thread spinningConsumer([&]() {
        pin_current_thread(coreB);
        elevate_benchmark_thread();
        consumerReady.store(true, std::memory_order_release);

        Payload<64> popped{};
        while (!stop.load(std::memory_order_relaxed))
        {
            if (queue.try_pop(popped))
            {
                do_not_optimize(popped);
            }
        }
    });

    pin_current_thread(coreA);
    elevate_benchmark_thread();
    while (!consumerReady.load(std::memory_order_acquire))
    {
    }

    Payload<64> item{};
    for (std::size_t run = 0; run < numRuns; ++run)
    {
        for (std::size_t i = 0; i < kSamples; ++i)
        {
            const uint64_t gapStart = read_tsc_start();
            while (read_tsc_end() - gapStart < 2000)
            {
            }

            item.seq = i + 1;
            const uint64_t t0 = read_tsc_start();
            while (!queue.try_push(item))
            {
            }
            const uint64_t t1 = read_tsc_end();
            pushCycles[i] =
                static_cast<uint32_t>(net_cycles(t0, t1, cal.timer_overhead_cycles));
        }
        runStats.push_back(compute_latency_stats(pushCycles, cal.ns_per_cycle));
    }

    stop.store(true, std::memory_order_release);
    spinningConsumer.join();

    return aggregateLatencyRuns("prod_push vs empty_spin (64B)", runStats);
}

template <typename Fn>
void forEachPayload(Fn&& fn)
{
    fn.template operator()<Payload<8>>();
    fn.template operator()<Payload<64>>();
    fn.template operator()<Payload<256>>();
    fn.template operator()<Payload<1024>>();
    fn.template operator()<Payload<4096>>();
}

bool shouldRun(const std::string& filter, const std::string& name)
{
    return filter.empty() || name.find(filter) != std::string::npos;
}

} // namespace

int main(int argc, char** argv)
{
    std::string filter;
    std::size_t numRuns = 5;
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg.rfind("--runs=", 0) == 0)
        {
            const unsigned long parsed = std::stoul(arg.substr(7));
            numRuns = std::max<std::size_t>(1, parsed);
        }
        else
        {
            filter = arg;
        }
    }

    const auto [coreA, coreB] = pick_distinct_cores();
    pin_current_thread(coreA);
    elevate_benchmark_thread();

    const TscCalibration& cal = get_tsc_calibration();

    std::cout << "SPSCQueue Standalone Benchmark Suite (runs=" << numRuns << ")\n"
              << "TSC Calibration: " << std::fixed << std::setprecision(4)
              << cal.ns_per_cycle << " ns/cycle (" << std::setprecision(2)
              << (1.0 / cal.ns_per_cycle) << " GHz), timer overhead="
              << cal.timer_overhead_cycles << " cycles, pinned cores=(" << coreA << ", "
              << coreB << ")\n";

    if (shouldRun(filter, "pingpong"))
    {
        printSectionHeader("1. Ping-Pong One-Way Latency (RTT / 2, median of " +
                           std::to_string(numRuns) + " runs)");
        std::vector<LatencyRow> rows;
        forEachPayload([&]<typename PayloadT>() {
            rows.push_back(benchPingPongOneWay<PayloadT>(numRuns, cal));
        });
        printLatencyTable(rows);
    }

    if (shouldRun(filter, "concurrent"))
    {
        printSectionHeader("2. Sustained Peak Concurrent Throughput (median of " +
                           std::to_string(numRuns) + " runs)");
        std::vector<ThroughputResult> rows;
        forEachPayload([&]<typename PayloadT>() {
            rows.push_back(benchConcurrentThroughput<PayloadT>(64, numRuns, cal));
            rows.push_back(benchConcurrentThroughput<PayloadT>(65536, numRuns, cal));
        });
        printThroughputTable(rows, /*showBandwidth=*/true);
    }

    if (shouldRun(filter, "single"))
    {
        printSectionHeader("3a. Uncontended Single-Thread Throughput (median of " +
                           std::to_string(numRuns) + " runs)");
        std::vector<ThroughputResult> tpRows;
        forEachPayload([&]<typename PayloadT>() {
            tpRows.push_back(benchSingleThreadThroughput<PayloadT>(64, numRuns, cal));
            tpRows.push_back(benchSingleThreadThroughput<PayloadT>(65536, numRuns, cal));
        });
        printThroughputTable(tpRows, /*showBandwidth=*/true);

        printSectionHeader("3b. Uncontended Single-Thread Isolated Op Latency (median of " +
                           std::to_string(numRuns) + " runs)");
        std::vector<LatencyRow> latRows;
        forEachPayload([&]<typename PayloadT>() {
            auto pair64 = benchSingleThreadIsolatedLatency<PayloadT>(64, numRuns, cal);
            latRows.push_back(pair64.first);
            latRows.push_back(pair64.second);
            auto pair65k = benchSingleThreadIsolatedLatency<PayloadT>(65536, numRuns, cal);
            latRows.push_back(pair65k.first);
            latRows.push_back(pair65k.second);
        });
        printLatencyTable(latRows);
    }

    if (shouldRun(filter, "boundary"))
    {
        printSectionHeader("4a. Empty / Full Boundary Throughput (median of " +
                           std::to_string(numRuns) + " runs)");
        std::vector<ThroughputResult> tpRows;
        std::vector<LatencyRow> latRows;
        forEachPayload([&]<typename PayloadT>() {
            benchBoundaryBehavior<PayloadT>(numRuns, cal, tpRows, latRows);
        });
        printThroughputTable(tpRows, /*showBandwidth=*/false);

        printSectionHeader("4b. Empty / Full Boundary Latency & Empty-Spin Contention (median of " +
                           std::to_string(numRuns) + " runs)");
        latRows.push_back(benchEmptySpinContention(numRuns, cal));
        printLatencyTable(latRows);
    }

    return 0;
}
