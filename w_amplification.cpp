#include <iostream>
#include <vector>
#include <fstream>
#include <sstream>
#include <chrono>
#include <cstring>
#include <algorithm>
#include <random>
#include <sys/stat.h>
#include <libpmem.h>

// --- Configuration ---
#ifndef GRAPH_FILE
#define GRAPH_FILE "./dataset/com-orkut.ungraph.txt" // Use a large dataset for best effect
#endif

#ifndef PMEM_PATH
#define PMEM_PATH "./write_bench.dat" // Local file or /mnt/pmem0/...
#endif

using Clock = std::chrono::high_resolution_clock;

struct Edge {
    int u;
    int v;
};

// --- 1. Graph Loader ---
void load_edges(const std::string& filename, std::vector<Edge>& all_edges, int& num_nodes) {
    std::cout << "Reading edges from " << filename << "..." << std::endl;
    std::ifstream infile(filename);
    if (!infile.is_open()) { std::cerr << "Error opening file." << std::endl; exit(1); }

    std::string line;
    int max_id = 0;
    int u, v;
    while (std::getline(infile, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::stringstream ss(line);
        ss >> u >> v;
        all_edges.push_back({u, v});
        // Make undirected for fairness
        all_edges.push_back({v, u}); 
        max_id = std::max(max_id, std::max(u, v));
    }
    num_nodes = max_id + 1;
    std::cout << "  Loaded " << all_edges.size() << " edges. Nodes: " << num_nodes << std::endl;
}

// --- 2. DRAM Insertion Benchmark ---
void bench_dram_insert(int num_nodes, const std::vector<Edge>& updates) {
    std::cout << "\n[DRAM Dynamic Insertion]" << std::endl;
    
    // Adjacency List (Standard for dynamic graphs)
    std::vector<std::vector<int>> adj(num_nodes);
    
    // Reserve some space to avoid resizing noise (we want to test WRITE speed, not realloc speed)
    // In a real dynamic scenario, you might not know this, but it makes the comparison fairer to PMem
    for(auto& vec : adj) vec.reserve(16); 

    auto start = Clock::now();
    
    // The Critical Loop: Insert edges one by one
    for (const auto& e : updates) {
        adj[e.u].push_back(e.v);
    }

    auto end = Clock::now();
    double time_sec = std::chrono::duration<double>(end - start).count();
    
    std::cout << "  Inserted " << updates.size() << " edges." << std::endl;
    std::cout << "  Time: " << time_sec << " s" << std::endl;
    std::cout << "  Throughput: " << (updates.size() / time_sec) / 1000000.0 << " Million Edges/sec" << std::endl;
}

// --- 3. PMem Insertion Benchmark ---
void bench_pmem_insert(int num_nodes, const std::vector<Edge>& updates, const std::vector<int>& final_degrees) {
    std::cout << "\n[PMem Dynamic Insertion]" << std::endl;

    // Setup: Pre-allocate space in PMem to simulate a "Persistent Adjacency List"
    // We use a CSR-like structure but fill it dynamically
    // 1. Calculate Offsets
    std::vector<long> offsets(num_nodes + 1);
    offsets[0] = 0;
    for (int i = 0; i < num_nodes; ++i) offsets[i+1] = offsets[i] + final_degrees[i];
    
    size_t total_size = (offsets[num_nodes] * sizeof(int)) + (num_nodes * sizeof(int)); // Edges + CurrentCounts
    
    size_t mapped_len;
    int is_pmem;
    char* pmem_addr = (char*)pmem_map_file(PMEM_PATH, total_size, 
        PMEM_FILE_CREATE, 0666, &mapped_len, &is_pmem);
    if (!pmem_addr) { perror("PMem Map Failed"); exit(1); }

    // Pointers
    int* p_edges = (int*)pmem_addr; // Big array for edges
    int* p_counts = (int*)(pmem_addr + (offsets[num_nodes] * sizeof(int))); // Current degree of each node
    
    // Zero out counts
    pmem_memset_persist(p_counts, 0, num_nodes * sizeof(int));

    auto start = Clock::now();

    // The Critical Loop: Random Writes + Persistence
    for (const auto& e : updates) {
        int u = e.u;
        int v = e.v;
        
        // 1. Find where to write (Base Offset + Current Count)
        int current_idx = p_counts[u]; 
        long write_pos = offsets[u] + current_idx;
        
        // 2. WRITE the Edge
        p_edges[write_pos] = v;
        
        // 3. PERSIST the Edge (The cost of durability)
        pmem_persist(&p_edges[write_pos], sizeof(int));
        
        // 4. UPDATE Count & Persist (Metadata update)
        p_counts[u]++;
        pmem_persist(&p_counts[u], sizeof(int));
    }

    auto end = Clock::now();
    double time_sec = std::chrono::duration<double>(end - start).count();

    std::cout << "  Inserted " << updates.size() << " edges." << std::endl;
    std::cout << "  Time: " << time_sec << " s" << std::endl;
    std::cout << "  Throughput: " << (updates.size() / time_sec) / 1000000.0 << " Million Edges/sec" << std::endl;

    pmem_unmap(pmem_addr, mapped_len);
}

int main() {
    // 1. Load Data
    std::vector<Edge> all_edges;
    int num_nodes;
    
    struct stat buffer;
    if (stat(GRAPH_FILE, &buffer) != 0) {
        std::cerr << "Dataset not found: " << GRAPH_FILE << std::endl;
        return 1;
    }
    
    load_edges(GRAPH_FILE, all_edges, num_nodes);

    // 2. Shuffle to ensure random access (Worst case for PMem)
    std::cout << "Shuffling edges to simulate random arrival..." << std::endl;
    std::mt19937 rng(42);
    std::shuffle(all_edges.begin(), all_edges.end(), rng);

    // 3. Pre-calculate final degrees for PMem allocation (Simplifies the benchmark code)
    // In a real system, you'd use a dynamic allocator, which is even slower!
    std::vector<int> degrees(num_nodes, 0);
    for(const auto& e : all_edges) degrees[e.u]++;

    // 4. Run Benchmarks
    bench_dram_insert(num_nodes, all_edges);
    bench_pmem_insert(num_nodes, all_edges, degrees);

    return 0;
}