#include <iostream>
#include <chrono>
#include <vector>
#include <random>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <libpmem.h>

// Configuration
#ifndef PMEM_PATH
#define PMEM_PATH "/mnt/pmem0/bench_file.dat" // Change to your mount path
#endif
#define DATA_SIZE (1024 * 1024 * 1024)        // 1 GB for throughput
#define OPS_COUNT 1000000                     // 1 Million ops for latency

// Helper for timing
using Clock = std::chrono::high_resolution_clock;

void print_result(std::string test, double dram_val, double pmem_val, std::string unit) {
    std::cout << "[Test: " << test << "]\n";
    std::cout << "  DRAM: " << dram_val << " " << unit << "\n";
    std::cout << "  PMem: " << pmem_val << " " << unit << "\n";
    std::cout << "  Factor: DRAM is " << (pmem_val > dram_val ? pmem_val/dram_val : dram_val/pmem_val) 
              << "x " << (dram_val < pmem_val ? "faster" : "slower") << " (lower is better for time)\n\n";
}

// --- Experiment 1: Random Write Latency (The Cons) ---
void test_latency() {
    std::cout << "Running Experiment 1: Random Write Latency...\n";
    
    // 1. Setup DRAM
    char* dram_arr = (char*)malloc(DATA_SIZE);
    memset(dram_arr, 0, DATA_SIZE);

    // 2. Setup PMem
    size_t mapped_len;
    int is_pmem;
    char* pmem_arr = (char*)pmem_map_file(PMEM_PATH, DATA_SIZE, 
                                          PMEM_FILE_CREATE, 0666, &mapped_len, &is_pmem);
    if (!pmem_arr) { perror("PMem map failed"); exit(1); }

    // Generate random indices
    std::vector<size_t> indices(OPS_COUNT);
    for(int i=0; i<OPS_COUNT; i++) indices[i] = rand() % (DATA_SIZE - 1);

    // Measure DRAM
    auto start = Clock::now();
    for(size_t idx : indices) dram_arr[idx] = 'A';
    double dram_time = std::chrono::duration<double>(Clock::now() - start).count();

    // Measure PMem (Includes persistence overhead!)
    start = Clock::now();
    for(size_t idx : indices) {
        pmem_arr[idx] = 'B';
        pmem_persist(&pmem_arr[idx], 1); // The cost of persistence
    }
    double pmem_time = std::chrono::duration<double>(Clock::now() - start).count();

    print_result("Random Write Latency (1M Ops)", dram_time, pmem_time, "seconds");

    // Cleanup
    free(dram_arr);
    pmem_unmap(pmem_arr, mapped_len);
}

// --- Experiment 2: Throughput/Bandwidth (The Cons) ---
void test_throughput() {
    std::cout << "Running Experiment 2: Sequential Write Throughput (memcpy)...\n";
    
    char* src_data = (char*)malloc(DATA_SIZE); // Source data to copy
    memset(src_data, 'X', DATA_SIZE);

    // DRAM Destination
    char* dram_dest = (char*)malloc(DATA_SIZE);
    
    // PMem Destination
    size_t len; int is_pmem;
    char* pmem_dest = (char*)pmem_map_file(PMEM_PATH, DATA_SIZE, 
                                           PMEM_FILE_CREATE, 0666, &len, &is_pmem);

    // Measure DRAM Copy
    auto start = Clock::now();
    memcpy(dram_dest, src_data, DATA_SIZE);
    double dram_time = std::chrono::duration<double>(Clock::now() - start).count();

    // Measure PMem Copy (using pmem_memcpy_persist)
    start = Clock::now();
    pmem_memcpy_persist(pmem_dest, src_data, DATA_SIZE);
    double pmem_time = std::chrono::duration<double>(Clock::now() - start).count();

    // Convert to GB/s
    double dram_bw = (DATA_SIZE / (1024.0*1024.0*1024.0)) / dram_time;
    double pmem_bw = (DATA_SIZE / (1024.0*1024.0*1024.0)) / pmem_time;

    std::cout << "[Test: Sequential Bandwidth]\n";
    std::cout << "  DRAM: " << dram_bw << " GB/s\n";
    std::cout << "  PMem: " << pmem_bw << " GB/s\n\n";

    free(src_data); free(dram_dest); pmem_unmap(pmem_dest, len);
}

// --- Experiment 3: Data Recovery Time (The Pros) ---
void test_recovery() {
    std::cout << "Running Experiment 3: Data Recovery/Loading Time...\n";

    // 1. Simulate "Crash Recovery" for DRAM (Must read from Disk)
    // We'll read the file we created on the PMem drive, treating it as a generic SSD file
    auto start = Clock::now();
    int fd = open(PMEM_PATH, O_RDONLY);
    char* dram_buffer = (char*)malloc(DATA_SIZE);
    read(fd, dram_buffer, DATA_SIZE); // The cost of reading disk to RAM
    close(fd);
    double dram_time = std::chrono::duration<double>(Clock::now() - start).count();
    free(dram_buffer);

    // 2. Simulate "Crash Recovery" for PMem (Just Map it)
    start = Clock::now();
    size_t len; int is_pmem;
    // Mapping is instant; data is already there
    char* pmem_map = (char*)pmem_map_file(PMEM_PATH, DATA_SIZE, 
                                          0, 0666, &len, &is_pmem);
    double pmem_time = std::chrono::duration<double>(Clock::now() - start).count();
    if(pmem_map) pmem_unmap(pmem_map, len);

    print_result("1GB Graph Load Time", dram_time, pmem_time, "seconds");
}

int main() {
    std::cout << "=== PMem vs DRAM Characteristics Microbenchmark ===\n";
    std::cout << "Targeting PMem Path: " << PMEM_PATH << "\n\n";

    test_latency();
    test_throughput();
    test_recovery();

    return 0;
}