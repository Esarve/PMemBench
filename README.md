# PMemBench

PMemBench is a collection of self-contained C++ microbenchmarks that highlight how byte-addressable persistent memory (PMem) compares to traditional DRAM for graph analytics workloads. Each benchmark focuses on a different system question—graph traversal throughput, raw read/write costs, crash recovery latency, and write amplification during dynamic updates.

## Benchmarks
- **Breadth-First Search (BFS)** (`bfs.cpp`): Loads a SNAP graph into CSR form, runs BFS once from DRAM and once from PMem, and reports relative traversal time.
- **PMem vs DRAM Microbenchmark** (`bench.cpp`): Measures random write latency, sequential write throughput, and recovery/"load" latency for a 1 GB payload backed by libpmem.
- **Crash Recovery** (`recovery.cpp`): Compares rebuilding a graph from text (DRAM path) versus remapping a persisted snapshot (PMem path).
- **Write Amplification** (`w_amplification.cpp`): Streams shuffled graph updates into DRAM adjacency lists and into a PMem-resident structure to quantify persistence overhead.

## Repository layout
```
bench.cpp                 # PMem vs DRAM microbench
bfs.cpp                   # BFS traversal benchmark
recovery.cpp              # Crash-recovery benchmark
w_amplification.cpp       # Write amplification benchmark
run_benchmarks.sh         # Helper script to build & execute all benchmarks
benchmark_results.txt     # Sample consolidated log (overwritten on each run)
dataset/                  # Placeholder for SNAP datasets
build/                    # Auto-created binaries live here
```

## Requirements
- **Hardware**: A DAX-capable persistent memory volume is ideal, but the code runs against regular files for development.
- **Toolchain**: `g++` with C++17 support, `make` (optional), and [`libpmem` (PMDK)](https://pmem.io/pmdk/).
- **Datasets**: Drop one or more SNAP-style edge-list `.txt` files into `dataset/`; the runner picks up every `.txt` it finds.

### Dataset preparation
```bash
wget https://snap.stanford.edu/data/facebook_combined.txt.gz
wget https://snap.stanford.edu/data/com-orkut.ungraph.txt.gz
gunzip facebook_combined.txt.gz
gunzip com-orkut.ungraph.txt.gz
mv facebook_combined.txt com-orkut.ungraph.txt dataset/
```
Add additional graphs (e.g., `com-lj`, `com-youtube`) if you want to extend the experiments—`run_benchmarks.sh` automatically sweeps every `.txt` present.

## Running the full suite
Use `run_benchmarks.sh` to compile and execute every benchmark with consistent inputs and logging.

```bash
./run_benchmarks.sh <dataset_dir> <pmem_path> [output_file]
```

- `dataset_dir`: Folder containing one or more `.txt` datasets (the script sorts and runs them all).
- `pmem_path`: Either a PMem directory (recommended) or a single PMem file path. The script auto-detects which one you provided and stores intermediate artifacts there.
- `output_file` (optional): Destination for the consolidated log. Defaults to `./benchmark_results.txt`.

Example:
```bash
./run_benchmarks.sh ./dataset /mnt/pmem0 ./results/pmem-bench-$(date +%Y%m%d).log
```
The script will:
1. Verify datasets and PMem target paths.
2. Discover every `*.txt` in `dataset_dir`, logging the list.
3. For each dataset, compile the four benchmarks with dataset-specific `-DGRAPH_*` paths (still honoring `CXX`, `CXXFLAGS`, and `LDFLAGS`).
4. Materialize unique PMem artifact names per dataset (e.g., `<dataset>_bfs_graph.dat`).
5. Execute each benchmark, tagging log sections with the dataset name and appending stdout to the consolidated file.

## Running benchmarks individually
Each `*.cpp` file is standalone. For example, to rebuild and run the BFS benchmark manually:
```bash
g++ -O3 -std=c++17 bfs.cpp -o build/bfs_bench -lpmem \
    -DGRAPH_FILE="dataset/facebook_combined.txt" \
    -DPMEM_PATH="/mnt/pmem0/bfs_graph.dat"
./build/bfs_bench
```
Use the same pattern for the remaining sources, overriding `GRAPH_FILE`, `GRAPH_TEXT_FILE`, `PMEM_PATH`, or `PMEM_BINARY_FILE` as needed.

## Output interpretation
Each benchmark prints human-readable summaries directly to stdout; the helper script groups them under headers like `===== Breadth-First Search =====`. The default log (`benchmark_results.txt`) therefore becomes a chronological trace that you can diff between hardware configurations or software versions.

Consider tracking the following metrics over time:
- BFS: absolute runtime and DRAM/PMem speedup factor.
- Microbench: latency per million random writes, GB/s for sequential throughput, and recovery load times.
- Recovery: parse/remap latency delta.
- Write amplification: inserts per second for DRAM vs PMem.

## Tips and troubleshooting
- Ensure `libpmem` is discoverable (e.g., `brew install pmdk` on macOS for development, or install from distro packages on Linux).
- If you pass a regular filesystem path as `pmem_path`, the benchmarks still run but persistence characteristics will reflect the underlying storage.
- Delete files under your PMem directory between runs if you need a fresh start; the script will recreate them.
- To adjust workload sizes, edit constants such as `DATA_SIZE` or `OPS_COUNT` inside the source files before rebuilding.
