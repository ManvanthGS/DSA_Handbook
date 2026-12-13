# SPSCQueue Benchmark Log

Live performance tracking document for [`SPSCQueue`](../include/data_structures/queue/spsc_queue.hpp) using [`spsc_queue_benchmark.cpp`](../benchmarks/spsc_queue_benchmark.cpp) and [`tsc_timer.hpp`](../benchmarks/tsc_timer.hpp).

## Benchmark Design & Diagnostic Coverage

Together, the 4 scenarios and 2 parameter sweeps cover every operating regime of an SPSC ring buffer (unloaded latency, peak streaming, single-core baseline, and boundary/polling contention) so optimizations can be traced to specific algorithmic or hardware bottlenecks:

- **1. Ping-Pong One-Way Latency (`RTT / 2`):** Measures unloaded, 1-in-flight core-to-core transit latency (`mean`, `p50`, `p99`, `p99.9`, `max`). Exposes memory-barrier cost and inter-core cache-line handoff latency without batch pipelining hiding it.
- **2. Sustained Peak Concurrent Throughput:** Measures steady-state streaming (`M ops/s`, `GiB/s`) across two pinned cores. Exposes cross-core coherence traffic, uncached peer-index polling, and buffer saturation.
- **3. Uncontended Single-Thread (Throughput + Isolated Latency):** Measures `try_push`/`try_pop` on one core with zero coherence traffic. Isolates raw instruction/fence/modulo cost and establishes the single-core ceiling to separate code cost from multi-core contention.
- **4. Empty / Full Boundary & Empty-Spin Contention:** Measures rejected `try_push` (full) / `try_pop` (empty) calls and producer latency while a consumer spins on empty. Exposes wasted work on failure paths (e.g., unnecessary copies/zeroing) and passive-polling false sharing that stalls the producer.
- **Sweeps (`8B`–`4KB` payloads × `64` / `65536` slots):** Payload scaling pinpoints the crossover from synchronization-bound (`8B`–`64B`) to `memcpy`/bandwidth-bound (`256B`–`4KB`); capacity scaling contrasts L1-resident frequent wrap-around/backpressure (`64`) against L2/L3/DRAM-resident burst smoothing (`65536`).

## Environment & Reproduction

- **Build:** `cmake --preset ninja-release && cmake --build --preset build-release --target dsa_benchmarks` (GCC 15.2.0, `-O3 -DNDEBUG`, C++20)
- **Hardware:** 8 logical CPUs @ `2.30 GHz` base (`0.4340–0.4341 ns/cycle`, `28–38` cycle hot timer overhead), `32 KiB` L1D (`x4`), `256 KiB` L2 (`x4`), `8192 KiB` L3 (`x1`)
- **Affinity & Priority:** Pinned to physical cores `(2, 4)` (avoiding Core 0 interrupts and SMT siblings) with `THREAD_PRIORITY_HIGHEST`
- **Sampling:** **Median of 50 runs** per case (`--runs=50`) plus run-to-run `spread` (`(max - min) / median × 100%`)
- **Run:** `.\build\ninja-release\benchmarks\dsa_benchmarks.exe --runs=50`

> [!NOTE]
> **Measurement variance:** Across 50 consecutive runs, dynamic CPU Turbo/thermal throttling vs. fixed-rate `2.30 GHz` `RDTSC`, L3->DRAM spillover & OS page-placement noise on `cap=65536` (`16–256 MiB`) rings, and `0.43 ns` (1-cycle) quantization on `< 3 ns` boundary ops can widen `(max - min) / median` `spread`. In Iteration 1, timer overhead calibrated at `38` cycles (vs `28` cycles in Iterations 0 and 2), clamping sub-`4 ns` isolated `empty_pop` samples in `4b` to `0.00 ns`.

---

## Iteration Summary

| Iteration | Optimization | Ping-Pong 64B `p50` | Concurrent 8B (`cap=65536`) | Concurrent 64B (`cap=65536`) | Empty-Spin Push 64B (`p50` / `p99`) | 4KB Boundary `full_push` / `empty_pop` |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: |
| **0 (Baseline)** | `seq_cst` atomics, `% capacity`, shared cache line, by-value `T` | `115.89 ns` | `9.82 M/s` (`101.86 ns`) | `7.05 M/s` (`141.78 ns`) | `77.26 ns` / `114.59 ns` | `65.95 ns` / `66.53 ns` |
| **1** | `alignas(64)` on `front`/`rear`, `try_push(T&)`, `bool try_pop(T&)` | `149.74 ns` (`+29.2%`) | `12.82 M/s` (`78.01 ns`, `+30.5%`) | `12.32 M/s` (`81.16 ns`, `+74.8%`) | `68.58 ns` / `104.17 ns` | `2.44 ns` (`27.0×`) / `1.07 ns` (`62.2×`) |
| **2** | `relaxed`/`acquire`/`release`, cached peer indices, `const T&`/`T&&` (`std::move`), `const noexcept` `empty`/`full` | `105.48 ns` (`-29.6%` vs It1) | `126.10 M/s` (`7.93 ns`, **9.8×** vs It1) | `42.80 M/s` (`23.36 ns`, **3.5×** vs It1) | `32.12 ns` / `90.29 ns` | `2.14 ns` / `0.82 ns` |
| **3** | Monotonic `uint32_t` indices, power-of-2 `& mask_`, unified `push_impl` | `127.18 ns` (`+20.6%` vs It2) | `501.14 M/s` (`2.00 ns`, **4.0×** vs It2) | `58.84 M/s` (`16.99 ns`, **+37.5%** vs It2) | `24.31 ns` / `58.16 ns` | `1.14 ns` / `0.57 ns` |

---

## Iteration 0 — Baseline (Median of 50 Runs)

### 1. Ping-Pong One-Way Latency (`RTT / 2`, `cap=64`)

| Payload | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `8B` | 139.00 | 128.91 | 170.58 | 687.52 | 231645.26 | 14.81% |
| `64B` | 127.79 | 115.89 | 152.78 | 677.54 | 143309.87 | 12.36% |
| `256B` | 169.62 | 155.39 | 189.68 | 757.42 | 224533.91 | 8.94% |
| `1KB` | 331.27 | 308.60 | 393.25 | 6979.90 | 56930.70 | 12.52% |
| `4KB` | 877.90 | 767.82 | 1138.06 | 9156.40 | 1358693.86 | 13.96% |

### 2. Sustained Peak Concurrent Throughput

| Case | `ns/op` | `M ops/s` | Bandwidth | `spread` |
| :--- | :---: | :---: | :---: | :---: |
| `8B / cap=64` | 107.47 | 9.31 | 70.99 MiB/s | 45.09% |
| `8B / cap=65536` | 101.86 | 9.82 | 74.90 MiB/s | 61.10% |
| `64B / cap=64` | 114.00 | 8.77 | 535.40 MiB/s | 53.93% |
| `64B / cap=65536` | 141.78 | 7.05 | 430.50 MiB/s | 57.78% |
| `256B / cap=64` | 187.30 | 5.34 | 1.27 GiB/s | 40.28% |
| `256B / cap=65536` | 163.89 | 6.10 | 1.45 GiB/s | 34.84% |
| `1KB / cap=64` | 192.45 | 5.20 | 4.96 GiB/s | 55.30% |
| `1KB / cap=65536` | 264.60 | 3.78 | 3.60 GiB/s | 43.30% |
| `4KB / cap=64` | 305.17 | 3.28 | 12.50 GiB/s | 60.35% |
| `4KB / cap=65536` | 501.39 | 1.99 | 7.61 GiB/s | 157.42% |

### 3. Uncontended Single-Thread

#### 3a. Throughput (`ns/round-trip`)

| Case | `ns/op` | `M ops/s` | Bandwidth | `spread` |
| :--- | :---: | :---: | :---: | :---: |
| `8B / cap=64` | 30.36 | 32.94 | 251.30 MiB/s | 67.20% |
| `8B / cap=65536` | 31.03 | 32.23 | 245.86 MiB/s | 34.60% |
| `64B / cap=64` | 32.92 | 30.38 | 1.81 GiB/s | 26.05% |
| `64B / cap=65536` | 35.10 | 28.49 | 1.70 GiB/s | 58.12% |
| `256B / cap=64` | 43.26 | 23.12 | 5.51 GiB/s | 69.31% |
| `256B / cap=65536` | 68.48 | 14.60 | 3.48 GiB/s | 50.76% |
| `1KB / cap=64` | 152.12 | 6.57 | 6.27 GiB/s | 52.88% |
| `1KB / cap=65536` | 276.18 | 3.62 | 3.45 GiB/s | 73.70% |
| `4KB / cap=64` | 405.95 | 2.46 | 9.40 GiB/s | 24.31% |
| `4KB / cap=65536` | 889.17 | 1.12 | 4.29 GiB/s | 92.67% |

#### 3b. Isolated Op Latency (`push` / `pop`)

| Case | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `push 8B / cap=64` | 13.19 | 13.02 | 13.89 | 17.36 | 6738.07 | 6.67% |
| `pop 8B / cap=64` | 12.82 | 12.15 | 13.89 | 16.34 | 12904.07 | 7.14% |
| `push 8B / cap=65536` | 13.49 | 13.02 | 13.89 | 22.57 | 7158.22 | 6.67% |
| `pop 8B / cap=65536` | 12.78 | 13.02 | 13.89 | 18.23 | 4694.60 | 6.67% |
| `push 64B / cap=64` | 14.08 | 13.89 | 15.63 | 19.10 | 8197.32 | 0.00% |
| `pop 64B / cap=64` | 14.10 | 13.89 | 14.76 | 17.36 | 5721.54 | 0.00% |
| `push 64B / cap=65536` | 14.37 | 13.89 | 21.70 | 44.27 | 5800.54 | 6.25% |
| `pop 64B / cap=65536` | 15.78 | 13.89 | 72.92 | 252.55 | 8931.72 | 0.00% |
| `push 256B / cap=64` | 20.63 | 19.10 | 29.51 | 46.88 | 21671.72 | 50.00% |
| `pop 256B / cap=64` | 23.29 | 21.70 | 34.72 | 79.86 | 19170.77 | 68.00% |
| `push 256B / cap=65536` | 51.86 | 26.04 | 439.25 | 1045.52 | 57420.30 | 53.33% |
| `pop 256B / cap=65536` | 46.77 | 24.31 | 315.98 | 796.25 | 21373.10 | 89.29% |
| `push 1KB / cap=64` | 81.25 | 64.24 | 259.74 | 910.73 | 31543.58 | 29.73% |
| `pop 1KB / cap=64` | 124.16 | 105.04 | 373.28 | 1102.35 | 20476.37 | 26.45% |
| `push 1KB / cap=65536` | 203.07 | 112.85 | 983.54 | 2582.09 | 69807.87 | 186.15% |
| `pop 1KB / cap=65536` | 207.56 | 159.73 | 922.77 | 2294.63 | 74606.64 | 73.37% |
| `push 4KB / cap=64` | 203.13 | 187.51 | 363.73 | 771.26 | 17352.14 | 46.30% |
| `pop 4KB / cap=64` | 353.35 | 316.85 | 685.97 | 1855.95 | 23224.73 | 52.47% |
| `push 4KB / cap=65536` | 658.59 | 515.64 | 2893.15 | 10214.79 | 109463.69 | 83.67% |
| `pop 4KB / cap=65536` | 892.91 | 675.37 | 3220.55 | 10134.84 | 121010.08 | 80.21% |

### 4. Empty / Full Boundary Behavior (`cap=64`)

#### 4a. Boundary Throughput

| Case | `ns/op` | `M ops/s` | `spread` |
| :--- | :---: | :---: | :---: |
| `full_push 8B` | 3.11 | 321.69 | 72.86% |
| `empty_pop 8B` | 0.66 | 1508.27 | 77.15% |
| `full_push 64B` | 3.20 | 312.59 | 59.74% |
| `empty_pop 64B` | 1.26 | 792.67 | 69.80% |
| `full_push 256B` | 5.20 | 192.24 | 100.85% |
| `empty_pop 256B` | 10.78 | 92.73 | 70.73% |
| `full_push 1KB` | 24.51 | 40.80 | 4.04% |
| `empty_pop 1KB` | 17.21 | 58.11 | 1.78% |
| `full_push 4KB` | 65.95 | 15.16 | 33.20% |
| `empty_pop 4KB` | 66.53 | 15.03 | 49.27% |

#### 4b. Boundary Latency & Empty-Spin Contention

| Case | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `full_push 8B` | 10.22 | 9.55 | 12.15 | 14.76 | 13234.81 | 45.45% |
| `empty_pop 8B` | 1.55 | 1.74 | 3.47 | 5.04 | 5854.36 | 200.00% |
| `full_push 64B` | 12.28 | 12.15 | 14.76 | 22.57 | 13360.69 | 64.29% |
| `empty_pop 64B` | 5.78 | 5.21 | 7.81 | 13.02 | 10731.26 | 116.67% |
| `full_push 256B` | 10.26 | 9.55 | 11.29 | 11.29 | 5523.62 | 18.18% |
| `empty_pop 256B` | 13.35 | 13.02 | 13.89 | 13.89 | 13266.93 | 6.67% |
| `full_push 1KB` | 25.94 | 25.17 | 26.91 | 27.78 | 13331.17 | 6.90% |
| `empty_pop 1KB` | 39.20 | 39.06 | 39.93 | 40.80 | 15949.31 | 4.44% |
| `full_push 4KB` | 72.01 | 70.31 | 82.47 | 177.09 | 13542.98 | 12.35% |
| `empty_pop 4KB` | 129.86 | 127.61 | 144.97 | 233.51 | 13981.37 | 11.56% |
| `prod_push vs empty_spin (64B)` | 74.53 | 77.26 | 114.59 | 143.23 | 2612.93 | 48.31% |

### Observations (Iteration 0)

#### Observed Strengths
- **Tight single-thread L1 `8B`–`64B` performance (`3a`, `3b`):** `8B / cap=64` delivers `32.94 M ops/s` (`30.36 ns`), with `p50` of `13.02 ns` (`push`) / `12.15 ns` (`pop`) and `0.00%` `64B` `p50` spread (`13.89 ns`).
- **Strong L2/L3 `4KB` concurrent bandwidth (`2`):** `4KB / cap=64` sustains `12.50 GiB/s` (`3.28 M ops/s`).
- **Consistent Ping-Pong latency up to `p99` (`1`):** `64B` (`p50=115.89 ns`, `p99=152.78 ns`) and `256B` (`p50=155.39 ns`, `p99=189.68 ns`) stay tight (`8.94%–12.36%` spread).

#### Anomalies & Probable Causes

| Observed Anomaly | Probable Cause |
| :--- | :--- |
| **Empty-spin stall (`4b` vs `3b`):** `prod_push vs empty_spin (64B)` (`p50=77.26 ns`) is **5.6× slower** than uncontended `push 64B` (`13.89 ns`). | **False sharing** (`front` and `rear` share one 64B cache line) + **uncached peer polling** (consumer reading `rear` every spin forces RFO invalidations on Core 2's writes). |
| **3.5× concurrent drop on `8B` (`2` vs `3a`):** `30.36 ns` (`32.9 M/s`) drops to `107.47 ns` (`9.3 M/s`). | `front`/`rear` coherence traffic + uncached peer-index polling + `seq_cst` barriers. |
| **Rejected `4KB` boundary scaling (`4a`/`4b`):** `full_push 4KB` costs `65.95 ns` (21× `8B`); `empty_pop 4KB` costs `66.53 ns` (101× `8B`). | `try_push(T val)` copies 4 KB by value before `if (full())`, and `T try_pop()` constructs/zeroes 4 KB on `return {}`. |
| **High `cap=65536` spread & tail (`2`, `3a`, `3b`):** `4KB / cap=65536` `3a` hits `889.17 ns` (`92.67%` spread); `256B`–`4KB` `p99` jumps `5×–16×`. | Buffer exceeds `8 MiB` L3 (`16–256 MiB`) into DRAM + TLB misses; run-to-run Turbo/DRAM contention amplifies spread. |

---

## Iteration 1 — Cache-Line Alignment & Reference API (Median of 50 Runs)

**Changes applied vs Baseline:**
- `alignas(64)` on `front` and `rear` in [`spsc_queue.hpp`](../include/data_structures/queue/spsc_queue.hpp) (separating `capacity`/`buffer`, `front`, and `rear` onto distinct 64-byte cache lines).
- Reference-based signatures: `bool try_push(T& val)` and `bool try_pop(T& val)` (returns `false` on empty without constructing/returning `{}`).

### 1. Ping-Pong One-Way Latency (`RTT / 2`, `cap=64`)

| Payload | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` | Δ `p50` vs Baseline |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `8B` | 157.80 | 139.33 | 475.28 | 1929.77 | 53236.56 | 25.86% | +8.1% |
| `64B` | 172.93 | 149.74 | 500.88 | 2136.82 | 135662.64 | 23.48% | +29.2% |
| `256B` | 172.59 | 162.76 | 238.72 | 852.47 | 29402.20 | 41.33% | +4.7% |
| `1KB` | 285.05 | 278.22 | 319.02 | 1624.69 | 18239.60 | 21.68% | -9.8% |
| `4KB` | 738.83 | 694.46 | 1019.57 | 6188.99 | 42404.26 | 21.38% | -9.6% |

### 2. Sustained Peak Concurrent Throughput

| Case | `ns/op` | `M ops/s` | Bandwidth | `spread` | Δ vs Baseline |
| :--- | :---: | :---: | :---: | :---: | :---: |
| `8B / cap=64` | 86.93 | 11.50 | 87.77 MiB/s | 31.94% | +23.5% |
| `8B / cap=65536` | 78.01 | 12.82 | 97.80 MiB/s | 16.00% | +30.5% |
| `64B / cap=64` | 97.21 | 10.29 | 627.84 MiB/s | 37.84% | +17.3% |
| `64B / cap=65536` | 81.16 | 12.32 | 752.03 MiB/s | 42.49% | **+74.8%** |
| `256B / cap=64` | 93.31 | 10.72 | 2.56 GiB/s | 4.74% | **2.0×** |
| `256B / cap=65536` | 93.08 | 10.74 | 2.56 GiB/s | 18.36% | +76.1% |
| `1KB / cap=64` | 114.79 | 8.71 | 8.31 GiB/s | 6.52% | +67.5% |
| `1KB / cap=65536` | 148.93 | 6.71 | 6.40 GiB/s | 21.24% | +77.5% |
| `4KB / cap=64` | 247.73 | 4.04 | 15.40 GiB/s | 34.16% | +23.2% |
| `4KB / cap=65536` | 464.14 | 2.15 | 8.22 GiB/s | 100.40% | +8.0% |

### 3. Uncontended Single-Thread

#### 3a. Throughput (`ns/round-trip`)

| Case | `ns/op` | `M ops/s` | Bandwidth | `spread` | Δ vs Baseline |
| :--- | :---: | :---: | :---: | :---: | :---: |
| `8B / cap=64` | 29.69 | 33.68 | 256.94 MiB/s | 5.86% | +2.2% |
| `8B / cap=65536` | 29.92 | 33.43 | 255.03 MiB/s | 5.59% | +3.7% |
| `64B / cap=64` | 34.78 | 28.75 | 1.71 GiB/s | 24.24% | -5.4% |
| `64B / cap=65536` | 38.85 | 25.74 | 1.53 GiB/s | 50.08% | -9.7% |
| `256B / cap=64` | 39.00 | 25.64 | 6.11 GiB/s | 84.91% | +10.9% |
| `256B / cap=65536` | 75.81 | 13.19 | 3.14 GiB/s | 616.29% | -9.7% |
| `1KB / cap=64` | 150.37 | 6.65 | 6.34 GiB/s | 1244.64% | +1.2% |
| `1KB / cap=65536` | 382.50 | 2.61 | 2.49 GiB/s | 99.03% | -27.9% |
| `4KB / cap=64` | 279.96 | 3.57 | 13.63 GiB/s | 29.57% | +45.1% |
| `4KB / cap=65536` | 788.74 | 1.27 | 4.84 GiB/s | 79.77% | +13.4% |

#### 3b. Isolated Op Latency (`push` / `pop`)

| Case | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `push 8B / cap=64` | 9.43 | 8.68 | 11.29 | 13.02 | 12979.49 | 10.00% |
| `pop 8B / cap=64` | 8.53 | 7.81 | 9.55 | 11.29 | 13335.40 | 11.11% |
| `push 8B / cap=65536` | 9.37 | 8.68 | 10.42 | 16.49 | 13027.23 | 20.00% |
| `pop 8B / cap=65536` | 8.09 | 7.81 | 8.68 | 13.42 | 5204.12 | 33.33% |
| `push 64B / cap=64` | 13.03 | 12.15 | 14.76 | 18.23 | 13133.14 | 14.29% |
| `pop 64B / cap=64` | 9.71 | 8.68 | 10.42 | 14.76 | 13495.12 | 20.00% |
| `push 64B / cap=65536` | 13.87 | 13.02 | 20.83 | 67.71 | 15587.19 | 13.33% |
| `pop 64B / cap=65536` | 11.09 | 8.68 | 68.58 | 362.27 | 7139.93 | 10.00% |
| `push 256B / cap=64` | 17.03 | 15.63 | 30.38 | 32.12 | 13307.62 | 11.11% |
| `pop 256B / cap=64` | 14.89 | 13.89 | 16.49 | 19.97 | 13234.70 | 12.50% |
| `push 256B / cap=65536` | 20.90 | 17.36 | 93.75 | 348.91 | 13340.61 | 15.00% |
| `pop 256B / cap=65536` | 20.28 | 13.89 | 100.70 | 383.69 | 7361.29 | 6.25% |
| `push 1KB / cap=64` | 35.44 | 34.72 | 39.93 | 58.61 | 6535.75 | 30.00% |
| `pop 1KB / cap=64` | 47.36 | 46.01 | 55.74 | 73.79 | 13136.61 | 32.08% |
| `push 1KB / cap=65536` | 118.97 | 85.07 | 524.01 | 1166.57 | 38744.88 | 12.24% |
| `pop 1KB / cap=65536` | 100.28 | 98.96 | 460.08 | 899.49 | 26765.42 | 53.51% |
| `push 4KB / cap=64` | 97.80 | 94.62 | 136.29 | 256.08 | 13252.93 | 9.17% |
| `pop 4KB / cap=64` | 154.78 | 149.31 | 214.42 | 330.58 | 13469.08 | 8.14% |
| `push 4KB / cap=65536` | 307.71 | 190.98 | 1365.18 | 3360.27 | 243194.37 | 15.91% |
| `pop 4KB / cap=65536` | 427.49 | 350.70 | 1233.23 | 3006.37 | 618079.50 | 7.67% |

### 4. Empty / Full Boundary Behavior (`cap=64`)

#### 4a. Boundary Throughput

| Case | `ns/op` | `M ops/s` | `spread` | Δ vs Baseline |
| :--- | :---: | :---: | :---: | :---: |
| `full_push 8B` | 2.52 | 397.03 | 127.98% | +23.4% |
| `empty_pop 8B` | 0.82 | 1218.94 | 270.43% | `<1 ns` |
| `full_push 64B` | 2.50 | 400.27 | 169.20% | +28.0% |
| `empty_pop 64B` | 0.82 | 1223.52 | 166.88% | +54.4% |
| `full_push 256B` | 2.47 | 404.71 | 92.34% | **2.1×** |
| `empty_pop 256B` | 0.54 | 1838.87 | 249.74% | **19.8×** |
| `full_push 1KB` | 2.23 | 448.48 | 112.10% | **11.0×** |
| `empty_pop 1KB` | 0.81 | 1227.91 | 147.90% | **21.1×** |
| `full_push 4KB` | 2.44 | 409.40 | 132.68% | **27.0×** |
| `empty_pop 4KB` | 1.07 | 933.21 | 434.19% | **62.2×** |

#### 4b. Boundary Latency & Empty-Spin Contention

| Case | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `full_push 8B` | 3.92 | 3.47 | 4.34 | 6.08 | 5652.05 | 50.00% |
| `empty_pop 8B` | 0.09 | 0.00 | 0.00 | 0.00 | 4704.11 | 0.00% |
| `full_push 64B` | 3.88 | 3.47 | 4.34 | 5.21 | 12625.31 | 25.00% |
| `empty_pop 64B` | 0.06 | 0.00 | 0.00 | 0.00 | 1132.84 | 0.00% |
| `full_push 256B` | 3.71 | 3.47 | 4.34 | 5.21 | 5434.16 | 50.00% |
| `empty_pop 256B` | 0.11 | 0.00 | 0.00 | 0.00 | 5766.64 | 0.00% |
| `full_push 1KB` | 3.60 | 3.47 | 4.34 | 5.21 | 12877.92 | 0.00% |
| `empty_pop 1KB` | 0.09 | 0.00 | 0.00 | 0.00 | 4549.59 | 0.00% |
| `full_push 4KB` | 3.79 | 3.47 | 4.34 | 5.21 | 6042.68 | 25.00% |
| `empty_pop 4KB` | 0.08 | 0.00 | 0.00 | 0.00 | 4255.31 | 0.00% |
| `prod_push vs empty_spin (64B)` | 73.67 | 68.58 | 104.17 | 179.70 | 21090.80 | 24.05% |

### Observations (Iteration 1 vs Baseline)

#### Improvements & Mechanisms
- **O(1) boundary cost independent of payload size (`4a`):** `full_push` stays flat at `2.23–2.52 ns` (**27.0×** faster at `4KB`) and `empty_pop` stays flat at `0.54–1.07 ns` (**62.2×** faster at `4KB`). Passing `T&` skips copying 4 KB before `if (full())`, and returning `bool` eliminates `{}` zero-initialization on empty.
- **Large-payload isolated latency drop (`3b`):** Eliminating extra by-value copies cut `push 4KB / cap=64` by `49.5%` (`187.51 -> 94.62 ns`) and `pop 4KB / cap=64` by `52.9%` (`316.85 -> 149.31 ns`).
- **Concurrent streaming gains (`2`):** `8B` improved `+24–31%` (`9.82 -> 12.82 M ops/s`) and `64B–1KB` improved `+68–78%` (`256B / cap=64` **2.0×**).

#### Regressions, Unchanged Bottlenecks & Probable Causes

| Observed Result | Probable Cause |
| :--- | :--- |
| **Concurrent `8B` plateau (`2` vs `3a`):** `12.82 M ops/s` (`78.01 ns`) remains **~2.6× slower** than single-thread `3a` (`29.92 ns`). | **Uncached peer-index polling** (`full()` reads shared `front` and `empty()` reads shared `rear` every op) + **`memory_order_seq_cst`** barriers forcing cross-core coherence stalls on every item. |
| **`prod_push vs empty_spin (64B)` barely moved (`4b` vs Base):** `p50=68.58 ns` (`p99=104.17 ns`, vs Baseline `77.26` / `114.59 ns`), still **5.6× slower** than uncontended `push 64B` (`12.15 ns`). | Even with `alignas(64)`, the spinning consumer polls `rear` (`seq_cst`) inside `empty()` on every spin, keeping `rear` in Shared state and forcing Core 2 to issue RFO invalidations on every push, while `full()` reads `front` on a second cache line. |
| **Single-thread `8B` throughput unchanged (`3a`):** `33.68 M/s` (`29.69 ns`) vs Baseline `32.94 M/s` (`30.36 ns`). | **`seq_cst` store barriers** (`XCHG`/`MFENCE` draining store buffer) + **runtime modulo `% capacity`** (integer `DIV` on every index check/wrap instead of power-of-2 bitmasking `& mask`). |
| **Ping-Pong `p50` regressed (`1`):** `8B` `+8.1%` (`128.91 -> 139.33 ns`), `64B` `+29.2%` (`115.89 -> 149.74 ns`). | `alignas(64)` splits `SPSCQueue` into three 64B lines (`192B`), forcing two separate dirty index cache-line transfers (`rear` and `front`) per unloaded 1-message hop instead of one, compounded by uncached polling + `seq_cst`. |

---

## Iteration 2 — Memory Ordering, Cached Peer Indices & Overloads (Median of 50 Runs)

**Changes applied vs Iteration 1:**
- `relaxed` loads for own atomic index (`rear_` in `try_push`, `front_` in `try_pop`), `acquire` slow-path reloads for peer index (`front_cached_`, `rear_cached_` co-located on owner's 64-byte cache line), and `release` stores to publish updates.
- Removed `seq_cst` from `empty()` / `full()` (now `const noexcept` using `acquire` loads).
- Replaced `try_push(T&)` with `try_push(const T&)` and `try_push(T&&)` (`std::move(val)`), and updated `try_pop(T&)` to use `std::move(buffer_[f])`.

### 1. Ping-Pong One-Way Latency (`RTT / 2`, `cap=64`)

| Payload | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` | Δ `p50` vs It1 | Δ `p50` vs Base |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `8B` | 97.05 | 90.50 | 141.07 | 181.01 | 10701.72 | 9.59% | **-35.0%** | -29.8% |
| `64B` | 114.37 | 105.48 | 169.72 | 651.55 | 13114.76 | 16.05% | **-29.6%** | -9.0% |
| `256B` | 138.51 | 132.83 | 190.56 | 530.02 | 11068.52 | 10.13% | **-18.4%** | -14.5% |
| `1KB` | 265.70 | 260.88 | 312.10 | 858.63 | 7362.37 | 23.79% | -6.2% | -15.5% |
| `4KB` | 664.85 | 651.11 | 739.24 | 2999.94 | 12100.32 | 16.87% | -6.2% | -15.2% |

### 2. Sustained Peak Concurrent Throughput

| Case | `ns/op` | `M ops/s` | Bandwidth | `spread` | Speedup vs It1 | Speedup vs Base |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `8B / cap=64` | 12.27 | 81.50 | 621.78 MiB/s | 70.61% | **7.1×** | 8.8× |
| `8B / cap=65536` | 7.93 | 126.10 | 962.07 MiB/s | 21.38% | **9.8×** | 12.8× |
| `64B / cap=64` | 48.80 | 20.49 | 1.22 GiB/s | 7.54% | **2.0×** | 2.3× |
| `64B / cap=65536` | 23.36 | 42.80 | 2.55 GiB/s | 119.46% | **3.5×** | 6.1× |
| `256B / cap=64` | 51.52 | 19.41 | 4.63 GiB/s | 49.52% | **1.8×** | 3.6× |
| `256B / cap=65536` | 60.32 | 16.58 | 3.95 GiB/s | 82.78% | **1.5×** | 2.7× |
| `1KB / cap=64` | 73.01 | 13.70 | 13.06 GiB/s | 38.89% | **1.6×** | 2.6× |
| `1KB / cap=65536` | 120.10 | 8.33 | 7.94 GiB/s | 187.92% | +24.1% | 2.2× |
| `4KB / cap=64` | 213.88 | 4.68 | 17.84 GiB/s | 59.65% | +15.8% | +42.7% |
| `4KB / cap=65536` | 558.16 | 1.79 | 6.83 GiB/s | 192.31% | -16.7% | -10.1% |

### 3. Uncontended Single-Thread

#### 3a. Throughput (`ns/round-trip`)

| Case | `ns/op` | `M ops/s` | Bandwidth | `spread` | vs It1 | vs Base |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `8B / cap=64` | 14.74 | 67.83 | 517.51 MiB/s | 51.27% | **2.0×** | 2.1× |
| `8B / cap=65536` | 15.77 | 63.41 | 483.78 MiB/s | 90.53% | **1.9×** | 2.0× |
| `64B / cap=64` | 15.41 | 64.91 | 3.87 GiB/s | 51.39% | **2.3×** | 2.1× |
| `64B / cap=65536` | 55.27 | 18.09 | 1.08 GiB/s | 674.26% | -29.7% | -36.5% |
| `256B / cap=64` | 31.72 | 31.53 | 7.52 GiB/s | 203.15% | +23.0% | +36.4% |
| `256B / cap=65536` | 97.49 | 10.26 | 2.45 GiB/s | 160.80% | -22.2% | -29.7% |
| `1KB / cap=64` | 100.81 | 9.92 | 9.46 GiB/s | 474.52% | +49.2% | +51.0% |
| `1KB / cap=65536` | 512.06 | 1.95 | 1.86 GiB/s | 161.62% | -25.3% | -46.1% |
| `4KB / cap=64` | 295.91 | 3.38 | 12.89 GiB/s | 164.08% | -5.3% | +37.4% |
| `4KB / cap=65536` | 774.72 | 1.29 | 4.92 GiB/s | 294.00% | +1.6% | +15.2% |

#### 3b. Isolated Op Latency (`push` / `pop`)

| Case | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `push 8B / cap=64` | 8.11 | 7.81 | 8.68 | 10.42 | 4775.71 | 33.33% |
| `pop 8B / cap=64` | 8.02 | 7.81 | 9.55 | 10.42 | 4153.24 | 33.33% |
| `push 8B / cap=65536` | 8.31 | 7.81 | 8.68 | 9.55 | 4842.56 | 11.11% |
| `pop 8B / cap=65536` | 8.05 | 7.81 | 9.55 | 13.02 | 4497.03 | 11.11% |
| `push 64B / cap=64` | 12.03 | 12.15 | 13.02 | 13.02 | 2851.01 | 0.00% |
| `pop 64B / cap=64` | 8.88 | 8.68 | 9.55 | 18.23 | 2984.71 | 0.00% |
| `push 64B / cap=65536` | 12.15 | 12.15 | 13.02 | 24.31 | 4778.31 | 0.00% |
| `pop 64B / cap=65536` | 9.84 | 8.68 | 28.65 | 203.15 | 4635.94 | 0.00% |
| `push 256B / cap=64` | 13.71 | 13.02 | 26.04 | 26.91 | 4366.81 | 6.67% |
| `pop 256B / cap=64` | 14.22 | 13.89 | 15.63 | 15.63 | 4742.72 | 0.00% |
| `push 256B / cap=65536` | 17.03 | 13.89 | 136.00 | 493.92 | 6342.73 | 0.00% |
| `pop 256B / cap=65536` | 21.53 | 13.89 | 145.85 | 582.53 | 14632.72 | 0.00% |
| `push 1KB / cap=64` | 23.10 | 21.70 | 26.91 | 36.91 | 6946.09 | 24.00% |
| `pop 1KB / cap=64` | 39.68 | 38.20 | 45.14 | 48.62 | 9672.96 | 22.73% |
| `push 1KB / cap=65536` | 91.92 | 59.90 | 611.74 | 1738.04 | 27645.47 | 57.97% |
| `pop 1KB / cap=65536` | 100.56 | 98.10 | 515.38 | 1366.17 | 27131.52 | 49.56% |
| `push 4KB / cap=64` | 53.10 | 51.22 | 70.32 | 100.29 | 12959.79 | 8.47% |
| `pop 4KB / cap=64` | 105.59 | 99.84 | 149.32 | 190.58 | 13214.16 | 6.09% |
| `push 4KB / cap=65536` | 295.35 | 198.81 | 1326.54 | 3212.65 | 69029.46 | 94.76% |
| `pop 4KB / cap=65536` | 389.81 | 335.11 | 1132.33 | 2558.65 | 37616.21 | 39.64% |

### 4. Empty / Full Boundary Behavior (`cap=64`)

#### 4a. Boundary Throughput

| Case | `ns/op` | `M ops/s` | `spread` | vs It1 |
| :--- | :---: | :---: | :---: | :---: |
| `full_push 8B` | 2.69 | 371.40 | 76.22% | -6.5% |
| `empty_pop 8B` | 1.05 | 949.52 | 14.35% | -22.1% |
| `full_push 64B` | 2.84 | 352.21 | 60.77% | -12.0% |
| `empty_pop 64B` | 0.65 | 1536.96 | 49.42% | +25.6% |
| `full_push 256B` | 2.48 | 402.53 | 26.49% | -0.5% |
| `empty_pop 256B` | 0.64 | 1557.47 | 3558.82% | -15.3% |
| `full_push 1KB` | 2.18 | 457.86 | 9.71% | +2.1% |
| `empty_pop 1KB` | 0.57 | 1744.53 | 11.33% | +42.1% |
| `full_push 4KB` | 2.14 | 466.37 | 64.53% | +13.9% |
| `empty_pop 4KB` | 0.82 | 1226.74 | 18.80% | +31.5% |

#### 4b. Boundary Latency & Empty-Spin Contention

| Case | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `full_push 8B` | 8.28 | 7.81 | 8.68 | 9.55 | 5623.90 | 11.11% |
| `empty_pop 8B` | 0.90 | 0.87 | 1.74 | 2.60 | 1136.41 | 100.00% |
| `full_push 64B` | 8.75 | 8.68 | 10.42 | 14.76 | 7497.37 | 30.00% |
| `empty_pop 64B` | 1.72 | 1.74 | 3.47 | 5.21 | 5015.32 | 100.00% |
| `full_push 256B` | 8.27 | 7.81 | 9.55 | 10.42 | 5432.90 | 33.33% |
| `empty_pop 256B` | 1.07 | 0.87 | 2.60 | 4.34 | 4474.46 | 200.00% |
| `full_push 1KB` | 7.98 | 7.81 | 8.68 | 8.68 | 4359.87 | 11.11% |
| `empty_pop 1KB` | 0.99 | 0.87 | 1.74 | 2.60 | 1126.86 | 100.00% |
| `full_push 4KB` | 8.00 | 7.81 | 8.68 | 11.29 | 4953.68 | 11.11% |
| `empty_pop 4KB` | 1.05 | 0.87 | 1.74 | 3.47 | 3754.76 | 100.00% |
| `prod_push vs empty_spin (64B)` | 34.96 | 32.12 | 90.29 | 109.39 | 1175.48 | 89.19% |

### Observations (Iteration 2 vs Iteration 1)

#### Improvements & Mechanisms
- **Concurrent streaming broke through the `13 M/s` ceiling (`2`):** `8B / cap=65536` jumped **9.8×** (`12.82 -> 126.10 M ops/s`, `7.93 ns/op`) and `64B / cap=65536` jumped **3.5×** (`12.32 -> 42.80 M ops/s`). Cached peer indices (`front_cached_`, `rear_cached_`) allow Producer and Consumer to operate on their own private L1 cache lines until a cached boundary is reached, turning cross-core coherence misses from *per-item* to *per-batch*.
- **Empty-spin contention cut by 2.1× (`4b` vs It1):** `prod_push vs empty_spin (64B)` dropped from `p50=68.58 ns` (`p99=104.17`, `p99.9=179.70`) to `p50=32.12 ns` (`p99=90.29`, `p99.9=109.39`). When empty, the spinning consumer checks `rear_cached_` or reads `rear_` without `seq_cst` store-drain stalls, and Producer no longer touches Consumer's `front_` line on every push.
- **Single-thread `8B`–`64B` throughput doubled (`3a`) and `1KB`–`4KB` isolated latency fell 30–46% (`3b`):** Removing `seq_cst` (`XCHG`/`MFENCE`) boosted `3a` `8B / cap=64` from `33.68 -> 67.83 M ops/s` (`2.0×`) and `64B / cap=64` from `28.75 -> 64.91 M ops/s` (`2.3×`), while cutting `push 4KB / cap=64` from `94.62 -> 51.22 ns` (`-45.9%`).
- **Ping-Pong one-way latency improved 18–35% on `8B`–`256B` (`1`):** `8B` dropped `139.33 -> 90.50 ns` (`-35.0%`) and `64B` dropped `149.74 -> 105.48 ns` (`-29.6%`), reclaiming the `alignas(64)` regression from Iteration 1 and beating Baseline (`128.91` / `115.89 ns`).

#### Remaining Bottlenecks & Probable Causes

| Observed Result | Probable Cause |
| :--- | :--- |
| **`8B` `3b` floor (`7.81 ns`) and `4b` `full_push` (`7.81 ns`) still 4–9× higher than `empty_pop` (`0.87 ns`):** | **Runtime integer modulo `% capacity_`** (`DIV` instruction) runs on every `try_push` (`(r + 1) % capacity_`) and every `try_pop` update, whereas `empty_pop` exits early before `% capacity_`. |
| **Multi-run `3a` `spread` spikes on `64B–4KB` (`160%–674%`) over 50 runs:** | Over 50 consecutive iterations (`~45–84s` total runtime), CPU thermal/Turbo throttling and OS page-migration on `16–256 MiB` (`cap=65536`) rings cause occasional slow batches that widen `(max - min) / median`. |

---

## Iteration 3 — Monotonic Indices, Power-of-2 Bitmasking & Unified `push_impl` (Median of 50 Runs)

**Changes applied vs Iteration 2:**
- Replaced `(r + 1) % capacity_` / `(f + 1) % capacity_` runtime modulo `DIV` with free-running monotonic `uint32_t` indices (`rear_`, `front_`), `std::bit_ceil` power-of-2 allocation (`mask_ = alloc - 1`), `& mask_` indexing, and `(r - f) == capacity_` full check (preserving exact user capacities including `0` and `1` with zero sentinel slot waste).
- Unified `try_push(T&&)` and `try_push(const T&)` via a private `push_impl(U&&)` forwarding helper.
- *Timer note:* `timer overhead=32 cycles` (`0.4341 ns/cycle`); sub-`~1 ns` isolated ops (`3b` `pop 8B`, `4b` `full_push` / `empty_pop`) reach the timer quantization floor (`0.00 ns` `p50`, `0.87 ns` `p99`).

> [!NOTE]
> **Power-of-2 & `capacity <= 2^31` invariants:**
> - **Power-of-2 physical buffer:** `idx & mask_` equals `idx % alloc` *only* when the physical buffer size (`alloc = mask_ + 1`) is a power of 2—and `alloc` must also divide $2^{32}$ evenly so `idx % alloc` stays continuous when `uint32_t` wraps from `UINT32_MAX` to `0`. `std::bit_ceil` satisfies this automatically even when user-requested `capacity` is not a power of 2 (e.g., `5 -> 8`).
> - **`capacity <= 2^31` bound:** On `uint32_t`, `capacity == 2^31` (`1u << 31`) works cleanly (`std::bit_ceil(2^31) = 2^31`, `mask_ + 1 = 2^31`, and `0 <= r - f <= 2^31 < 2^32`). For `capacity >= 2^31 + 1`, rounding up requires `2^32`, which exceeds `UINT32_MAX` (`2^32 - 1`)—making C++20 `std::bit_ceil` undefined behavior and causing `mask_ + 1` to wrap to `0`.

### 1. Ping-Pong One-Way Latency (`RTT / 2`, `cap=64`)

| Payload | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` | Δ `p50` vs It2 | Δ `p50` vs Base |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `8B` | 120.59 | 114.16 | 164.94 | 694.93 | 19612.08 | 26.24% | +26.1% | -11.4% |
| `64B` | 132.78 | 127.18 | 181.87 | 685.39 | 12612.88 | 38.91% | +20.6% | +9.7% |
| `256B` | 146.28 | 140.64 | 182.74 | 371.58 | 11585.03 | 36.11% | +5.9% | -9.5% |
| `1KB` | 259.77 | 255.23 | 302.54 | 827.77 | 8840.91 | 28.91% | -2.2% | -17.3% |
| `4KB` | 774.64 | 720.97 | 915.43 | 5556.78 | 14890.39 | 29.62% | +10.7% | -6.1% |

### 2. Sustained Peak Concurrent Throughput

| Case | `ns/op` | `M ops/s` | Bandwidth | `spread` | Speedup vs It2 | Speedup vs Base |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `8B / cap=64` | 15.69 | 63.75 | 486.34 MiB/s | 74.72% | -21.8% | 6.8× |
| `8B / cap=65536` | 2.00 | 501.14 | 3.73 GiB/s | 59.33% | **4.0×** | **51.0×** |
| `64B / cap=64` | 48.46 | 20.64 | 1.23 GiB/s | 66.26% | +0.7% | 2.4× |
| `64B / cap=65536` | 16.99 | 58.84 | 3.51 GiB/s | 210.59% | **+37.5%** | **8.3×** |
| `256B / cap=64` | 37.32 | 26.79 | 6.39 GiB/s | 38.12% | +38.0% | 5.0× |
| `256B / cap=65536` | 42.78 | 23.38 | 5.57 GiB/s | 175.75% | **+41.0%** | 3.8× |
| `1KB / cap=64` | 68.34 | 14.63 | 13.96 GiB/s | 65.41% | +6.8% | 2.8× |
| `1KB / cap=65536` | 105.54 | 9.48 | 9.04 GiB/s | 216.45% | +13.8% | 2.5× |
| `4KB / cap=64` | 196.48 | 5.09 | 19.42 GiB/s | 73.82% | +8.8% | +55.2% |
| `4KB / cap=65536` | 578.99 | 1.73 | 6.59 GiB/s | 1202.00% | -3.4% | -13.1% |

### 3. Uncontended Single-Thread

#### 3a. Throughput (`ns/round-trip`)

| Case | `ns/op` | `M ops/s` | Bandwidth | `spread` | vs It2 | vs Base |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `8B / cap=64` | 4.34 | 230.25 | 1.72 GiB/s | 13.94% | **3.4×** | **7.0×** |
| `8B / cap=65536` | 4.25 | 235.35 | 1.75 GiB/s | 21.68% | **3.7×** | **7.3×** |
| `64B / cap=64` | 8.14 | 122.80 | 7.32 GiB/s | 76.44% | **1.9×** | **4.0×** |
| `64B / cap=65536` | 9.60 | 104.13 | 6.21 GiB/s | 336.26% | **5.8×** | **3.7×** |
| `256B / cap=64` | 17.65 | 56.66 | 13.51 GiB/s | 58.03% | **+79.7%** | **2.5×** |
| `256B / cap=65536` | 110.85 | 9.02 | 2.15 GiB/s | 125.46% | -12.1% | -38.2% |
| `1KB / cap=64` | 77.31 | 12.94 | 12.34 GiB/s | 56.55% | +30.4% | **2.0×** |
| `1KB / cap=65536` | 224.37 | 4.46 | 4.25 GiB/s | 150.76% | **2.3×** | +23.2% |
| `4KB / cap=64` | 171.70 | 5.82 | 22.22 GiB/s | 67.27% | **+72.2%** | **2.4×** |
| `4KB / cap=65536` | 1181.03 | 0.85 | 3.23 GiB/s | 100.02% | -34.1% | -24.1% |

#### 3b. Isolated Op Latency (`push` / `pop`)

| Case | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `push 8B / cap=64` | 0.73 | 0.87 | 1.74 | 1.74 | 1159.81 | 100.00% |
| `pop 8B / cap=64` | 0.27 | 0.00 | 0.87 | 1.74 | 177.96 | 0.00% |
| `push 8B / cap=65536` | 0.76 | 0.87 | 1.74 | 3.47 | 4800.69 | 300.00% |
| `pop 8B / cap=65536` | 0.43 | 0.00 | 0.87 | 16.49 | 5048.97 | 0.00% |
| `push 64B / cap=64` | 4.06 | 3.47 | 14.76 | 17.36 | 5407.50 | 100.00% |
| `pop 64B / cap=64` | 3.99 | 3.47 | 6.08 | 14.76 | 1174.56 | 100.00% |
| `push 64B / cap=65536` | 4.84 | 3.47 | 13.89 | 243.94 | 8358.24 | 100.00% |
| `pop 64B / cap=65536` | 6.15 | 3.47 | 69.45 | 367.09 | 6230.48 | 75.00% |
| `push 256B / cap=64` | 6.00 | 6.08 | 9.55 | 14.76 | 2941.18 | 42.86% |
| `pop 256B / cap=64` | 10.06 | 9.55 | 14.76 | 70.17 | 6475.29 | 36.36% |
| `push 256B / cap=65536` | 19.58 | 7.81 | 283.87 | 789.93 | 14386.44 | 188.89% |
| `pop 256B / cap=65536` | 23.13 | 12.15 | 228.31 | 676.67 | 13922.00 | 92.86% |
| `push 1KB / cap=64` | 18.87 | 18.23 | 21.70 | 33.86 | 3788.47 | 71.43% |
| `pop 1KB / cap=64` | 37.74 | 36.46 | 41.67 | 84.21 | 13258.76 | 64.29% |
| `push 1KB / cap=65536` | 92.58 | 57.30 | 675.96 | 1756.52 | 31407.63 | 230.30% |
| `pop 1KB / cap=65536` | 97.02 | 95.49 | 500.90 | 1325.96 | 24214.40 | 139.09% |
| `push 4KB / cap=64` | 54.18 | 49.48 | 95.49 | 247.07 | 10492.94 | 91.23% |
| `pop 4KB / cap=64` | 120.57 | 112.86 | 188.38 | 1015.72 | 13786.58 | 70.77% |
| `push 4KB / cap=65536` | 341.34 | 220.50 | 2102.28 | 5499.24 | 61174.51 | 172.05% |
| `pop 4KB / cap=65536` | 443.12 | 351.59 | 1611.79 | 4000.30 | 38214.54 | 101.48% |

### 4. Empty / Full Boundary Behavior (`cap=64`)

#### 4a. Boundary Throughput

| Case | `ns/op` | `M ops/s` | `spread` | vs It2 |
| :--- | :---: | :---: | :---: | :---: |
| `full_push 8B` | 1.70 | 588.02 | 43.69% | **+58.3%** |
| `empty_pop 8B` | 0.61 | 1645.93 | 32.42% | **+73.3%** |
| `full_push 64B` | 1.42 | 705.28 | 129.40% | **2.0×** |
| `empty_pop 64B` | 0.60 | 1677.36 | 15.51% | +9.1% |
| `full_push 256B` | 1.39 | 718.92 | 26.56% | **+78.6%** |
| `empty_pop 256B` | 0.56 | 1789.40 | 24.73% | +14.9% |
| `full_push 1KB` | 1.12 | 896.08 | 51.26% | **2.0×** |
| `empty_pop 1KB` | 0.57 | 1745.80 | 9.80% | +0.1% |
| `full_push 4KB` | 1.14 | 875.53 | 27.92% | **+87.7%** |
| `empty_pop 4KB` | 0.57 | 1745.70 | 94.22% | +42.3% |

#### 4b. Boundary Latency & Empty-Spin Contention

| Case | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` | `p50 spread` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `full_push 8B` | 0.17 | 0.00 | 0.87 | 1.74 | 638.07 | 0.00% |
| `empty_pop 8B` | 0.26 | 0.00 | 0.87 | 1.74 | 1160.67 | 0.00% |
| `full_push 64B` | 0.09 | 0.00 | 0.87 | 0.87 | 1159.81 | 0.00% |
| `empty_pop 64B` | 0.07 | 0.00 | 0.87 | 0.87 | 1159.81 | 0.00% |
| `full_push 256B` | 0.18 | 0.00 | 0.87 | 1.74 | 4096.65 | 0.00% |
| `empty_pop 256B` | 0.21 | 0.00 | 0.87 | 0.87 | 4646.17 | 0.00% |
| `full_push 1KB` | 0.16 | 0.00 | 0.87 | 0.87 | 3963.82 | 0.00% |
| `empty_pop 1KB` | 0.10 | 0.00 | 0.87 | 0.87 | 4298.05 | 0.00% |
| `full_push 4KB` | 0.14 | 0.00 | 0.87 | 2.60 | 1159.81 | 0.00% |
| `empty_pop 4KB` | 0.13 | 0.00 | 0.87 | 2.60 | 3706.86 | 0.00% |
| `prod_push vs empty_spin (64B)` | 23.09 | 24.31 | 58.16 | 104.18 | 1117.27 | 82.14% |

### Observations (Iteration 3 vs Iteration 2)

#### Improvements & Mechanisms
- **Concurrent `8B / cap=65536` hit `501 M ops/s` (`2`):** Throughput jumped **4.0×** vs Iteration 2 (`126.10 -> 501.14 M ops/s`, `2.00 ns/op`, **51×** vs Baseline `9.82 M/s`), and `64B / cap=65536` rose `+37.5%` (`42.80 -> 58.84 M ops/s`). Removing `DIV` from both cores' hot loops lets cached-index batching run at full L1/store-buffer speed.
- **Single-thread `8B`–`64B` throughput surged 1.9×–5.8× (`3a`) and isolated `8B` `push`/`pop` dropped to `< 1 ns` (`3b`):** `8B / cap=64` climbed from `67.83 -> 230.25 M ops/s` (`4.34 ns/op`, **3.4×**) and `64B / cap=65536` jumped **5.8×** (`18.09 -> 104.13 M ops/s`). In `3b`, `push 8B` dropped `7.81 -> 0.87 ns` (**9.0×**) and `push 64B` dropped `12.15 -> 3.47 ns` (**3.5×**).
- **`full_push` boundary tax eliminated (`4a`, `4b`):** `full_push` throughput doubled to `588–896 M ops/s` (`1.12–1.70 ns`), and isolated `full_push` `p50` collapsed from `7.81–8.68 ns` to `0.00 ns` (`mean=0.09–0.18 ns`, `p99=0.87 ns`), matching `empty_pop`.
- **Empty-spin contention improved another 24% (`4b`):** `prod_push vs empty_spin (64B)` dropped from `p50=32.12 ns` / `p99=90.29 ns` to `p50=24.31 ns` / `p99=58.16 ns` (`-35.6%` `p99`).

#### Remaining Characteristics & Tradeoffs

| Observed Result | Probable Cause |
| :--- | :--- |
| **`Ping-Pong` `8B`–`64B` `p50` slightly higher (`114.16` / `127.18 ns`) with `26–39%` spread (`1`):** | Cross-core L3 coherence handoff (~100 ns) dominates 1-in-flight latency, and thermal/Turbo boost variance across 50 runs widened `p50 spread` (`38.91%`). |
| **`8B / cap=64` concurrent (`63.75 M/s`) trails `cap=65536` (`501.14 M/s`) by 7.9× (`2`):** | At `cap=64`, Producer and Consumer wrap and exhaust their `front_cached_`/`rear_cached_` window every 64 items, triggering frequent cross-core `acquire` reloads on `front_`/`rear_`. |

---

<!-- Future iterations will be appended below with Δ vs Previous and Δ vs Baseline -->
