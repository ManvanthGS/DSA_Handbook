#pragma once

/**
 * @file tsc_timer.hpp
 * @brief Reusable low-overhead RDTSC timing and latency percentile utilities.
 *
 * Provides serialized x86 RDTSC/RDTSCP cycle sampling (with steady_clock fallback
 * on non-x86 targets), one-time frequency and empty-read overhead calibration,
 * and percentile summary statistics (mean, p50, p90, p99, p99.9, min, max).
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#define DSA_BENCH_HAS_X86_TSC 1
#ifdef _MSC_VER
#include <intrin.h>
#else
#include <x86intrin.h>
#endif
#else
#define DSA_BENCH_HAS_X86_TSC 0
#endif

namespace dsa_handbook::bench
{

/**
 * @brief Reads a serialized start timestamp (TSC cycles on x86, ns on fallback).
 */
inline uint64_t read_tsc_start()
{
#if DSA_BENCH_HAS_X86_TSC
    _mm_lfence();
    const uint64_t tsc = __rdtsc();
    _mm_lfence();
    return tsc;
#else
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
#endif
}

/**
 * @brief Reads a serialized end timestamp (RDTSCP + LFENCE on x86, ns on fallback).
 */
inline uint64_t read_tsc_end()
{
#if DSA_BENCH_HAS_X86_TSC
    unsigned int aux = 0;
    const uint64_t tsc = __rdtscp(&aux);
    _mm_lfence();
    return tsc;
#else
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
#endif
}

/**
 * @brief Calibration parameters converting raw TSC cycles into nanoseconds.
 */
struct TscCalibration
{
    double ns_per_cycle{1.0};
    uint64_t timer_overhead_cycles{0};
};

/**
 * @brief Performs one-time TSC frequency and empty-read overhead calibration.
 */
inline const TscCalibration& get_tsc_calibration()
{
    static const TscCalibration kCalibration = []() {
        using Clock = std::chrono::steady_clock;

        const auto wallStart = Clock::now();
        const uint64_t tscStart = read_tsc_start();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const uint64_t tscEnd = read_tsc_end();
        const auto wallEnd = Clock::now();

        const double elapsedNs =
            static_cast<double>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(wallEnd - wallStart)
                    .count());
        const double elapsedCycles =
            (tscEnd > tscStart) ? static_cast<double>(tscEnd - tscStart) : 0.0;

        // Ramp core out of post-sleep idle P-state before measuring empty timer overhead.
        const auto rampUntil = Clock::now() + std::chrono::milliseconds(10);
        uint64_t sink = 0;
        while (Clock::now() < rampUntil)
        {
            sink ^= read_tsc_end();
        }
        if (sink == 1)
        {
            std::atomic_signal_fence(std::memory_order_seq_cst);
        }

        constexpr std::size_t kOverheadSamples = 20000;
        std::vector<uint64_t> overheads(kOverheadSamples, 0);
        for (std::size_t i = 0; i < kOverheadSamples; ++i)
        {
            const uint64_t t0 = read_tsc_start();
            const uint64_t t1 = read_tsc_end();
            overheads[i] = (t1 > t0) ? (t1 - t0) : 0;
        }
        std::sort(overheads.begin(), overheads.end());

        TscCalibration cal;
        cal.ns_per_cycle = (elapsedCycles > 0.0) ? (elapsedNs / elapsedCycles) : 1.0;
        cal.timer_overhead_cycles = overheads[kOverheadSamples / 2];
        return cal;
    }();
    return kCalibration;
}

/**
 * @brief Computes elapsed cycles between t0 and t1 minus timer overhead (clamped at 0).
 */
inline uint64_t net_cycles(uint64_t t0, uint64_t t1, uint64_t overhead = 0)
{
    const uint64_t delta = (t1 > t0) ? (t1 - t0) : 0;
    return (delta > overhead) ? (delta - overhead) : 0;
}

/**
 * @brief Converts cycle count to nanoseconds using calibrated scale factor.
 */
inline double cycles_to_ns(uint64_t cycles, double ns_per_cycle)
{
    return static_cast<double>(cycles) * ns_per_cycle;
}

/**
 * @brief Summary latency distribution in nanoseconds.
 */
struct LatencyStats
{
    double mean_ns{0.0};
    double p50_ns{0.0};
    double p90_ns{0.0};
    double p99_ns{0.0};
    double p999_ns{0.0};
    double min_ns{0.0};
    double max_ns{0.0};
};

/**
 * @brief Linear-interpolated percentile over an already-sorted sample vector.
 */
template <typename SampleT>
inline double percentile_from_sorted(const std::vector<SampleT>& sorted,
                                     double percentile)
{
    if (sorted.empty())
    {
        return 0.0;
    }
    const double index = percentile * static_cast<double>(sorted.size() - 1);
    const auto lower = static_cast<std::size_t>(std::floor(index));
    const auto upper = static_cast<std::size_t>(std::ceil(index));
    const double weight = index - static_cast<double>(lower);
    return static_cast<double>(sorted[lower]) * (1.0 - weight) +
           static_cast<double>(sorted[upper]) * weight;
}

/**
 * @brief Sorts raw cycle samples in-place and computes latency summary statistics in ns.
 */
template <typename SampleT>
inline LatencyStats compute_latency_stats(std::vector<SampleT>& samples_cycles,
                                          double ns_per_cycle)
{
    LatencyStats stats;
    if (samples_cycles.empty())
    {
        return stats;
    }

    const double sumCycles =
        std::accumulate(samples_cycles.begin(), samples_cycles.end(), 0.0);
    stats.mean_ns =
        (sumCycles / static_cast<double>(samples_cycles.size())) * ns_per_cycle;

    std::sort(samples_cycles.begin(), samples_cycles.end());
    stats.min_ns = cycles_to_ns(static_cast<uint64_t>(samples_cycles.front()), ns_per_cycle);
    stats.p50_ns = percentile_from_sorted(samples_cycles, 0.50) * ns_per_cycle;
    stats.p90_ns = percentile_from_sorted(samples_cycles, 0.90) * ns_per_cycle;
    stats.p99_ns = percentile_from_sorted(samples_cycles, 0.99) * ns_per_cycle;
    stats.p999_ns = percentile_from_sorted(samples_cycles, 0.999) * ns_per_cycle;
    stats.max_ns = cycles_to_ns(static_cast<uint64_t>(samples_cycles.back()), ns_per_cycle);
    return stats;
}

/**
 * @brief Pins the calling thread to a specific logical CPU index.
 * @return true if thread affinity was applied, false otherwise.
 */
inline bool pin_current_thread(unsigned logical_cpu_index)
{
#ifdef _WIN32
    if (logical_cpu_index >= 64)
    {
        return false;
    }
    const DWORD_PTR mask = static_cast<DWORD_PTR>(1) << logical_cpu_index;
    return SetThreadAffinityMask(GetCurrentThread(), mask) != 0;
#elif defined(__linux__)
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(logical_cpu_index, &cpuset);
    return pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset) == 0;
#else
    (void)logical_cpu_index;
    return false;
#endif
}

/**
 * @brief Selects two distinct logical CPUs, preferring separate physical cores when SMT is present.
 */
inline std::pair<unsigned, unsigned> pick_distinct_cores()
{
    const unsigned hw = std::thread::hardware_concurrency();
    if (hw >= 6)
    {
        return {2U, 4U};
    }
    if (hw >= 4)
    {
        return {0U, 2U};
    }
    if (hw >= 2)
    {
        return {0U, 1U};
    }
    return {0U, 0U};
}

/**
 * @brief Best-effort elevation of current thread priority to reduce OS preemption noise.
 */
inline bool elevate_benchmark_thread()
{
#ifdef _WIN32
    return SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST) != 0;
#else
    return false;
#endif
}

/**
 * @brief Compiler barrier preventing dead-code elimination of benchmark results.
 */
template <typename T>
inline void do_not_optimize(T const& value)
{
#if defined(__clang__) || defined(__GNUC__)
    asm volatile("" : : "r,m"(value));
#else
    volatile T sink = value;
    (void)sink;
#endif
}

} // namespace dsa_handbook::bench
