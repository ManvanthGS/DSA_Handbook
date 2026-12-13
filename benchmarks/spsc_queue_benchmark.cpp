/**
 * @file spsc_queue_benchmark.cpp
 * @brief Lightweight standalone benchmark harness for SPSCQueue.
 *
 * Scenarios covered:
 * 1. Ping-Pong Round-Trip Latency (RTT / 2 for one-way core-to-core latency)
 * 2. Sustained Peak Concurrent Throughput (M items/s and GiB/s)
 * 3. Uncontended Single-Thread Push / Pop (throughput and isolated per-op latency)
 * 4. Empty / Full Boundary Behavior (failed try_push/try_pop + empty-spin contention)
 *
 * Swept parameters:
 * - Payload sizes: 8B, 64B, 256B, 1KB (1024B), 4KB (4096B)
 * - Capacities:    64 (L1-sized, high contention) and 65536 (L2/L3-sized)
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
};

struct LatencyRow
{
    std::string label;
    LatencyStats stats;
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
              << "ns/op" << std::setw(14) << "M ops/s";
    if (showBandwidth)
    {
        std::cout << std::setw(15) << "Bandwidth";
    }
    std::cout << "\n" << std::string(showBandwidth ? 67 : 52, '-') << "\n";

    std::cout << std::fixed << std::setprecision(2);
    for (const auto& r : rows)
    {
        std::cout << std::left << std::setw(26) << r.label << std::right << std::setw(12)
                  << r.nsPerOp << std::setw(14) << r.mOpsPerSec;
        if (showBandwidth)
        {
            std::cout << std::setw(15) << formatBytesPerSec(r.bytesPerSec);
        }
        std::cout << "\n";
    }
}

void printLatencyTable(const std::vector<LatencyRow>& rows)
{
    std::cout << std::left << std::setw(30) << "Case" << std::right << std::setw(12)
              << "mean (ns)" << std::setw(12) << "p50 (ns)" << std::setw(12)
              << "p99 (ns)" << std::setw(12) << "p99.9 (ns)" << std::setw(13)
              << "max (ns)" << "\n"
              << std::string(91, '-') << "\n";

    std::cout << std::fixed << std::setprecision(2);
    for (const auto& r : rows)
    {
        std::cout << std::left << std::setw(30) << r.label << std::right << std::setw(12)
                  << r.stats.mean_ns << std::setw(12) << r.stats.p50_ns << std::setw(12)
                  << r.stats.p99_ns << std::setw(12) << r.stats.p999_ns << std::setw(13)
                  << r.stats.max_ns << "\n";
    }
}

template <typename TrialFn>
uint64_t medianCycleTrials(std::size_t trials, TrialFn&& fn)
{
    std::vector<uint64_t> results(trials, 0);
    for (std::size_t i = 0; i < trials; ++i)
    {
        results[i] = fn();
    }
    std::sort(results.begin(), results.end());
    return results[trials / 2];
}

ThroughputResult makeThroughputResult(const std::string& label,
                                      uint64_t items,
                                      std::size_t payloadBytes,
                                      uint64_t elapsedCycles,
                                      const TscCalibration& cal)
{
    const double elapsedNs = cycles_to_ns(elapsedCycles, cal.ns_per_cycle);
    const double elapsedSec = elapsedNs * 1e-9;
    const double opsPerSec =
        (elapsedSec > 0.0) ? (static_cast<double>(items) / elapsedSec) : 0.0;
    return {
        label,
        (items > 0) ? (elapsedNs / static_cast<double>(items)) : 0.0,
        opsPerSec / 1e6,
        opsPerSec * static_cast<double>(payloadBytes),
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
LatencyRow benchPingPongOneWay(const TscCalibration& cal)
{
    const auto [coreA, coreB] = pick_distinct_cores();
    constexpr std::size_t kSamples = latencySampleCount<PayloadT>();
    constexpr std::size_t kWarmup = 2048;

    alignas(64) SPSCQueue<PayloadT> q1(64);
    alignas(64) SPSCQueue<PayloadT> q2(64);
    std::vector<uint32_t> rttCycles(kSamples, 0);
    alignas(64) std::atomic<bool> threadBReady{false};

    std::thread threadB([&]() {
        pin_current_thread(coreB);
        threadBReady.store(true, std::memory_order_release);

        PayloadT msg{};
        for (std::size_t i = 0; i < kWarmup + kSamples; ++i)
        {
            while ((msg = q1.try_pop()).seq == 0)
            {
            }
            while (!q2.try_push(msg))
            {
            }
        }
    });

    pin_current_thread(coreA);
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
        while ((reply = q2.try_pop()).seq == 0)
        {
        }
        do_not_optimize(reply);
    }

    for (std::size_t i = 0; i < kSamples; ++i)
    {
        outbound.seq = i + 1;
        const uint64_t t0 = read_tsc_start();
        while (!q1.try_push(outbound))
        {
        }
        while ((reply = q2.try_pop()).seq == 0)
        {
        }
        const uint64_t t1 = read_tsc_end();
        do_not_optimize(reply);
        rttCycles[i] =
            static_cast<uint32_t>(net_cycles(t0, t1, cal.timer_overhead_cycles));
    }

    threadB.join();

    return {
        formatPayloadName(sizeof(PayloadT)) + " (cap=64)",
        compute_latency_stats(rttCycles, cal.ns_per_cycle * 0.5),
    };
}

// ============================================================================
// 2. Sustained Peak Concurrent Throughput
// ============================================================================

template <typename PayloadT>
ThroughputResult benchConcurrentThroughput(uint32_t capacity, const TscCalibration& cal)
{
    constexpr std::size_t kTrials = 5;
    constexpr uint64_t kWarmupItems = 4096;
    constexpr uint64_t kItems = concurrentTransferCount<PayloadT>();
    const auto [coreA, coreB] = pick_distinct_cores();

    const uint64_t medianCycles = medianCycleTrials(kTrials, [&]() {
        SPSCQueue<PayloadT> queue(capacity);
        alignas(64) std::atomic<bool> consumerReady{false};
        alignas(64) std::atomic<bool> warmupDone{false};
        alignas(64) std::atomic<bool> consumerWaitingForStream{false};
        alignas(64) std::atomic<bool> streamDone{false};
        alignas(64) uint64_t endTsc{0};

        std::thread consumer([&]() {
            pin_current_thread(coreB);
            consumerReady.store(true, std::memory_order_release);

            PayloadT item{};
            for (uint64_t i = 0; i < kWarmupItems; ++i)
            {
                while ((item = queue.try_pop()).seq == 0)
                {
                }
                do_not_optimize(item);
            }

            warmupDone.store(true, std::memory_order_release);
            consumerWaitingForStream.store(true, std::memory_order_release);

            for (uint64_t i = 0; i < kItems; ++i)
            {
                while ((item = queue.try_pop()).seq == 0)
                {
                }
                do_not_optimize(item);
            }

            endTsc = read_tsc_end();
            streamDone.store(true, std::memory_order_release);
        });

        pin_current_thread(coreA);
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
        while (!warmupDone.load(std::memory_order_acquire))
        {
        }
        while (!consumerWaitingForStream.load(std::memory_order_acquire))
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
        while (!streamDone.load(std::memory_order_acquire))
        {
        }

        consumer.join();
        return net_cycles(startTsc, endTsc);
    });

    const std::string label =
        formatPayloadName(sizeof(PayloadT)) + " / cap=" + std::to_string(capacity);
    return makeThroughputResult(label, kItems, sizeof(PayloadT), medianCycles, cal);
}

// ============================================================================
// 3. Uncontended Single-Thread Push / Pop
// ============================================================================

template <typename PayloadT>
ThroughputResult benchSingleThreadThroughput(uint32_t capacity, const TscCalibration& cal)
{
    constexpr std::size_t kTrials = 5;
    constexpr uint64_t kTargetItems = singleThreadThroughputItems<PayloadT>();
    const uint64_t batches = std::max<uint64_t>(1, (kTargetItems + capacity - 1) / capacity);
    const uint64_t totalItems = batches * capacity;

    SPSCQueue<PayloadT> queue(capacity);
    PayloadT item{};

    const uint32_t warmCount = std::min<uint32_t>(capacity, 4096U);
    for (uint32_t i = 1; i <= warmCount; ++i)
    {
        item.seq = i;
        do_not_optimize(queue.try_push(item));
    }
    for (uint32_t i = 0; i < warmCount; ++i)
    {
        do_not_optimize(queue.try_pop());
    }

    const uint64_t medianCycles = medianCycleTrials(kTrials, [&]() {
        const uint64_t t0 = read_tsc_start();
        for (uint64_t b = 0; b < batches; ++b)
        {
            for (uint32_t i = 1; i <= capacity; ++i)
            {
                item.seq = i;
                do_not_optimize(queue.try_push(item));
            }
            for (uint32_t i = 0; i < capacity; ++i)
            {
                do_not_optimize(queue.try_pop());
            }
        }
        const uint64_t t1 = read_tsc_end();
        return net_cycles(t0, t1, cal.timer_overhead_cycles);
    });

    const std::string label =
        formatPayloadName(sizeof(PayloadT)) + " / cap=" + std::to_string(capacity);
    return makeThroughputResult(label, totalItems, sizeof(PayloadT), medianCycles, cal);
}

template <typename PayloadT>
std::pair<LatencyRow, LatencyRow> benchSingleThreadIsolatedLatency(
    uint32_t capacity,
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
    auto warmupQueue = [&]() {
        const uint32_t warmCount = std::min<uint32_t>(capacity, 1024U);
        for (uint32_t i = 1; i <= warmCount; ++i)
        {
            item.seq = i;
            do_not_optimize(queue.try_push(item));
        }
        for (uint32_t i = 0; i < warmCount; ++i)
        {
            do_not_optimize(queue.try_pop());
        }
    };

    warmupQueue();

    for (std::size_t r = 0; r < numRounds; ++r)
    {
        std::size_t base = 0;
        for (std::size_t b = 0; b < batchesPerRound; ++b)
        {
            for (uint32_t i = 0; i < capacity; ++i)
            {
                item.seq = i + 1;
                const uint64_t t0 = read_tsc_start();
                do_not_optimize(queue.try_push(item));
                const uint64_t t1 = read_tsc_end();
                roundPush[base + i] =
                    static_cast<uint32_t>(net_cycles(t0, t1, cal.timer_overhead_cycles));
            }
            for (uint32_t i = 0; i < capacity; ++i)
            {
                const uint64_t t0 = read_tsc_start();
                do_not_optimize(queue.try_pop());
                const uint64_t t1 = read_tsc_end();
                roundPop[base + i] =
                    static_cast<uint32_t>(net_cycles(t0, t1, cal.timer_overhead_cycles));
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

    const std::string tag =
        formatPayloadName(sizeof(PayloadT)) + " / cap=" + std::to_string(capacity);
    return {
        {"push " + tag, compute_latency_stats(allPush, cal.ns_per_cycle)},
        {"pop  " + tag, compute_latency_stats(allPop, cal.ns_per_cycle)},
    };
}

// ============================================================================
// 4. Empty / Full Boundary Behavior
// ============================================================================

template <typename PayloadT>
void benchBoundaryBehavior(const TscCalibration& cal,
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
    const std::string pName = formatPayloadName(sizeof(PayloadT));

    // Throughput: failed try_push on full (median of 5 trials)
    {
        for (int i = 0; i < 4096; ++i)
        {
            do_not_optimize(fullQueue.try_push(item));
        }
        const uint64_t medianCycles = medianCycleTrials(5, [&]() {
            const uint64_t t0 = read_tsc_start();
            for (uint64_t i = 0; i < kThroughputOps; ++i)
            {
                do_not_optimize(fullQueue.try_push(item));
            }
            const uint64_t t1 = read_tsc_end();
            return net_cycles(t0, t1, cal.timer_overhead_cycles);
        });
        tpRows.push_back(makeThroughputResult(
            "full_push " + pName, kThroughputOps, sizeof(PayloadT), medianCycles, cal));
    }

    // Throughput: failed try_pop on empty (median of 5 trials)
    {
        for (int i = 0; i < 4096; ++i)
        {
            do_not_optimize(emptyQueue.try_pop());
        }
        const uint64_t medianCycles = medianCycleTrials(5, [&]() {
            const uint64_t t0 = read_tsc_start();
            for (uint64_t i = 0; i < kThroughputOps; ++i)
            {
                do_not_optimize(emptyQueue.try_pop());
            }
            const uint64_t t1 = read_tsc_end();
            return net_cycles(t0, t1, cal.timer_overhead_cycles);
        });
        tpRows.push_back(makeThroughputResult(
            "empty_pop " + pName, kThroughputOps, sizeof(PayloadT), medianCycles, cal));
    }

    // Isolated per-op latency of failed push & pop
    std::vector<uint32_t> roundFullPush(kRoundSamples, 0);
    std::vector<uint32_t> roundEmptyPop(kRoundSamples, 0);
    std::vector<uint32_t> allFullPush;
    std::vector<uint32_t> allEmptyPop;
    allFullPush.reserve(kRoundSamples * kRounds);
    allEmptyPop.reserve(kRoundSamples * kRounds);

    for (std::size_t r = 0; r < kRounds; ++r)
    {
        for (std::size_t i = 0; i < kRoundSamples; ++i)
        {
            const uint64_t t0 = read_tsc_start();
            do_not_optimize(fullQueue.try_push(item));
            const uint64_t t1 = read_tsc_end();
            roundFullPush[i] =
                static_cast<uint32_t>(net_cycles(t0, t1, cal.timer_overhead_cycles));
        }
        for (std::size_t i = 0; i < kRoundSamples; ++i)
        {
            const uint64_t t0 = read_tsc_start();
            do_not_optimize(emptyQueue.try_pop());
            const uint64_t t1 = read_tsc_end();
            roundEmptyPop[i] =
                static_cast<uint32_t>(net_cycles(t0, t1, cal.timer_overhead_cycles));
        }
        allFullPush.insert(allFullPush.end(), roundFullPush.begin(), roundFullPush.end());
        allEmptyPop.insert(allEmptyPop.end(), roundEmptyPop.begin(), roundEmptyPop.end());
    }

    latRows.push_back({"full_push " + pName, compute_latency_stats(allFullPush, cal.ns_per_cycle)});
    latRows.push_back({"empty_pop " + pName, compute_latency_stats(allEmptyPop, cal.ns_per_cycle)});
}

LatencyRow benchEmptySpinContention(const TscCalibration& cal)
{
    const auto [coreA, coreB] = pick_distinct_cores();
    constexpr std::size_t kSamples = 10000;

    SPSCQueue<Payload<64>> queue(64);
    std::vector<uint32_t> pushCycles(kSamples, 0);
    alignas(64) std::atomic<bool> consumerReady{false};
    alignas(64) std::atomic<bool> stop{false};

    std::thread spinningConsumer([&]() {
        pin_current_thread(coreB);
        consumerReady.store(true, std::memory_order_release);

        while (!stop.load(std::memory_order_relaxed))
        {
            do_not_optimize(queue.try_pop());
        }
    });

    pin_current_thread(coreA);
    while (!consumerReady.load(std::memory_order_acquire))
    {
    }

    Payload<64> item{};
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

    stop.store(true, std::memory_order_release);
    spinningConsumer.join();

    return {
        "prod_push vs empty_spin (64B)",
        compute_latency_stats(pushCycles, cal.ns_per_cycle),
    };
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
    const std::string filter = (argc > 1) ? argv[1] : "";
    const TscCalibration& cal = get_tsc_calibration();
    const auto [coreA, coreB] = pick_distinct_cores();

    std::cout << "SPSCQueue Standalone Benchmark Suite\n"
              << "TSC Calibration: " << std::fixed << std::setprecision(4)
              << cal.ns_per_cycle << " ns/cycle (" << std::setprecision(2)
              << (1.0 / cal.ns_per_cycle) << " GHz), timer overhead="
              << cal.timer_overhead_cycles << " cycles, pinned cores=(" << coreA << ", "
              << coreB << ")\n";

    if (shouldRun(filter, "pingpong"))
    {
        printSectionHeader("1. Ping-Pong One-Way Latency (RTT / 2)");
        std::vector<LatencyRow> rows;
        forEachPayload([&]<typename PayloadT>() {
            rows.push_back(benchPingPongOneWay<PayloadT>(cal));
        });
        printLatencyTable(rows);
    }

    if (shouldRun(filter, "concurrent"))
    {
        printSectionHeader("2. Sustained Peak Concurrent Throughput");
        std::vector<ThroughputResult> rows;
        forEachPayload([&]<typename PayloadT>() {
            rows.push_back(benchConcurrentThroughput<PayloadT>(64, cal));
            rows.push_back(benchConcurrentThroughput<PayloadT>(65536, cal));
        });
        printThroughputTable(rows, /*showBandwidth=*/true);
    }

    if (shouldRun(filter, "single"))
    {
        printSectionHeader("3a. Uncontended Single-Thread Throughput");
        std::vector<ThroughputResult> tpRows;
        forEachPayload([&]<typename PayloadT>() {
            tpRows.push_back(benchSingleThreadThroughput<PayloadT>(64, cal));
            tpRows.push_back(benchSingleThreadThroughput<PayloadT>(65536, cal));
        });
        printThroughputTable(tpRows, /*showBandwidth=*/true);

        printSectionHeader("3b. Uncontended Single-Thread Isolated Op Latency");
        std::vector<LatencyRow> latRows;
        forEachPayload([&]<typename PayloadT>() {
            auto pair64 = benchSingleThreadIsolatedLatency<PayloadT>(64, cal);
            latRows.push_back(pair64.first);
            latRows.push_back(pair64.second);
            auto pair65k = benchSingleThreadIsolatedLatency<PayloadT>(65536, cal);
            latRows.push_back(pair65k.first);
            latRows.push_back(pair65k.second);
        });
        printLatencyTable(latRows);
    }

    if (shouldRun(filter, "boundary"))
    {
        printSectionHeader("4a. Empty / Full Boundary Throughput");
        std::vector<ThroughputResult> tpRows;
        std::vector<LatencyRow> latRows;
        forEachPayload([&]<typename PayloadT>() {
            benchBoundaryBehavior<PayloadT>(cal, tpRows, latRows);
        });
        printThroughputTable(tpRows, /*showBandwidth=*/false);

        printSectionHeader("4b. Empty / Full Boundary Latency & Empty-Spin Contention");
        latRows.push_back(benchEmptySpinContention(cal));
        printLatencyTable(latRows);
    }

    return 0;
}
