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

- **Build:** `cmake --preset ninja-release && cmake --build --preset build-release --target dsa_benchmarks` (GCC 15.2.0, C++20)
- **Hardware:** 8 logical CPUs @ `2.30 GHz` (`0.4340 ns/cycle`, 36-cycle timer overhead), `32 KiB` L1D (`x4`), `256 KiB` L2 (`x4`), `8192 KiB` L3 (`x1`)
- **Affinity:** Pinned to distinct physical cores `(0, 2)`
- **Run:** `.\build\ninja-release\benchmarks\dsa_benchmarks.exe`

---

## Iteration Summary

| Iteration | Optimization | Ping-Pong 64B `p50` | Concurrent 8B (`cap=65536`) | Concurrent 64B (`cap=65536`) | Empty-Spin Push 64B `p50` | 4KB Boundary `full_push` / `empty_pop` |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: |
| **0 (Baseline)** | `seq_cst` atomics, `% capacity`, shared cache line, by-value `T` | `119.36 ns` | `10.66 M/s` (`93.80 ns`) | `8.61 M/s` (`116.15 ns`) | `74.65 ns` | `77.43 ns` / `62.89 ns` |

---

## Iteration 0 — Baseline

**Implementation state:**
- `std::atomic<uint32_t> front`, `rear` adjacent on the same cache line (`memory_order_seq_cst`)
- Runtime modulo (`% capacity`) on `full()`, `try_push()`, and `try_pop()`
- Uncached peer-index reads (`front`/`rear` loaded from shared atomic on every call)
- By-value `bool try_push(T val)` and `T try_pop()` (returns `{}` when empty)

### 1. Ping-Pong One-Way Latency (`RTT / 2`, `cap=64`)

| Payload | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` |
| :--- | :---: | :---: | :---: | :---: | :---: |
| `8B` | 166.34 | 158.42 | 205.30 | 216.59 | 32598.55 |
| `64B` | 124.28 | 119.36 | 151.91 | 188.38 | 56757.20 |
| `256B` | 168.32 | 160.16 | 196.62 | 1400.22 | 23861.33 |
| `1KB` | 346.80 | 314.68 | 379.36 | 8379.57 | 281482.58 |
| `4KB` | 839.71 | 799.94 | 1007.84 | 8268.31 | 87143.46 |

### 2. Sustained Peak Concurrent Throughput

| Case | `ns/op` | `M ops/s` | Bandwidth |
| :--- | :---: | :---: | :---: |
| `8B / cap=64` | 94.67 | 10.56 | 80.59 MiB/s |
| `8B / cap=65536` | 93.80 | 10.66 | 81.34 MiB/s |
| `64B / cap=64` | 153.44 | 6.52 | 397.77 MiB/s |
| `64B / cap=65536` | 116.15 | 8.61 | 525.51 MiB/s |
| `256B / cap=64` | 225.59 | 4.43 | 1.06 GiB/s |
| `256B / cap=65536` | 176.99 | 5.65 | 1.35 GiB/s |
| `1KB / cap=64` | 292.24 | 3.42 | 3.26 GiB/s |
| `1KB / cap=65536` | 346.53 | 2.89 | 2.75 GiB/s |
| `4KB / cap=64` | 340.33 | 2.94 | 11.21 GiB/s |
| `4KB / cap=65536` | 719.66 | 1.39 | 5.30 GiB/s |

### 3. Uncontended Single-Thread

#### 3a. Throughput (`ns/round-trip`)

| Case | `ns/op` | `M ops/s` | Bandwidth |
| :--- | :---: | :---: | :---: |
| `8B / cap=64` | 31.96 | 31.29 | 238.71 MiB/s |
| `8B / cap=65536` | 30.89 | 32.37 | 247.00 MiB/s |
| `64B / cap=64` | 32.01 | 31.24 | 1.86 GiB/s |
| `64B / cap=65536` | 33.14 | 30.17 | 1.80 GiB/s |
| `256B / cap=64` | 41.39 | 24.16 | 5.76 GiB/s |
| `256B / cap=65536` | 76.70 | 13.04 | 3.11 GiB/s |
| `1KB / cap=64` | 136.61 | 7.32 | 6.98 GiB/s |
| `1KB / cap=65536` | 272.86 | 3.66 | 3.50 GiB/s |
| `4KB / cap=64` | 327.61 | 3.05 | 11.64 GiB/s |
| `4KB / cap=65536` | 750.79 | 1.33 | 5.08 GiB/s |

#### 3b. Isolated Op Latency (`push` / `pop`)

| Case | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` |
| :--- | :---: | :---: | :---: | :---: | :---: |
| `push 8B / cap=64` | 11.29 | 10.42 | 12.15 | 15.63 | 27551.97 |
| `pop 8B / cap=64` | 10.47 | 9.55 | 11.29 | 14.76 | 13390.99 |
| `push 8B / cap=65536` | 10.91 | 10.42 | 12.15 | 15.63 | 12884.04 |
| `pop 8B / cap=65536` | 9.16 | 8.68 | 10.42 | 13.89 | 13069.80 |
| `push 64B / cap=64` | 12.74 | 12.15 | 13.89 | 13.89 | 32829.03 |
| `pop 64B / cap=64` | 11.59 | 11.29 | 12.15 | 13.02 | 4790.93 |
| `push 64B / cap=65536` | 12.80 | 11.29 | 17.36 | 29.05 | 79650.63 |
| `pop 64B / cap=65536` | 11.32 | 10.42 | 19.10 | 313.78 | 3770.94 |
| `push 256B / cap=64` | 17.14 | 16.49 | 30.38 | 32.12 | 113.72 |
| `pop 256B / cap=64` | 19.07 | 18.23 | 19.97 | 25.17 | 13415.30 |
| `push 256B / cap=65536` | 35.23 | 19.10 | 249.14 | 694.46 | 79937.10 |
| `pop 256B / cap=65536` | 26.85 | 17.36 | 138.02 | 605.46 | 56637.84 |
| `push 1KB / cap=64` | 56.74 | 54.69 | 63.37 | 68.58 | 12895.32 |
| `pop 1KB / cap=64` | 58.28 | 57.29 | 60.77 | 85.60 | 12710.42 |
| `push 1KB / cap=65536` | 126.65 | 99.83 | 648.46 | 1481.75 | 83331.29 |
| `pop 1KB / cap=65536` | 104.23 | 93.75 | 462.69 | 1046.82 | 21671.60 |
| `push 4KB / cap=64` | 142.88 | 125.87 | 197.92 | 513.67 | 191296.93 |
| `pop 4KB / cap=64` | 158.69 | 153.65 | 258.69 | 475.78 | 7142.56 |
| `push 4KB / cap=65536` | 283.73 | 206.60 | 1581.64 | 3707.51 | 115539.64 |
| `pop 4KB / cap=65536` | 438.99 | 368.07 | 1844.63 | 3927.44 | 95365.47 |

### 4. Empty / Full Boundary Behavior (`cap=64`)

#### 4a. Boundary Throughput

| Case | `ns/op` | `M ops/s` |
| :--- | :---: | :---: |
| `full_push 8B` | 2.39 | 417.90 |
| `empty_pop 8B` | 0.29 | 3424.47 |
| `full_push 64B` | 2.86 | 349.76 |
| `empty_pop 64B` | 1.10 | 911.93 |
| `full_push 256B` | 6.08 | 164.46 |
| `empty_pop 256B` | 10.54 | 94.92 |
| `full_push 1KB` | 22.11 | 45.22 |
| `empty_pop 1KB` | 16.01 | 62.46 |
| `full_push 4KB` | 77.43 | 12.92 |
| `empty_pop 4KB` | 62.89 | 15.90 |

#### 4b. Boundary Latency & Empty-Spin Contention

| Case | `mean (ns)` | `p50 (ns)` | `p99 (ns)` | `p99.9 (ns)` | `max (ns)` |
| :--- | :---: | :---: | :---: | :---: | :---: |
| `full_push 8B` | 5.54 | 5.21 | 6.94 | 9.55 | 66.84 |
| `empty_pop 8B` | 0.46 | 0.00 | 0.00 | 1.74 | 13245.16 |
| `full_push 64B` | 5.68 | 5.21 | 6.94 | 7.81 | 12946.54 |
| `empty_pop 64B` | 0.28 | 0.00 | 1.74 | 1.74 | 4109.49 |
| `full_push 256B` | 10.01 | 8.68 | 13.02 | 23.27 | 35041.76 |
| `empty_pop 256B` | 12.41 | 11.29 | 19.97 | 156.25 | 13125.36 |
| `full_push 1KB` | 23.34 | 23.44 | 25.17 | 26.04 | 6509.73 |
| `empty_pop 1KB` | 27.44 | 26.91 | 36.46 | 49.48 | 3969.73 |
| `full_push 4KB` | 97.36 | 80.73 | 144.97 | 1506.12 | 61723.92 |
| `empty_pop 4KB` | 171.05 | 128.48 | 318.59 | 1704.39 | 238602.05 |
| `prod_push vs empty_spin (64B)` | 112.14 | 74.65 | 275.18 | 584.27 | 233800.71 |

### Observations

#### Observed Strengths
- **Predictable single-thread small-payload L1 performance (`3a`, `3b`):** For `8B` and `64B` (`cap=64`), `p99 - p50` is `< 2 ns` (`push 8B`: `10.42 -> 12.15 ns`; `pop 64B`: `11.29 -> 12.15 ns`), delivering `~30–32 M ops/s` (`~31–33 ns` round-trip).
- **Strong L2/L3 streaming bandwidth (`2`, `3a`):** At `4KB / cap=64`, single-thread (`11.64 GiB/s`) and concurrent (`11.21 GiB/s`) streaming reach nearly identical copy throughput.
- **Consistent Ping-Pong `p99` (`1`):** `64B` (`p50=119.36 ns`, `p99=151.91 ns`, `1.27×`) and `256B` (`p50=160.16 ns`, `p99=196.62 ns`, `1.23×`) show clean inter-core handoffs up to `p99`.
- **Fast small-payload empty polling (`4a`):** `empty_pop 8B` (`0.29 ns`, `3,424 M ops/s`) and `empty_pop 64B` (`1.10 ns`) reject cheaply.

#### Anomalies & Probable Causes

| Observed Anomaly | Probable Cause |
| :--- | :--- |
| **Empty-spin stall (`4b` vs `3b`):** `prod_push vs empty_spin (64B)` degrades **~6.1×** at `p50` (`74.65` vs `12.15 ns`) and **~20×** at `p99` (`275.18` vs `13.89 ns`). | **False sharing** (`front` and `rear` share one 64B cache line) + **uncached peer polling** (producer reads `front`, spinning consumer reads `rear` every op). |
| **3×–4× concurrent drop (`2` vs `3a`):** `8B` drops from `30.89 ns` (`32.37 M/s`) to `93.80 ns` (`10.66 M/s`); `64B / cap=64` (`153.44 ns`) is 32% slower than `cap=65536` (`116.15 ns`). | Same `front`/`rear` false sharing + uncached peer loads + `seq_cst` coherence stalls, amplified by tight full/empty backpressure at `cap=64`. |
| **Single-thread `8B` floor (`3a`):** Two integer writes+reads still cost `~31 ns` (`3a`) and `3a` is ~1.6× slower than `push+pop` in `3b` (`19.97 ns`). | **`seq_cst` store fences** (`XCHG`/`MFENCE` draining store buffer back-to-back) + **runtime `% capacity`** hardware integer division (`DIV`). |
| **Ping-Pong `8B` slower than `64B` (`1`):** `8B` `p50=158.42 ns` vs `64B` `p50=119.36 ns` (33% slower for 8× less data). | **Buffer slot false sharing:** 8 consecutive `8B` slots share one 64B cache line (concurrent `q1[i]` pop vs `q1[i+1]` push), whereas `64B` isolates 1 slot per cache line. |
| **Rejected `4KB` boundary cost (`4a`/`4b`):** `full_push 4KB` takes `77.43 ns` (32× `8B`); `empty_pop 4KB` takes `62.89 ns` (216× `8B`). | `try_push(T val)` copies 4 KB by value before `if (full())`, and `T try_pop()` constructs/zeroes 4 KB on `return {}`. |
| **`cap=65536` cache cliff (`2`, `3a`, `3b`):** `256B` (`p99` `30 -> 249 ns`), `1KB` (`136 -> 273 ns`), `4KB` (`328 -> 751 ns`). | Buffer exceeds `8 MiB` L3 (`16–256 MiB`) into DRAM + TLB misses (`max` spikes up to `ms` are Windows OS preemptions). |

---

<!-- Future iterations will be appended below with Δ vs Previous and Δ vs Baseline -->
