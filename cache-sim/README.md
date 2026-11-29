# Cache Simulator: FIFO vs LRU

CSE 3150, Fall 2026. A C++17 simulator that replays one memory-access trace through two
identical set-associative caches, one evicting with FIFO and one with LRU, and shows them
side by side.

| Program | What it does |
|---|---|
| `cachesim_gui` | Allegro 5 window: step through a trace and watch both caches |
| `cachesim_cli` | Prints accesses, hits, misses, evictions, write-backs and hit rate per policy |
| `cachesim_tests` | Unit tests for the core, run with `ctest` |

## Building

You need a C++17 compiler and CMake 3.16 or newer. The GUI also needs Allegro 5 and
pkg-config; without them CMake skips the GUI and still builds the CLI and tests.

| Platform | Install |
|---|---|
| macOS | `brew install cmake pkgconf allegro` |
| Ubuntu | `sudo apt install build-essential cmake pkg-config liballegro5-dev` |
| Windows (not tested yet) | MSYS2 with its gcc, cmake, pkgconf and allegro packages, or vcpkg (`vcpkg install allegro5`) |

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build        # needs CMake 3.20+; on older CMake: cd build && ctest
```

## Running

```sh
./build/cachesim_cli                                   # all five built-in traces
./build/cachesim_cli --builtin hot-cold --ways 2       # one built-in, a 2-way cache
./build/cachesim_cli --trace traces/lru-wins.trace     # a trace file
./build/cachesim_gui --builtin hot-cold                # the same flags work in the GUI
```

Both programs take the same flags:

| Flag | Meaning | Default |
|---|---|---|
| `--cache BYTES` | total cache size (power of two, at most 64 KiB) | 64 |
| `--block BYTES` | block size (power of two) | 4 |
| `--ways N` | associativity (power of two); 1 = direct-mapped | 4 |
| `--address-bits N` | address width, 1 to 24 bits | 16 |
| `--trace FILE` / `--builtin NAME` | which trace to run | all built-ins (CLI), first built-in (GUI) |

Main memory (2^address-bits bytes) must be at least twice the cache. The GUI draws at most
32 ways. Use 2 or more ways for the demo: with 1 way a block has only one possible line, so
FIFO and LRU always behave the same.

### GUI keys

| Key | Action |
|---|---|
| Space | Step one request (pauses playback) |
| P | Play or pause (at the end of a trace, plays it again from the start) |
| Up / Down | Faster or slower playback (0.5 to 128 requests per second) |
| R | Reset to the start of the trace |
| T | Next trace (a `--trace` file comes first, then the five built-ins) |
| Esc | Quit |

The top bar shows the current request with its address bits colored by field: tag in blue,
set index in lavender, offset in cyan. The same colors mark the tag, the current set and the
byte at the offset in each cache grid. The touched line flashes green for a hit or red for a
miss, and a dashed amber outline marks the line each policy will evict next.

## Traces

A trace file has one request per line. Numbers are hex (`0x1A2E`) or decimal, and `#` starts
a comment. A malformed line stops loading with its line number.

```
# R <address>   or   W <address> <byte>
R 0x1A2E
W 0x1A30 0x7F
```

Sample files in `traces/` (run them with the default settings):

| File | Shows |
|---|---|
| `example.trace` | the example from the design plan |
| `lru-wins.trace` | the plan's worked example on a 4-way set: FIFO 1 hit, LRU 2 hits |
| `fifo-wins.trace` | LRU doesn't always win: FIFO 4 hits, LRU 1 hit |
| `write-back.trace` | a dirty block written back on eviction, then read back from memory |

Each built-in trace sizes itself from the cache settings. Results with the defaults:

| Trace | Pattern | Plan's hypothesis | FIFO | LRU |
|---|---|---|---|---|
| `sequential` | reads 0, 1, 2, ... over twice the cache size | identical; hits come from neighbors in a block | 75.0% | 75.0% |
| `small-loop` | 8 passes over exactly as many blocks as the cache holds | both near 100% after warm-up | 87.5% | 87.5% |
| `oversized-loop` | 16 passes over ways + 1 blocks that share a set | both miss on almost every request | 0.0% | 0.0% |
| `hot-cold` | 3 in 4 requests hit a few hot blocks (a quarter of them writes); the rest read cold blocks once | LRU ahead | 53.0% | 62.0% |
| `random` | uniform random addresses over 4x the cache size, 1 in 4 writes, fixed seed | roughly equal | 19.5% | 19.0% |

The small loop's 87.5% is 16 cold misses out of 128 requests; after warm-up it never misses.

## The code

```
src/core/   no graphics code; the CLI, GUI and tests all build on it
  Types      MemRequest, CacheLine, AccessResult, CacheStats, text helpers
  Policy.h   ReplacementPolicy (abstract), FifoPolicy, LruPolicy, makePolicy()
  Cache      CacheConfig, MainMemory, Cache
  Trace      TraceReader (files), TraceGenerator (the five built-ins)
  Simulator  one trace, one cache per policy: step(), run(), reset()
  Options    the command-line flags both programs share
src/cli/    main.cpp
src/gui/    main.cpp (window and keys), App (playback state), Renderer (drawing)
tests/      test_cache.cpp, test_trace.cpp, test_simulator.cpp, TestFramework.h
traces/     sample .trace files
assets/     JetBrains Mono font (SIL Open Font License, see JetBrainsMono-OFL.txt)
```

`Cache::access` follows the plan's six steps:

1. Split the address into tag, set index and offset.
2. Search that set for a valid line with a matching tag.
3. On a hit, tell the policy (LRU re-stamps the line).
4. On a miss, use a free line if there is one.
5. Otherwise ask the policy for a victim and write it back to memory first if it's dirty, then
   load the new block.
6. Read or write the byte at the offset (a write marks the line dirty) and update the counters.

FIFO and LRU differ by one line: both stamp a line from a counter when a block is loaded and
evict the smallest stamp, but only `LruPolicy::onHit` re-stamps the line. Each cache has its
own copy of main memory, so one policy's write-backs never change what the other loads.

To add a third policy, write a class like `FifoPolicy` in `Policy.h`, add a value to
`PolicyKind` and a case to `makePolicy()`, and pass it to the `Simulator`. The CLI prints one
row per policy and the GUI draws one grid per policy.

## Tests

`ctest --test-dir build` runs three areas, one per file in `tests/`. Run one directly with,
for example, `./build/cachesim_tests cache`. They cover every test in the design plan:

| Plan test | Where |
|---|---|
| Address split (0x1A2E gives tag 0x1A2, set 3, offset 2) | `test_cache.cpp` |
| Config validation | `test_cache.cpp`, `test_simulator.cpp` (flags) |
| Load then hit, write-back | `test_cache.cpp` |
| FIFO and LRU sequences (A B C A D A on 3 lines) | `test_cache.cpp` |
| FIFO ahead (A B A C B on 2 lines) | `test_cache.cpp` |
| Direct-mapped: FIFO and LRU identical on a random trace | `test_simulator.cpp` |
| Counters: hits + misses = accesses on every trace | `test_simulator.cpp` |
| Trace parsing and line numbers | `test_trace.cpp` |

The plan's manual check, "the GUI and CLI report the same counts": run
`cachesim_gui --trace traces/lru-wins.trace` to the end and compare the bottom bar with
`cachesim_cli --trace traces/lru-wins.trace`.

## Choices made where the plan was open

- **Address width** is range-checked (1 to 24 bits) instead of power-of-two checked. It's a bit
  count, and each cache allocates all of memory, so the cap keeps that at 16 MiB.
- **Memory must be at least twice the cache.** Otherwise the loop traces can't reach enough
  distinct blocks to evict anything.
- **Write policy** is write-back with write-allocate: a write miss loads the block, then writes it.
- **The 3-line worked example** can't be a real config, because 3 ways isn't a power of two. It's
  tested against the policies directly, and a 4-way version is `traces/lru-wins.trace`.
- **The random trace** covers 4x the cache size. Over the whole 64 KiB address space both
  policies would sit near 0%.
- **Random numbers** come from `std::mt19937` with seed 3150, reduced with `%`, so everyone's
  machine builds the same traces. `std::uniform_int_distribution` differs between compilers.
- **Allegro** is found through pkg-config first. Homebrew's Allegro CMake package points at a
  folder that doesn't exist, so it's only the fallback (for vcpkg), with that path filtered out.

## Not done yet

- The stretch goals: hit-rate graph, sweep mode, CSV export, a third policy, stepping backward.
- M4: the results write-up and a rehearsed demo. The numbers above are a starting point.
- The Windows build hasn't been tried.
