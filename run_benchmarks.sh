#!/usr/bin/env bash
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: ./run_benchmarks.sh <dataset_dir> <pmem_path> [output_file]

  <dataset_dir> : Directory containing the required SNAP datasets
    <pmem_path>   : Directory on a persistent memory volume (recommended) OR a specific PMem file path
  [output_file] : Optional path for the consolidated benchmark log (default: ./benchmark_results.txt)
EOF
}

if [[ ${1:-} == "-h" || ${1:-} == "--help" ]]; then
    usage
    exit 0
fi

if [[ $# -lt 2 || $# -gt 3 ]]; then
    echo "Error: Invalid number of arguments." >&2
    usage
    exit 1
fi

DATASET_DIR=$(realpath "$1")
PMEM_INPUT=$2
OUTPUT_FILE=${3:-benchmark_results.txt}
OUTPUT_FILE=$(realpath -m "$OUTPUT_FILE")

if [[ ! -d "$DATASET_DIR" ]]; then
    echo "Error: Dataset directory '$DATASET_DIR' not found." >&2
    exit 1
fi

PMEM_MODE="dir"
if [[ -d "$PMEM_INPUT" ]]; then
    PMEM_MODE="dir"
elif [[ -f "$PMEM_INPUT" ]]; then
    PMEM_MODE="file"
else
    if [[ "$PMEM_INPUT" == */ ]]; then
        PMEM_MODE="dir"
    elif [[ "$PMEM_INPUT" == *.* ]]; then
        PMEM_MODE="file"
    else
        PMEM_MODE="dir"
    fi
fi

if [[ "$PMEM_MODE" == "file" ]]; then
    PMEM_FILE=$(realpath -m "$PMEM_INPUT")
    PMEM_DIR=$(realpath -m "$(dirname "$PMEM_INPUT")")
    echo "Info: Treating '$PMEM_INPUT' as a file; auxiliary PMem data will be placed under '$PMEM_DIR'."
else
    PMEM_DIR=$(realpath -m "$PMEM_INPUT")
fi

mkdir -p "$PMEM_DIR"
mkdir -p "$(dirname "$OUTPUT_FILE")"

FACEBOOK_DATA="$DATASET_DIR/facebook_combined.txt"
ORKUT_DATA="$DATASET_DIR/com-orkut.ungraph.txt"

for required_file in "$FACEBOOK_DATA" "$ORKUT_DATA"; do
    if [[ ! -f "$required_file" ]]; then
        echo "Error: Required dataset '$required_file' not found." >&2
        exit 1
    fi
done

BUILD_DIR="$PWD/build"
mkdir -p "$BUILD_DIR"

BFS_PMEM="$PMEM_DIR/bfs_graph.dat"
if [[ "$PMEM_MODE" == "file" ]]; then
    MICRO_PMEM="$PMEM_FILE"
else
    MICRO_PMEM="$PMEM_DIR/bench_file.dat"
fi
RECOVERY_PMEM="$PMEM_DIR/graph_snapshot.dat"
WAMP_PMEM="$PMEM_DIR/write_bench.dat"

: > "$OUTPUT_FILE"
{
    echo "=== PMem Benchmark Suite ==="
    echo "Timestamp : $(date -Is)"
    echo "Dataset   : $DATASET_DIR"
    echo "PMem Arg  : $PMEM_INPUT"
    echo "PMem Root : $PMEM_DIR"
    echo "MicroFile : $MICRO_PMEM"
    echo "Output    : $OUTPUT_FILE"
    echo
} >> "$OUTPUT_FILE"

CXX=${CXX:-g++}
CXXFLAGS=${CXXFLAGS:--O3 -std=c++17}
LDFLAGS=${LDFLAGS:--lpmem}

compile_binary() {
    local src=$1
    local out=$2
    shift 2
    echo "Compiling $out..."
    $CXX $CXXFLAGS "$src" -o "$out" "$@" $LDFLAGS
}

run_and_log() {
    local title=$1
    local binary=$2
    echo "===== $title =====" | tee -a "$OUTPUT_FILE"
    "$binary" | tee -a "$OUTPUT_FILE"
    echo | tee -a "$OUTPUT_FILE"
}

compile_binary bfs.cpp "$BUILD_DIR/bfs_bench" \
    "-DGRAPH_FILE=\"$FACEBOOK_DATA\"" \
    "-DPMEM_PATH=\"$BFS_PMEM\""

compile_binary bench.cpp "$BUILD_DIR/pmem_microbench" \
    "-DPMEM_PATH=\"$MICRO_PMEM\""

compile_binary recovery.cpp "$BUILD_DIR/recovery_bench" \
    "-DGRAPH_TEXT_FILE=\"$FACEBOOK_DATA\"" \
    "-DPMEM_BINARY_FILE=\"$RECOVERY_PMEM\""

compile_binary w_amplification.cpp "$BUILD_DIR/write_amp_bench" \
    "-DGRAPH_FILE=\"$ORKUT_DATA\"" \
    "-DPMEM_PATH=\"$WAMP_PMEM\""

run_and_log "Breadth-First Search" "$BUILD_DIR/bfs_bench"
run_and_log "PMem vs DRAM Microbench" "$BUILD_DIR/pmem_microbench"
run_and_log "Crash Recovery" "$BUILD_DIR/recovery_bench"
run_and_log "Write Amplification" "$BUILD_DIR/write_amp_bench"

echo "All benchmarks finished. Consolidated log: $OUTPUT_FILE"
