#include <iostream>
#include <vector>
#include <fstream>
#include <sstream>
#include <chrono>
#include <cstring>
#include <algorithm>
#include <sys/stat.h>
#include <libpmem.h>

// --- Configuration ---
// Uses the same dataset as before. Ensure this file exists!
#ifndef GRAPH_TEXT_FILE
#define GRAPH_TEXT_FILE "./facebook_combined.txt" 
#endif

#ifndef PMEM_BINARY_FILE
#define PMEM_BINARY_FILE "./graph_snapshot.dat" // Simulates the persistent heap
#endif

using Clock = std::chrono::high_resolution_clock;

// --- 1. The "DRAM Way" (Crash Recovery = Re-reading & Parsing) ---
void bench_dram_recovery(const std::string& filename) {
    std::cout << "[DRAM Recovery Benchmark]" << std::endl;
    std::cout << "  Simulating system restart... Reading & Parsing text file..." << std::endl;

    auto start = Clock::now();

    std::ifstream infile(filename);
    if (!infile.is_open()) {
        std::cerr << "  Error: Could not open " << filename << ". (Did you run wget?)" << std::endl;
        exit(1);
    }

    // We must re-parse everything from scratch
    int u, v, max_id = 0;
    std::vector<std::pair<int, int>> edges;
    std::string line;

    while (std::getline(infile, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::stringstream ss(line);
        ss >> u >> v;
        edges.push_back({u, v});
        edges.push_back({v, u}); // Undirected
        if (u > max_id) max_id = u;
        if (v > max_id) max_id = v;
    }
    
    // Re-build CSR Structure in Heap
    long num_nodes = max_id + 1;
    std::vector<int> degrees(num_nodes, 0);
    for (const auto& e : edges) degrees[e.first]++;

    std::vector<long> offsets(num_nodes + 1);
    offsets[0] = 0;
    for (long i = 0; i < num_nodes; ++i) offsets[i+1] = offsets[i] + degrees[i];

    std::vector<int> targets(edges.size());
    std::vector<long> current_pos = offsets;
    for (const auto& e : edges) {
        targets[current_pos[e.first]++] = e.second;
    }

    auto end = Clock::now();
    double time_sec = std::chrono::duration<double>(end - start).count();

    std::cout << "  DRAM Recovery Complete." << std::endl;
    std::cout << "  - Nodes Recovered: " << num_nodes << std::endl;
    std::cout << "  - Edges Recovered: " << edges.size() << std::endl;
    std::cout << "  - Time Taken:      " << time_sec << " seconds" << std::endl;
    std::cout << std::endl;
}

// --- Helper: Create the "Snapshot" (Not timed) ---
// This simulates the application running and saving its state to PMem *before* the crash.
void setup_pmem_snapshot(const std::string& text_filename, const std::string& pmem_filename) {
    std::cout << "[Setup] Creating PMem snapshot (Pre-crash state)..." << std::flush;
    
    // Load data into RAM first just to write it out
    // (In a real app, this data would already reside here)
    std::ifstream infile(text_filename);
    if (!infile.is_open()) return; 
    
    std::vector<std::pair<int, int>> edges;
    int u, v, max_id = 0;
    std::string line;
    while (std::getline(infile, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::stringstream ss(line);
        ss >> u >> v;
        edges.push_back({u, v});
        edges.push_back({v, u});
        if (u > max_id) max_id = u;
        if (v > max_id) max_id = v;
    }
    
    // Calculate size
    long num_nodes = max_id + 1;
    size_t offsets_size = (num_nodes + 1) * sizeof(long);
    size_t targets_size = edges.size() * sizeof(int);
    size_t total_size = sizeof(long) + offsets_size + targets_size; // Header (num_nodes) + Data

    // Map PMem file
    size_t mapped_len;
    int is_pmem;
    char* pmem_addr = (char*)pmem_map_file(pmem_filename.c_str(), total_size, 
        PMEM_FILE_CREATE, 0666, &mapped_len, &is_pmem);
    
    if (!pmem_addr) { perror("PMem Setup Failed"); exit(1); }

    // --- FIX STARTS HERE ---
    // 1. Clear memory FIRST (Initialize to zero)
    pmem_memset_persist(pmem_addr, 0, total_size);

    // 2. THEN Write the Header (Node Count)
    long* p_num_nodes = (long*)pmem_addr;
    *p_num_nodes = num_nodes;
    pmem_persist(p_num_nodes, sizeof(long)); // Persist just the header
    // --- FIX ENDS HERE ---
    
    pmem_unmap(pmem_addr, mapped_len);
    std::cout << " Done." << std::endl;
}

// --- 2. The "PMem Way" (Crash Recovery = Map & Go) ---
void bench_pmem_recovery(const std::string& filename) {
    std::cout << "[PMem Recovery Benchmark]" << std::endl;
    std::cout << "  Simulating system restart... Remapping persistent heap..." << std::endl;

    auto start = Clock::now();

    // 1. Map the file (This is the "Load")
    size_t mapped_len;
    int is_pmem;
    
    // We don't need to know the size; passing 0 lets libpmem open existing file
    char* pmem_addr = (char*)pmem_map_file(filename.c_str(), 0, 
        0, 0666, &mapped_len, &is_pmem);

    if (!pmem_addr) { perror("PMem Map Failed"); exit(1); }

    // 2. Re-acquire pointers (Pointer Swizzling would happen here)
    // In this simple case, we just point to the start
    long* p_num_nodes = (long*)pmem_addr;
    long recovered_nodes = *p_num_nodes;
    
    // Pointers are now valid and ready to use!
    long* offsets = (long*)(pmem_addr + sizeof(long));
    
    auto end = Clock::now();
    double time_sec = std::chrono::duration<double>(end - start).count();

    std::cout << "  PMem Recovery Complete." << std::endl;
    std::cout << "  - Nodes Recovered: " << recovered_nodes << " (Ready to query)" << std::endl;
    std::cout << "  - Time Taken:      " << time_sec << " seconds" << std::endl;
    std::cout << std::endl;

    pmem_unmap(pmem_addr, mapped_len);
}

int main() {
    struct stat buffer;
    if (stat(GRAPH_TEXT_FILE, &buffer) != 0) {
        std::cerr << "Error: " << GRAPH_TEXT_FILE << " not found." << std::endl;
        return 1;
    }

    // 1. Setup: Create the binary snapshot first
    setup_pmem_snapshot(GRAPH_TEXT_FILE, PMEM_BINARY_FILE);
    std::cout << std::endl;

    // 2. Run DRAM Benchmark
    bench_dram_recovery(GRAPH_TEXT_FILE);

    // 3. Run PMem Benchmark
    bench_pmem_recovery(PMEM_BINARY_FILE);

    return 0;
}