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

shopt -s nullglob
DATASET_FILES=("$DATASET_DIR"/*.txt)
shopt -u nullglob

if (( ${#DATASET_FILES[@]} == 0 )); then
    echo "Error: No *.txt datasets found under '$DATASET_DIR'." >&2
    exit 1
fi

IFS=$'\n'
DATASET_FILES=($(printf '%s\n' "${DATASET_FILES[@]}" | sort))
unset IFS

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

BUILD_DIR="$PWD/build"
mkdir -p "$BUILD_DIR"

: > "$OUTPUT_FILE"
{
    echo "=== PMem Benchmark Suite ==="
    echo "Timestamp : $(date -Is)"
    echo "Dataset   : $DATASET_DIR"
    echo "PMem Arg  : $PMEM_INPUT"
    echo "PMem Root : $PMEM_DIR"
    echo "Datasets  : ${#DATASET_FILES[@]} detected"
    echo "Output    : $OUTPUT_FILE"
    printf '  - %s\n' "${DATASET_FILES[@]}"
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

dataset_index=1
for dataset_path in "${DATASET_FILES[@]}"; do
    dataset_name=$(basename "$dataset_path")
    dataset_stem=${dataset_name%.*}
    dataset_safe=${dataset_stem//[^A-Za-z0-9._-]/_}
    if [[ -z "$dataset_safe" ]]; then
        dataset_safe="dataset_${dataset_index}"
    fi

    BFS_PMEM="$PMEM_DIR/${dataset_safe}_bfs_graph.dat"
    RECOVERY_PMEM="$PMEM_DIR/${dataset_safe}_graph_snapshot.dat"
    WAMP_PMEM="$PMEM_DIR/${dataset_safe}_write_bench.dat"
    if [[ "$PMEM_MODE" == "file" ]]; then
        MICRO_PMEM_TARGET="$PMEM_FILE"
    else
        MICRO_PMEM_TARGET="$PMEM_DIR/${dataset_safe}_bench_file.dat"
    fi

    {
        echo "=== Dataset #$dataset_index : $dataset_name ==="
        echo "Source     : $dataset_path"
        echo
    } >> "$OUTPUT_FILE"

    compile_binary bfs.cpp "$BUILD_DIR/bfs_bench" \
        "-DGRAPH_FILE=\"$dataset_path\"" \
        "-DPMEM_PATH=\"$BFS_PMEM\""

    compile_binary bench.cpp "$BUILD_DIR/pmem_microbench" \
        "-DPMEM_PATH=\"$MICRO_PMEM_TARGET\""

    compile_binary recovery.cpp "$BUILD_DIR/recovery_bench" \
        "-DGRAPH_TEXT_FILE=\"$dataset_path\"" \
        "-DPMEM_BINARY_FILE=\"$RECOVERY_PMEM\""

    compile_binary w_amplification.cpp "$BUILD_DIR/write_amp_bench" \
        "-DGRAPH_FILE=\"$dataset_path\"" \
        "-DPMEM_PATH=\"$WAMP_PMEM\""

    run_and_log "Breadth-First Search ($dataset_name)" "$BUILD_DIR/bfs_bench"
    run_and_log "PMem vs DRAM Microbench ($dataset_name)" "$BUILD_DIR/pmem_microbench"
    run_and_log "Crash Recovery ($dataset_name)" "$BUILD_DIR/recovery_bench"
    run_and_log "Write Amplification ($dataset_name)" "$BUILD_DIR/write_amp_bench"

    ((dataset_index++))
done

echo "All benchmarks finished. Consolidated log: $OUTPUT_FILE"
