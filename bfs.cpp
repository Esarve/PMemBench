#include <iostream>
#include <vector>
#include <queue>
#include <chrono>
#include <fstream>
#include <sstream>
#include <cstring>
#include <algorithm>
#include <libpmem.h>
#include <sys/stat.h>

// --- Configuration ---
// 1. Download a dataset (e.g., facebook_combined.txt)
// 2. Update this path to point to it
#ifndef GRAPH_FILE
#define GRAPH_FILE "./dataset/facebook_combined.txt" 
#endif

#ifndef PMEM_PATH
#define PMEM_PATH "./bfs_graph.dat" // Local file for testing (change to /mnt/pmem0/... for real PMem)
#endif

#ifndef START_NODE
#define START_NODE -1 // Auto-select a well-connected node by default
#endif

// Helper: Timer
using Clock = std::chrono::high_resolution_clock;

// --- 1. Graph Loader (Reads Edge List -> CSR Format) ---
// Reads "u v" lines, handles comments, makes graph UNDIRECTED for better traversal
void load_graph_file(const std::string& filename, std::vector<long>& h_offsets, std::vector<int>& h_targets, long& num_nodes) {
    std::cout << "Reading graph from " << filename << "..." << std::endl;
    
    std::ifstream infile(filename);
    if (!infile.is_open()) {
        std::cerr << "Error: Could not open file " << filename << std::endl;
        exit(1);
    }

    std::vector<std::pair<int, int>> edges;
    int u, v;
    int max_id = 0;
    std::string line;

    // 1. Read Edges
    while (std::getline(infile, line)) {
        if (line.empty() || line[0] == '#') continue; // Skip comments
        std::stringstream ss(line);
        ss >> u >> v;
        
        // Add undirected edges (u->v and v->u) to ensure good connectivity
        edges.push_back({u, v});
        edges.push_back({v, u});

        max_id = std::max(max_id, std::max(u, v));
    }
    infile.close();

    num_nodes = max_id + 1;
    std::cout << "  Nodes: " << num_nodes << ", Edges (Directed): " << edges.size() << std::endl;

    // 2. Convert to CSR (Compressed Sparse Row)
    // Step A: Count degrees
    std::vector<int> degrees(num_nodes, 0);
    for (const auto& e : edges) {
        degrees[e.first]++;
    }

    // Step B: Build Offsets (Prefix Sum)
    h_offsets.resize(num_nodes + 1);
    h_offsets[0] = 0;
    for (long i = 0; i < num_nodes; ++i) {
        h_offsets[i+1] = h_offsets[i] + degrees[i];
    }

    // Step C: Fill Targets
    h_targets.resize(edges.size());
    // Copy offsets to use as current insert positions
    std::vector<long> current_pos = h_offsets; 

    for (const auto& e : edges) {
        int src = e.first;
        int dst = e.second;
        long pos = current_pos[src];
        h_targets[pos] = dst;
        current_pos[src]++;
    }

    std::cout << "  Graph converted to CSR format successfully.\n" << std::endl;
}

// Picks the node with the highest degree so BFS starts from a well-connected vertex.
int select_high_degree_start(const std::vector<long>& offsets) {
    if (offsets.size() < 2) return -1;

    long num_nodes = static_cast<long>(offsets.size()) - 1;
    long best_degree = -1;
    int best_node = -1;

    for (long node = 0; node < num_nodes; ++node) {
        long degree = offsets[node + 1] - offsets[node];
        if (degree > best_degree) {
            best_degree = degree;
            best_node = static_cast<int>(node);
        }
    }
    return best_node;
}

// --- 2. The BFS Algorithm ---
// Works on ANY memory pointer (DRAM or PMem)
long run_bfs(long num_nodes, const long* offsets, const int* targets, int start_node) {
    // Visited array is always in DRAM (we are testing graph traversal latency, not write latency)
    std::vector<bool> visited(num_nodes, false);
    std::queue<int> q;
    long visited_count = 0;

    q.push(start_node);
    visited[start_node] = true;
    visited_count++;

    while(!q.empty()) {
        int u = q.front();
        q.pop();

        // === The Critical Read ===
        // This part hits the specific memory tier (DRAM or PMem)
        long start_edge = offsets[u];
        long end_edge = offsets[u+1];

        for (long i = start_edge; i < end_edge; ++i) {
            int v = targets[i]; // Pointer Chase
            if (!visited[v]) {
                visited[v] = true;
                q.push(v);
                visited_count++;
            }
        }
        // =========================
    }
    return visited_count;
}

// --- 3. Benchmark Driver ---
void run_benchmarks(long n, const std::vector<long>& offsets, const std::vector<int>& targets) {
    auto has_neighbors = [&](int node) {
        if (node < 0) return false;
        long idx = static_cast<long>(node);
        if (idx + 1 >= static_cast<long>(offsets.size())) return false;
        return (offsets[idx + 1] - offsets[idx]) > 0;
    };

    int start_node = START_NODE;
    if (!has_neighbors(start_node)) {
        int fallback_node = select_high_degree_start(offsets);
        if (fallback_node < 0) {
            std::cerr << "Error: Graph appears to contain no edges; BFS benchmark cannot run." << std::endl;
            return;
        }

        if (START_NODE >= 0) {
            std::cerr << "Warning: Requested start node " << START_NODE
                      << " has no outgoing edges. Falling back to node " << fallback_node << "." << std::endl;
        }
        start_node = fallback_node;
    }

    long start_degree = offsets[start_node + 1] - offsets[start_node];
    std::cout << "Starting BFS from node " << start_node << " (degree " << start_degree << ")" << std::endl;

    // --- DRAM Test ---
    std::cout << "[DRAM Benchmark]" << std::endl;
    auto start_dram = Clock::now();
    long visited_dram = run_bfs(n, offsets.data(), targets.data(), start_node);
    auto end_dram = Clock::now();
    double time_dram = std::chrono::duration<double>(end_dram - start_dram).count();
    std::cout << "  Visited: " << visited_dram << "\n  Time:    " << time_dram << " s\n" << std::endl;

    // --- PMem Test ---
    std::cout << "[PMem Benchmark]" << std::endl;
    size_t total_size = (offsets.size() * sizeof(long)) + (targets.size() * sizeof(int));
    
    size_t mapped_len;
    int is_pmem;
    char* pmem_addr = (char*)pmem_map_file(PMEM_PATH, total_size, 
        PMEM_FILE_CREATE, 0666, &mapped_len, &is_pmem);
    
    if (!pmem_addr) { perror("PMem Map Failed"); exit(1); }

    // Pointers
    long* p_offsets = (long*)pmem_addr;
    int* p_targets = (int*)(pmem_addr + (offsets.size() * sizeof(long)));

    // Ingest Data (Not timed)
    std::cout << "  (Persisting graph to PMem...)" << std::endl;
    pmem_memcpy_persist(p_offsets, offsets.data(), offsets.size() * sizeof(long));
    pmem_memcpy_persist(p_targets, targets.data(), targets.size() * sizeof(int));

    // Run BFS on PMem Pointers
    auto start_pmem = Clock::now();
    long visited_pmem = run_bfs(n, p_offsets, p_targets, start_node);
    auto end_pmem = Clock::now();
    
    double time_pmem = std::chrono::duration<double>(end_pmem - start_pmem).count();
    std::cout << "  Visited: " << visited_pmem << "\n  Time:    " << time_pmem << " s" << std::endl;

    // Result
    std::cout << "\n[Result]" << std::endl;
    std::cout << "  Factor: DRAM is " << time_pmem / time_dram << "x faster than PMem for Graph Traversal." << std::endl;

    pmem_unmap(pmem_addr, mapped_len);
}

int main() {
    // 1. Prepare Data
    std::vector<long> offsets;
    std::vector<int> targets;
    long num_nodes;

    // Hardcoded check for safety
    struct stat buffer;
    if (stat(GRAPH_FILE, &buffer) != 0) {
        std::cerr << "Dataset not found! Please run:\n"
                  << "wget https://snap.stanford.edu/data/facebook_combined.txt.gz\n"
                  << "gunzip facebook_combined.txt.gz" << std::endl;
        return 1;
    }

    load_graph_file(GRAPH_FILE, offsets, targets, num_nodes);

    // 2. Run
    run_benchmarks(num_nodes, offsets, targets);

    return 0;
}