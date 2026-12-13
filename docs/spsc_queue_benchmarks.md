# SPSCQueue Benchmark Log

Live performance tracking document for [`SPSCQueue`](../include/data_structures/queue/spsc_queue.hpp) using [`spsc_queue_benchmark.cpp`](../benchmarks/spsc_queue_benchmark.cpp) and [`tsc_timer.hpp`](../benchmarks/tsc_timer.hpp).

## Benchmark Design & Diagnostic Coverage

Together, the 4 scenarios and 2 parameter sweeps cover every operating regime of an SPSC ring buffer (unloaded latency, peak streaming, single-core baseline, and boundary/polling contention) so optimizations can be traced to specific algorithmic or hardware bottlenecks:

- **1. Ping-Pong One-Way Latency (`RTT / 2`):** Measures unloaded, 1-in-flight core-to-core transit latency (`mean`, `p50`, `p99`, `p99.9`, `max`). Exposes memory-barrier cost and inter-core cache-line handoff latency without batch pipelining hiding it.
- **2. Sustained Peak Concurrent Throughput:** Measures steady-state streaming (`M ops/s`, `GiB/s`) across two pinned cores. Exposes cross-core coherence traffic, uncached peer-index polling, and buffer saturation.
- **3. Uncontended Single-Thread (Throughput + Isolated Latency):** Measures `try_push`/`try_pop` on one core with zero coherence traffic. Isolates raw instruction/fence/modulo cost and establishes the single-core ceiling to separate code cost from multi-core contention.
- **4. Empty / Full Boundary & Empty-Spin Contention:** Measures rejected `try_push` (full) / `try_pop` (empty) calls and producer latency while a consumer spins on `empty()`. Exposes wasted work on failure paths (e.g., unnecessary copies/zeroing) and passive-polling false sharing that stalls the producer.
- **Sweeps (`8B`–`4KB` payloads × `64` / `65536` slots):** Payload scaling pinpoints the crossover from synchronization-bound (`8B`–`64B`) to `memcpy`/bandwidth-bound (`256B`–`4KB`); capacity scaling contrasts L1-resident frequent wrap-around/backpressure (`64`) against L2/L3/DRAM-resident burst smoothing (`65536`).

## Environment & Reproduction

- **Build:** `cmake --preset ninja-release && cmake --build --preset build-release --target dsa_benchmarks` (GCC 15.2.0, `-O3 -DNDEBUG`, C++20)
- **Hardware:** 8 logical CPUs @ `2.30 GHz` base (`0.4340 ns/cycle`, 28-cycle hot timer overhead), `32 KiB` L1D (`x4`), `256 KiB` L2 (`x4`), `8192 KiB` L3 (`x1`)
- **Affinity & Priority:** Pinned to physical cores `(2, 4)` (avoiding Core 0 interrupts and SMT siblings) with `THREAD_PRIORITY_HIGHEST`
- **Sampling:** **Median of 5 runs** per case (`--runs=5`) plus run-to-run `spread` (`(max - min) / median × 100%`)
- **Run:** `.\build\ninja-release\benchmarks\dsa_benchmarks.exe --runs=5`

> [!NOTE]
> **Measurement variance:** Readings can still shift ~10–40% across runs due to dynamic CPU Turbo Boost vs. fixed-rate `2.30 GHz` `RDTSC`, L3->DRAM spillover & OS page-placement noise on `cap=65536` (`16–256 MiB`) rings, and `0.43 ns` (1-cycle) quantization amplifying relative `spread` on `< 3 ns` boundary ops.

---

## Iteration Summary

| Iteration | Optimization | Ping-Pong 64B `p50` | Concurrent 8B (`cap=65536`) | Concurrent 64B (`cap=65536`) | Empty-Spin Push 64B (`p50` / `p99`) | 4KB Boundary `full_push` / `empty_pop` |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: |
| **0 (Baseline)** | `seq_cst` atomics, `% capacity`, shared cache line, by-value `T` | `130.64 ns` | `9.77 M/s` (`102.38 ns`) | `9.04 M/s` (`110.58 ns`) | `62.50 ns` / `74.65 ns` | `73.12 ns` / `61.49 ns` |
| **1** | `alignas(64)` on `front`/`rear`, `try_push(T&)`, `bool try_pop(T&)` | `138.46 ns` (`+6%`) | `10.72 M/s` (`93.32 ns`, `+10%`) | `10.74 M/s` (`93.12 ns`, `+19%`) | `95.49 ns` / `167.54 ns` | `3.39 ns` (`21.6×`) / `1.21 ns` (`50.8×`) |

---

## Iteration 0 — Baseline (Median of 5 Runs)

### 1. Ping-Pong One-Way Latency (`RTT / 2`, `cap=64`)

| Payload | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `8B` | 143.25 | 137.15 | 171.88 | 2333.09 | 12928.15 | 9.81% |
| `64B` | 134.84 | 130.64 | 164.06 | 354.61 | 9757.09 | 6.31% |
| `256B` | 161.34 | 154.08 | 203.56 | 739.16 | 13199.85 | 5.35% |
| `1KB` | 310.09 | 297.75 | 353.31 | 3007.18 | 12638.21 | 1.17% |
| `4KB` | 790.27 | 773.45 | 929.71 | 3716.68 | 20549.35 | 2.41% |

### 2. Sustained Peak Concurrent Throughput

| Case | `ns/op` | `M ops/s` | Bandwidth | `spread` |
| :--- | :---: | :---: | :---: | :---: |
| `8B / cap=64` | 103.31 | 9.68 | 73.85 MiB/s | 6.54% |
| `8B / cap=65536` | 102.38 | 9.77 | 74.52 MiB/s | 1.47% |
| `64B / cap=64` | 109.74 | 9.11 | 556.16 MiB/s | 1.98% |
| `64B / cap=65536` | 110.58 | 9.04 | 551.95 MiB/s | 8.26% |
| `256B / cap=64` | 116.14 | 8.61 | 2.05 GiB/s | 4.32% |
| `256B / cap=65536` | 109.67 | 9.12 | 2.17 GiB/s | 9.50% |
| `1KB / cap=64` | 138.06 | 7.24 | 6.91 GiB/s | 9.56% |
| `1KB / cap=65536` | 206.57 | 4.84 | 4.62 GiB/s | 9.30% |
| `4KB / cap=64` | 302.47 | 3.31 | 12.61 GiB/s | 13.74% |
| `4KB / cap=65536` | 858.48 | 1.16 | 4.44 GiB/s | 23.59% |

### 3. Uncontended Single-Thread

#### 3a. Throughput (`ns/round-trip`)

| Case | `ns/op` | `M ops/s` | Bandwidth | `spread` |
| :--- | :---: | :---: | :---: | :---: |
| `8B / cap=64` | 33.65 | 29.72 | 226.72 MiB/s | 13.36% |
| `8B / cap=65536` | 34.51 | 28.98 | 221.09 MiB/s | 8.60% |
| `64B / cap=64` | 37.86 | 26.42 | 1.57 GiB/s | 16.19% |
| `64B / cap=65536` | 59.10 | 16.92 | 1.01 GiB/s | 48.80% |
| `256B / cap=64` | 56.43 | 17.72 | 4.23 GiB/s | 17.47% |
| `256B / cap=65536` | 97.34 | 10.27 | 2.45 GiB/s | 19.35% |
| `1KB / cap=64` | 141.11 | 7.09 | 6.76 GiB/s | 39.75% |
| `1KB / cap=65536` | 298.98 | 3.34 | 3.19 GiB/s | 25.87% |
| `4KB / cap=64` | 369.89 | 2.70 | 10.31 GiB/s | 11.15% |
| `4KB / cap=65536` | 1239.53 | 0.81 | 3.08 GiB/s | 72.68% |

#### 3b. Isolated Op Latency (`push` / `pop`)

| Case | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `push 8B / cap=64` | 14.15 | 13.89 | 15.63 | 25.17 | 9939.39 | 0.00% |
| `pop 8B / cap=64` | 13.31 | 13.02 | 14.76 | 27.63 | 9451.53 | 0.00% |
| `push 8B / cap=65536` | 17.55 | 16.49 | 25.17 | 179.91 | 17798.01 | 31.58% |
| `pop 8B / cap=65536` | 16.99 | 15.63 | 19.97 | 206.08 | 7256.19 | 22.22% |
| `push 64B / cap=64` | 17.24 | 16.49 | 26.91 | 197.92 | 13823.99 | 10.53% |
| `pop 64B / cap=64` | 16.47 | 15.63 | 22.57 | 194.30 | 12686.82 | 11.11% |
| `push 64B / cap=65536` | 20.15 | 17.36 | 42.54 | 362.21 | 13267.56 | 35.00% |
| `pop 64B / cap=65536` | 21.61 | 17.36 | 124.13 | 690.92 | 13737.19 | 15.00% |
| `push 256B / cap=64` | 24.48 | 23.44 | 39.06 | 95.49 | 8009.67 | 11.11% |
| `pop 256B / cap=64` | 25.99 | 24.31 | 39.06 | 184.59 | 7657.23 | 10.71% |
| `push 256B / cap=65536` | 37.38 | 25.17 | 324.35 | 815.80 | 19011.57 | 27.59% |
| `pop 256B / cap=65536` | 40.77 | 24.31 | 355.04 | 1099.78 | 18968.17 | 28.57% |
| `push 1KB / cap=64` | 65.76 | 59.90 | 95.49 | 320.50 | 13625.20 | 13.04% |
| `pop 1KB / cap=64` | 80.88 | 73.79 | 150.54 | 494.38 | 13454.19 | 12.94% |
| `push 1KB / cap=65536` | 221.90 | 144.97 | 1036.17 | 2327.43 | 32359.86 | 29.34% |
| `pop 1KB / cap=65536` | 180.15 | 142.36 | 866.03 | 2288.12 | 29800.79 | 18.90% |
| `push 4KB / cap=64` | 179.25 | 166.67 | 327.44 | 1137.77 | 17373.52 | 15.62% |
| `pop 4KB / cap=64` | 238.24 | 207.47 | 458.70 | 1686.95 | 18694.72 | 28.03% |
| `push 4KB / cap=65536` | 691.42 | 557.30 | 3639.16 | 10146.32 | 59749.16 | 37.69% |
| `pop 4KB / cap=65536` | 821.58 | 672.32 | 3254.65 | 9043.50 | 59251.76 | 11.10% |

### 4. Empty / Full Boundary Behavior (`cap=64`)

#### 4a. Boundary Throughput

| Case | `ns/op` | `M ops/s` | `spread` |
| :--- | :---: | :---: | :---: |
| `full_push 8B` | 2.69 | 371.97 | 15.46% |
| `empty_pop 8B` | 0.29 | 3394.86 | 35.85% |
| `full_push 64B` | 5.30 | 188.63 | 37.41% |
| `empty_pop 64B` | 1.55 | 644.97 | 20.50% |
| `full_push 256B` | 5.61 | 178.22 | 16.27% |
| `empty_pop 256B` | 10.34 | 96.70 | 8.87% |
| `full_push 1KB` | 22.24 | 44.97 | 7.23% |
| `empty_pop 1KB` | 14.37 | 69.58 | 4.09% |
| `full_push 4KB` | 73.12 | 13.68 | 7.32% |
| `empty_pop 4KB` | 61.49 | 16.26 | 4.91% |

#### 4b. Boundary Latency & Empty-Spin Contention

| Case | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `full_push 8B` | 12.32 | 10.42 | 16.49 | 199.66 | 13727.64 | 8.33% |
| `empty_pop 8B` | 3.26 | 2.60 | 6.94 | 75.52 | 5066.05 | 33.33% |
| `full_push 64B` | 10.60 | 10.42 | 12.15 | 53.82 | 6813.47 | 16.67% |
| `empty_pop 64B` | 4.73 | 4.34 | 6.08 | 46.01 | 1269.12 | 20.00% |
| `full_push 256B` | 11.41 | 11.28 | 13.89 | 19.10 | 6198.88 | 7.69% |
| `empty_pop 256B` | 14.87 | 13.89 | 18.23 | 36.64 | 12488.03 | 6.25% |
| `full_push 1KB` | 26.77 | 25.17 | 37.33 | 156.25 | 17580.99 | 3.45% |
| `empty_pop 1KB` | 31.13 | 29.51 | 48.61 | 157.12 | 13356.10 | 5.88% |
| `full_push 4KB` | 83.13 | 79.86 | 104.17 | 240.45 | 13666.87 | 9.78% |
| `empty_pop 4KB` | 128.33 | 123.27 | 176.22 | 374.14 | 13653.85 | 9.86% |
| `prod_push vs empty_spin (64B)` | 65.17 | 62.50 | 74.65 | 203.15 | 11110.41 | 6.94% |

### Observations (Iteration 0)

#### Observed Strengths
- **Tight single-thread L1 `8B` performance (`3a`, `3b`):** `8B / cap=64` delivers `29.72 M ops/s` (`33.65 ns`) with `0.00%` run-to-run `p50` spread (`push 13.89 ns`, `pop 13.02 ns`).
- **Strong L2/L3 `4KB` concurrent bandwidth (`2`):** `4KB / cap=64` sustains `12.61 GiB/s` (`3.31 M ops/s`).
- **Consistent Ping-Pong latency up to `p99` (`1`):** `64B` (`p50=130.64 ns`, `p99=164.06 ns`, `1.26×`) and `256B` (`p50=154.08 ns`, `p99=203.56 ns`, `1.32×`) are stable across 5 runs (`1%`–`10%` spread).

#### Anomalies & Probable Causes

| Observed Anomaly | Probable Cause |
| :--- | :--- |
| **Empty-spin stall (`4b` vs `3b`):** `prod_push vs empty_spin (64B)` (`p50=62.50 ns`) is **3.8× slower** than uncontended `push 64B` (`16.49 ns`). | **False sharing** (`front` and `rear` share one 64B cache line) + **uncached peer polling** (consumer reading `rear` every spin forces RFO invalidations on Core 2's writes). |
| **3× concurrent drop on `8B` (`2` vs `3a`):** `33.65 ns` (`29.7 M/s`) drops to `103.31 ns` (`9.7 M/s`). | `front`/`rear` coherence traffic + uncached peer-index polling + `seq_cst` barriers. |
| **Rejected `4KB` boundary scaling (`4a`/`4b`):** `full_push 4KB` costs `73.12 ns` (27× `8B`); `empty_pop 4KB` costs `61.49 ns` (212× `8B`). | `try_push(T val)` copies 4 KB by value before `if (full())`, and `T try_pop()` constructs/zeroes 4 KB on `return {}`. |
| **High `cap=65536` spread & tail (`2`, `3a`, `3b`):** `4KB / cap=65536` `3a` hits `1239.53 ns` (`72.68%` spread); `256B`–`4KB` `p99` jumps `5×–14×`. | Buffer exceeds `8 MiB` L3 (`16–256 MiB`) into DRAM + TLB misses; run-to-run Turbo/DRAM background contention amplifies spread. |

---

## Iteration 1 — Cache-Line Alignment & Reference API (Median of 5 Runs)

**Changes applied vs Baseline:**
- `alignas(64)` on `front` and `rear` in [`spsc_queue.hpp`](../include/data_structures/queue/spsc_queue.hpp#L13-L14) (separating `capacity`/`buffer`, `front`, and `rear` onto distinct 64-byte cache lines).
- Reference-based signatures: `bool try_push(T& val)` and `bool try_pop(T& val)` (returns `false` on empty without constructing/returning `{}`).

### 1. Ping-Pong One-Way Latency (`RTT / 2`, `cap=64`)

| Payload | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` | Δ `p50` vs Baseline |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `8B` | 145.45 | 141.93 | 172.75 | 635.01 | 10845.32 | 8.87% | +3.5% |
| `64B` | 144.19 | 138.46 | 184.47 | 753.06 | 8326.16 | 15.05% | +6.0% |
| `256B` | 172.92 | 167.54 | 224.83 | 708.35 | 10912.60 | 10.88% | +8.7% |
| `1KB` | 287.51 | 281.69 | 346.36 | 1099.43 | 11550.64 | 10.63% | -5.4% |
| `4KB` | 781.35 | 763.47 | 936.66 | 4724.65 | 11545.43 | 7.28% | -1.3% |

### 2. Sustained Peak Concurrent Throughput

| Case | `ns/op` | `M ops/s` | Bandwidth | `spread` | Δ vs Baseline |
| :--- | :---: | :---: | :---: | :---: | :---: |
| `8B / cap=64` | 94.65 | 10.57 | 80.61 MiB/s | 9.46% | +9% |
| `8B / cap=65536` | 93.32 | 10.72 | 81.76 MiB/s | 19.22% | +10% |
| `64B / cap=64` | 107.06 | 9.34 | 570.09 MiB/s | 11.75% | +3% |
| `64B / cap=65536` | 93.12 | 10.74 | 655.43 MiB/s | 12.69% | +19% |
| `256B / cap=64` | 110.11 | 9.08 | 2.17 GiB/s | 5.24% | +5% |
| `256B / cap=65536` | 113.14 | 8.84 | 2.11 GiB/s | 7.39% | -3% |
| `1KB / cap=64` | 139.73 | 7.16 | 6.83 GiB/s | 9.37% | -1% |
| `1KB / cap=65536` | 218.45 | 4.58 | 4.37 GiB/s | 41.96% | -5% |
| `4KB / cap=64` | 259.16 | 3.86 | 14.72 GiB/s | 5.18% | +17% |
| `4KB / cap=65536` | 558.48 | 1.79 | 6.83 GiB/s | 15.77% | **+54%** |

### 3. Uncontended Single-Thread

#### 3a. Throughput (`ns/round-trip`)

| Case | `ns/op` | `M ops/s` | Bandwidth | `spread` | Δ vs Baseline |
| :--- | :---: | :---: | :---: | :---: | :---: |
| `8B / cap=64` | 31.29 | 31.96 | 243.81 MiB/s | 3.60% | +8% |
| `8B / cap=65536` | 31.03 | 32.23 | 245.89 MiB/s | 7.57% | +11% |
| `64B / cap=64` | 35.21 | 28.40 | 1.69 GiB/s | 0.95% | +7% |
| `64B / cap=65536` | 36.39 | 27.48 | 1.64 GiB/s | 1.20% | +62% |
| `256B / cap=64` | 39.26 | 25.47 | 6.07 GiB/s | 2.35% | +44% |
| `256B / cap=65536` | 64.84 | 15.42 | 3.68 GiB/s | 48.55% | +50% |
| `1KB / cap=64` | 89.41 | 11.18 | 10.67 GiB/s | 4.88% | **+58%** |
| `1KB / cap=65536` | 243.60 | 4.11 | 3.91 GiB/s | 6.55% | +23% |
| `4KB / cap=64` | 215.51 | 4.64 | 17.70 GiB/s | 3.07% | **+72%** |
| `4KB / cap=65536` | 816.38 | 1.22 | 4.67 GiB/s | 35.56% | +52% |

#### 3b. Isolated Op Latency (`push` / `pop`)

| Case | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `push 8B / cap=64` | 13.77 | 13.89 | 14.76 | 17.36 | 6086.96 | 0.00% |
| `pop 8B / cap=64` | 12.70 | 13.02 | 13.89 | 16.34 | 1622.44 | 6.67% |
| `push 8B / cap=65536` | 14.00 | 13.89 | 17.36 | 24.31 | 8293.61 | 18.75% |
| `pop 8B / cap=65536` | 13.70 | 13.02 | 17.36 | 83.34 | 7060.07 | 20.00% |
| `push 64B / cap=64` | 21.25 | 19.97 | 24.31 | 38.04 | 4579.11 | 13.04% |
| `pop 64B / cap=64` | 17.06 | 16.49 | 19.10 | 71.18 | 13464.75 | 10.53% |
| `push 64B / cap=65536` | 27.87 | 21.70 | 85.94 | 538.61 | 13550.69 | 36.00% |
| `pop 64B / cap=65536` | 22.70 | 16.49 | 112.85 | 769.12 | 13885.76 | 36.84% |
| `push 256B / cap=64` | 28.91 | 26.91 | 47.74 | 71.59 | 13915.28 | 9.68% |
| `pop 256B / cap=64` | 26.20 | 24.31 | 36.46 | 132.66 | 13663.54 | 10.71% |
| `push 256B / cap=65536` | 43.31 | 27.78 | 355.04 | 1214.84 | 19243.54 | 31.25% |
| `pop 256B / cap=65536` | 38.72 | 21.70 | 327.27 | 1018.82 | 13871.01 | 28.00% |
| `push 1KB / cap=64` | 50.04 | 47.74 | 96.36 | 201.39 | 13895.31 | 10.91% |
| `pop 1KB / cap=64` | 52.57 | 51.22 | 99.83 | 265.78 | 7427.27 | 10.17% |
| `push 1KB / cap=65536` | 148.07 | 111.11 | 798.33 | 2289.38 | 22742.76 | 10.94% |
| `pop 1KB / cap=65536` | 108.05 | 109.38 | 504.92 | 1271.83 | 14322.41 | 4.76% |
| `push 4KB / cap=64` | 113.56 | 106.77 | 184.03 | 476.61 | 19095.10 | 4.88% |
| `pop 4KB / cap=64` | 134.61 | 119.79 | 276.92 | 541.72 | 14089.76 | 5.07% |
| `push 4KB / cap=65536` | 399.50 | 266.50 | 1756.68 | 5541.54 | 819175.00 | 28.99% |
| `pop 4KB / cap=65536` | 450.80 | 374.14 | 1613.45 | 4127.23 | 289955.17 | 12.06% |

### 4. Empty / Full Boundary Behavior (`cap=64`)

#### 4a. Boundary Throughput

| Case | `ns/op` | `M ops/s` | `spread` | Δ vs Baseline |
| :--- | :---: | :---: | :---: | :---: |
| `full_push 8B` | 3.08 | 325.07 | 23.66% | -13% |
| `empty_pop 8B` | 0.97 | 1034.79 | 17.88% | `<1 ns` |
| `full_push 64B` | 3.21 | 311.75 | 54.63% | +65% |
| `empty_pop 64B` | 0.91 | 1095.13 | 17.42% | +70% |
| `full_push 256B` | 3.20 | 312.28 | 41.88% | +75% |
| `empty_pop 256B` | 0.63 | 1597.47 | 101.33% | **16.4×** |
| `full_push 1KB` | 2.66 | 375.37 | 10.51% | **8.4×** |
| `empty_pop 1KB` | 2.03 | 493.73 | 37.50% | **7.1×** |
| `full_push 4KB` | 3.39 | 295.35 | 16.70% | **21.6×** |
| `empty_pop 4KB` | 1.21 | 827.16 | 37.07% | **50.8×** |

#### 4b. Boundary Latency & Empty-Spin Contention

| Case | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `full_push 8B` | 12.51 | 12.15 | 13.89 | 18.23 | 7963.74 | 14.29% |
| `empty_pop 8B` | 3.12 | 2.60 | 5.21 | 11.29 | 1303.85 | 33.33% |
| `full_push 64B` | 15.07 | 13.02 | 19.10 | 215.98 | 13870.14 | 6.67% |
| `empty_pop 64B` | 5.04 | 3.47 | 9.55 | 174.31 | 2864.65 | 50.00% |
| `full_push 256B` | 12.07 | 11.29 | 14.76 | 51.92 | 9953.37 | 0.00% |
| `empty_pop 256B` | 2.57 | 2.60 | 5.21 | 11.29 | 1348.12 | 66.67% |
| `full_push 1KB` | 13.25 | 12.15 | 16.49 | 200.55 | 4559.14 | 14.29% |
| `empty_pop 1KB` | 4.48 | 3.47 | 8.68 | 78.13 | 3798.71 | 25.00% |
| `full_push 4KB` | 13.39 | 12.15 | 16.49 | 90.98 | 11834.50 | 14.29% |
| `empty_pop 4KB` | 3.98 | 3.47 | 7.81 | 79.86 | 9662.57 | 25.00% |
| `prod_push vs empty_spin (64B)` | 97.47 | 95.49 | 167.54 | 1454.90 | 1533.89 | 9.09% |

### Observations (Iteration 1 vs Baseline)

#### Improvements & Mechanisms
- **O(1) boundary cost independent of payload size (`4a`, `4b`):** `full_push` stays flat at `2.66–3.39 ns` (`21.6×` faster at `4KB`) and `empty_pop` stays flat at `0.63–2.03 ns` (`50.8×` faster at `4KB`). Passing `T&` skips copying 4 KB before `if (full())`, and returning `bool` eliminates `{}` zero-initialization on empty.
- **Large-payload single-thread speedups (`3a`, `3b`):** Eliminating extra copies boosted `1KB / cap=64` by `+58%` (`141.11 -> 89.41 ns`) and `4KB / cap=64` by `+72%` (`369.89 -> 215.51 ns`, `17.70 GiB/s`); isolated `push 4KB / cap=64` dropped `36%` (`166.67 -> 106.77 ns`) and `pop 4KB / cap=64` dropped `42%` (`207.47 -> 119.79 ns`).
- **Moderate concurrent streaming gains (`2`):** `8B` improved `+9–10%` (`102.38 -> 93.32 ns`), `64B / cap=65536` improved `+19%` (`110.58 -> 93.12 ns`), and `4KB` improved `+17%` (`cap=64`) / `+54%` (`cap=65536`).

#### Regressions, Unchanged Bottlenecks & Probable Causes

| Observed Result | Probable Cause |
| :--- | :--- |
| **Concurrent `8B` plateau (`2` vs `3a`):** `93.32 ns` (`10.72 M/s`, only `+10%` vs Baseline `102.38 ns`) remains **~3× slower** than single-thread `3a` (`31.03 ns`). | **Uncached peer-index polling** (`full()` reads shared `front` and `empty()` reads shared `rear` every op) + **`memory_order_seq_cst`** barriers forcing cross-core coherence stalls on every item. |
| **`prod_push vs empty_spin (64B)` unimproved (`4b` vs `3b`):** `p50=95.49 ns`, `p99=167.54 ns` (vs Baseline `62.50` / `74.65 ns`), still **~4.8× slower** than uncontended `push 64B` (`19.97 ns`). | Even with `alignas(64)`, the spinning consumer polls `rear` (`seq_cst`) inside `empty()` on every spin, keeping `rear` in Shared state and forcing Core 2 to issue RFO invalidations on every push, while `full()` reads `front` on a second cache line. |
| **Single-thread `8B` latency floor unchanged (`3a`, `3b`):** `3a` `8B` stays at `31.29 ns` (`31.96 M/s`), and `3b` `8B` `p50` stays flat (`push 13.89 ns`, `pop 13.02 ns` vs Baseline `13.89` / `13.02 ns`). | **`seq_cst` store barriers** (`XCHG`/`MFENCE` draining store buffer) + **runtime modulo `% capacity`** (integer `DIV` on every index check/wrap instead of power-of-2 bitmasking `& mask`). |
| **Ping-Pong `p50` slightly higher (`1`):** `8B` `+3.5%` (`137.15 -> 141.93 ns`), `64B` `+6.0%` (`130.64 -> 138.46 ns`), `256B` `+8.7%` (`154.08 -> 167.54 ns`). | `alignas(64)` splits `SPSCQueue` into three 64B lines (`192B`), forcing two separate dirty index cache-line transfers (`rear` and `front`) per unloaded 1-message hop instead of one, compounded by uncached polling + `seq_cst`. |
| **`cap=65536` cache cliff (`2`, `3a`, `3b`):** `4KB / cap=65536` `3a` hits `816.38 ns` (`3.8×` slower than `cap=64` `215.51 ns`), and `3b` `push 4KB` `p99` jumps to `1756.68 ns` (vs `184.03 ns`). | `16–256 MiB` rings exceed `8 MiB` L3 into DRAM + TLB misses; also `try_push(T&)` / `try_pop(T&)` copy-assign payloads (`buffer[rear] = val`) instead of offering `T&&` move support (`4KB` copy overhead dominates once outside L2/L3, and `T&` rejects rvalues). |

---

<!-- Future iterations will be appended below with Δ vs Previous and Δ vs Baseline -->
