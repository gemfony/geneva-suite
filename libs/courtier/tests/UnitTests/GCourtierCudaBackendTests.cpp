/********************************************************************************
 *
 * This file is part of the Geneva library collection. The following license
 * applies to this file:
 *
 * ------------------------------------------------------------------------------
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *    http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 * ------------------------------------------------------------------------------
 *
 * Note that other files in the Geneva library collection may use a different
 * license. Please see the licensing information in each file.
 *
 ********************************************************************************
 *
 * See the NOTICE file in the top-level directory of the Geneva library
 * collection for a list of contributors and copyright information.
 *
 ********************************************************************************/

/**
 * Tests of the CUDA backend of the batch consumer, built only with it. The case tagged [cuda]
 * needs no device; the cases tagged [device] run kernels on a device and are registered
 * (GCourtierCudaDeviceTests) only where the host has one.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "GDemoProcessingContainers.hpp"
#include "courtier/GSubmissionPolicy.hpp" // the policy of waitForAll()
#include "courtier/batch/GBatchConsumerT.hpp"
#include "courtier/batch/GCUDABackendT.hpp"

using Gem::Courtier::GFaultyContainer;
using Gem::Courtier::makeBatch;
using Gem::Courtier::Batch::BatchView;
using Gem::Courtier::Batch::GBatchConsumerT;
using Gem::Courtier::Batch::GCUDABackendT;
using Gem::Courtier::Batch::GCUDAKernelNeedsI;
using Gem::Courtier::Batch::GEvaluationMarshallerIT;
using Gem::Courtier::Batch::KernelSpec;

namespace {

using item_ptr = std::unique_ptr<GFaultyContainer>;

/** @brief What a test's kernel asks of the problem; the test sets it between launches */
class GTestKernelNeeds final : public GCUDAKernelNeedsI {
public:
    [[nodiscard]] std::vector<std::string> kernelDefinitions() const override {
        return definitions;
    }
    [[nodiscard]] int parallelWorkPerItem() const override {
        return threads;
    }
    [[nodiscard]] std::size_t sharedMemoryPerBlock(std::size_t /*dim*/) const override {
        return shared;
    }
    [[nodiscard]] std::size_t scratchBytesPerItem(std::size_t /*dim*/) const override {
        return scratch;
    }

    std::vector<std::string> definitions; ///< The definitions of the kernel source
    int threads = 1;                      ///< The threads of an item
    std::size_t shared = 0;               ///< The dynamic shared memory of a block, in bytes
    std::size_t scratch = 0;              ///< The device memory of an item, in bytes
};

/**
 * @brief Evaluates @p n_items items of @p dim parameters on @p backend
 * @param backend The backend, its kernel acquired
 * @param params The parameters, row-major
 * @param n_items The items
 * @param dim The parameters of an item
 * @param constants The problem constants
 * @return One result per item
 */
std::vector<double> evaluateOn(
    GCUDABackendT<double> &backend,
    const std::vector<double> &params,
    std::size_t n_items,
    std::size_t dim,
    std::span<const std::byte> constants = {}
) {
    std::vector<double> results(n_items, -1.);
    std::vector<std::string> failures(n_items);
    backend.evaluate(
        BatchView<double>{
            .parameters = params,
            .n_items = n_items,
            .dim = dim,
            .constants = constants,
            .results = results,
            .n_results = 1,
            .failures = failures
        }
    );
    return results;
}

/**
 * @brief Writes a kernel source into the working directory
 * @param name The file's name
 * @param source The source
 * @return The file
 */
std::filesystem::path kernelFile(const std::string &name, const std::string &source) {
    const std::filesystem::path kernel = std::filesystem::current_path() / name;
    std::ofstream(kernel) << source;
    return kernel;
}

/**
 * @brief Marshals a GFaultyContainer as its stored number, asks for two preprocessor definitions
 * of the kernel and records the results it is given, in batch order.
 */
class GDefinitionsMarshaller final
  : public GEvaluationMarshallerIT<GFaultyContainer, double>
  , public GCUDAKernelNeedsI {
public:
    [[nodiscard]] std::size_t itemDimension(const item_ptr & /*item*/) const override {
        return 1;
    }
    [[nodiscard]] std::size_t resultsPerItem(const item_ptr & /*item*/) const override {
        return 1;
    }

    void pack(std::span<const item_ptr> items, std::vector<double> &parameters) const override {
        parameters.resize(items.size());
        for(std::size_t i = 0; i < items.size(); ++i) {
            items[i]->beginProcessing();
            parameters[i] = static_cast<double>(items[i]->get_stored_number());
        }
    }

    void unpack(
        std::span<const item_ptr> items,
        const BatchView<double> &batch,
        double evaluation_time
    ) const override {
        received.assign(batch.results.begin(), batch.results.end());
        for(const auto &item : items) {
            item->completeProcessing({true}, evaluation_time);
        }
    }

    [[nodiscard]] std::vector<std::string> kernelDefinitions() const override {
        return {"GEM_TEST_FACTOR=3", "GEM_TEST_FLAG"};
    }

    mutable std::vector<double> received; ///< The results of the last batch
};

} /* anonymous namespace */

// The backend names itself as the configuration names it, and is registered under that name for
// both scalars when the library is loaded. No device is needed to ask.
TEST_CASE(
    "courtier(cuda): the CUDA backend is registered under the name the configuration gives",
    "[courtier][cuda]"
) {
    using Gem::Courtier::Batch::backendProviderStore;
    CHECK(GCUDABackendT<double>().name() == "cuda");
    CHECK(backendProviderStore<double>()->contains("cuda"));
    CHECK(backendProviderStore<float>()->contains("cuda"));
}

// Each block of a launch gets the dynamic shared memory asked for (a kernel that writes the size
// its block got).
TEST_CASE(
    "courtier(cuda): the CUDA backend gives each block the shared memory asked for",
    "[courtier][cuda][device]"
) {
    const auto kernel = kernelFile("GCourtierSharedMemoryKernel.cu", R"(
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item) {
    extern __shared__ double cache[];
    unsigned int bytes = 0;
    asm("mov.u32 %0, %%dynamic_smem_size;" : "=r"(bytes));
    const int item = blockIdx.x;
    if(threadIdx.x == 0 && item < n_items) {
        cache[0] = bytes; // the memory is there
        results[item] = cache[0];
    }
}
)");
    GCUDABackendT<double> backend;
    GTestKernelNeeds needs;
    needs.threads = 32;
    backend.acquireKernel(KernelSpec{.path = kernel.string(), .block_x = 32}, needs);

    const std::vector<double> params(3, 0.);
    for(const std::size_t shared : {8UL, 4096UL, 40000UL}) {
        needs.shared = shared;
        CHECK(
            evaluateOn(backend, params, 3, 1) == std::vector<double>(3, static_cast<double>(shared))
        );
    }

    // A wave holds at least one item of the launch geometry, and fewer when each block asks for
    // more shared memory or each item for more threads
    const std::size_t small = backend.itemsPerWave(32, 8);
    CHECK(small >= 1);
    CHECK(backend.itemsPerWave(32, 40000) < small);
    CHECK(backend.itemsPerWave(1, 8) == 32 * small);
}

// Each launch reads the problem constants it is given, also when they lie where the previous
// launch's lay and have its size (guards against constants that are sent once and recognized by
// their address, so that new constants in a reused buffer go unseen).
TEST_CASE(
    "courtier(cuda): the CUDA backend reads changed problem constants at the same address",
    "[courtier][cuda][device]"
) {
    const auto kernel = kernelFile("GCourtierProblemConstantsKernel.cu", R"(
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item) {
    const int item = blockIdx.x * blockDim.x + threadIdx.x;
    if(item < n_items) {
        results[item] = reinterpret_cast<const double *>(pconst)[0];
    }
}
)");
    GCUDABackendT<double> backend;
    const GTestKernelNeeds needs;
    backend.acquireKernel(KernelSpec{.path = kernel.string(), .block_x = 32}, needs);

    const std::vector<double> params(2, 0.);
    std::vector<double> blob{1.};
    for(const double value : {1., 2., 2., 3.}) {
        blob[0] = value; // the same buffer, the same size
        CHECK(
            evaluateOn(backend, params, 2, 1, std::as_bytes(std::span(blob))) ==
            std::vector<double>(2, value)
        );
    }
}

// With more than one thread per item, each item gets one block of exactly that many threads,
// whatever block size the configuration sets, and the kernel joins the parts of its item inside
// the block in a fixed order.
TEST_CASE(
    "courtier(cuda): the CUDA backend launches one block per item with several threads per item",
    "[courtier][cuda][device]"
) {
    const auto kernel = kernelFile("GCourtierBlockPerItemKernel.cu", R"(
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item) {
    extern __shared__ double parts[];
    const int item = blockIdx.x;
    const int t = threadIdx.x;
    if(item >= n_items) {
        return;
    }
    parts[t] = params[item * dim] * (t + 1); // this thread's part of the item
    __syncthreads();
    for(int d = blockDim.x / 2; d > 0; d /= 2) { // a fixed tree
        if(t < d) {
            parts[t] += parts[t + d];
        }
        __syncthreads();
    }
    if(t == 0) {
        results[item] = parts[0];
    }
}
)");
    GCUDABackendT<double> backend;
    GTestKernelNeeds needs;
    KernelSpec spec{.path = kernel.string(), .block_x = 32}; // not the threads of an item
    backend.acquireKernel(spec, needs);

    // A block of the kernel may hold at least the threads below, and at most what a device allows
    CHECK(backend.maxThreadsPerBlock() >= 256);
    CHECK(backend.maxThreadsPerBlock() <= 1024);

    constexpr std::size_t N_ITEMS = 5;
    constexpr std::size_t DIM = 2;
    std::vector<double> params(N_ITEMS * DIM, 0.);
    for(std::size_t i = 0; i < N_ITEMS; ++i) {
        params[i * DIM] = static_cast<double>(i) + 1.;
    }
    for(const int threads : {64, 256}) {
        INFO(threads << " threads per item");
        needs.threads = threads;
        needs.shared = static_cast<std::size_t>(threads) * sizeof(double);
        const std::vector<double> results = evaluateOn(backend, params, N_ITEMS, DIM);
        for(std::size_t i = 0; i < N_ITEMS; ++i) {
            CHECK(results[i] == (static_cast<double>(i) + 1.) * threads * (threads + 1) / 2);
        }
    }

    // A wave is counted in the blocks actually launched: one per item, whatever block_x is set
    GCUDABackendT<double> other;
    spec.block_x = 1024;
    other.acquireKernel(spec, needs);
    for(const int threads : {64, 256}) {
        INFO(threads << " threads per item");
        const auto shared = static_cast<std::size_t>(threads) * sizeof(double);
        CHECK(backend.itemsPerWave(threads, shared) >= 1);
        CHECK(backend.itemsPerWave(threads, shared) == other.itemsPerWave(threads, shared));
    }
}

// Each item gets its own device memory of the size asked for, which one thread of the item writes
// and another reads after the block synchronized; a kernel that does not declare the two arguments
// of that memory runs unchanged.
TEST_CASE(
    "courtier(cuda): the CUDA backend gives each item the device memory asked for",
    "[courtier][cuda][device]"
) {
    const auto kernel = kernelFile("GCourtierScratchKernel.cu", R"(
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item,
    unsigned char *scratch, unsigned long long scratch_bytes_per_item) {
    const int item = blockIdx.x;
    if(item >= n_items) {
        return;
    }
    double *mine = reinterpret_cast<double *>(scratch + item * scratch_bytes_per_item);
    const unsigned long long n = scratch_bytes_per_item / sizeof(double);
    for(unsigned long long k = threadIdx.x; k < n; k += blockDim.x) {
        mine[k] = params[item * dim] + k;
    }
    __syncthreads();
    if(threadIdx.x == blockDim.x - 1) {
        double sum = 0.;
        for(unsigned long long k = 0; k < n; ++k) {
            sum += mine[k];
        }
        results[item] = sum;
    }
}
)");
    GCUDABackendT<double> backend;
    GTestKernelNeeds needs;
    needs.threads = 64;
    backend.acquireKernel(KernelSpec{.path = kernel.string()}, needs);

    constexpr std::size_t N_ITEMS = 4;
    std::vector<double> params(N_ITEMS);
    for(std::size_t i = 0; i < N_ITEMS; ++i) {
        params[i] = 1000. * static_cast<double>(i + 1);
    }
    for(const std::size_t n : {1UZ, 300UZ, 5000UZ}) { // the buffer grows with the size asked for
        INFO(n << " doubles per item");
        needs.scratch = n * sizeof(double);
        const std::vector<double> results = evaluateOn(backend, params, N_ITEMS, 1);
        for(std::size_t i = 0; i < N_ITEMS; ++i) {
            const auto nd = static_cast<double>(n);
            CHECK(results[i] == 1000. * static_cast<double>(i + 1) * nd + nd * (nd - 1) / 2);
        }
    }

    // An allocation that fails leaves no capacity behind: a later, smaller batch gets memory again
    // instead of a null buffer that the larger capacity seemed to cover
    needs.scratch = std::size_t{1} << 50U;
    CHECK_THROWS(evaluateOn(backend, params, N_ITEMS, 1));
    needs.scratch = 300 * sizeof(double);
    const std::vector<double> after_failure = evaluateOn(backend, params, N_ITEMS, 1);
    for(std::size_t i = 0; i < N_ITEMS; ++i) {
        CHECK(after_failure[i] == 1000. * static_cast<double>(i + 1) * 300. + 300. * 299. / 2);
    }

    const auto plain = kernelFile("GCourtierNoScratchKernel.cu", R"(
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item) {
    const int item = blockIdx.x * blockDim.x + threadIdx.x;
    if(item < n_items) {
        results[item] = 2. * params[item * dim];
    }
}
)");
    GCUDABackendT<double> other;
    GTestKernelNeeds plain_needs;
    plain_needs.scratch = 64;
    other.acquireKernel(KernelSpec{.path = plain.string(), .block_x = 32}, plain_needs);
    CHECK(evaluateOn(other, params, N_ITEMS, 1) == std::vector<double>{2000., 4000., 6000., 8000.});
}

// The definitions the marshaller asks for reach the compilation of the kernel source, a name with
// a value and a name alone, through the consumer and the backend's configuration file; a prebuilt
// module cannot take them and is refused.
TEST_CASE(
    "courtier(cuda): the marshaller's kernel definitions reach the compiled kernel",
    "[courtier][cuda][device]"
) {
    using Catch::Matchers::ContainsSubstring;
    const auto kernel = kernelFile("GCourtierDefinitionsKernel.cu", R"(
#ifndef GEM_TEST_FACTOR
#define GEM_TEST_FACTOR 1
#endif
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item) {
    const int item = blockIdx.x * blockDim.x + threadIdx.x;
    if(item < n_items) {
        double r = params[item * dim] * GEM_TEST_FACTOR;
#ifdef GEM_TEST_FLAG
        r += 0.5;
#endif
        results[item] = r;
    }
}
)");
    const std::filesystem::path config =
        std::filesystem::current_path() / "GCourtierDefinitionsBackend.json";
    std::ofstream(config) << R"({ "kernel_path": { "value": ")" << kernel.string()
                          << R"(" }, "block_x": { "value": 32 } })";

    auto owned_marshaller = std::make_unique<GDefinitionsMarshaller>();
    const auto *const marshaller = owned_marshaller.get(); // the consumer owns it
    GBatchConsumerT<GFaultyContainer, double> consumer(
        std::move(owned_marshaller),
        std::make_unique<GCUDABackendT<double>>(config)
    );
    std::vector<item_ptr> batch = makeBatch(4, 1);
    consumer.processBatch(
        std::span<item_ptr>(batch.data(), batch.size()),
        Gem::Courtier::waitForAll()
    );
    CHECK(consumer.activeBackendName() == "cuda");
    REQUIRE(marshaller->received.size() == batch.size());
    for(std::size_t i = 0; i < batch.size(); ++i) {
        CHECK(
            marshaller->received[i] == static_cast<double>(batch[i]->get_stored_number()) * 3 + 0.5
        );
    }

    GCUDABackendT<double> backend;
    GTestKernelNeeds needs;
    needs.definitions = {"GEM_TEST_FLAG"};
    const KernelSpec prebuilt{
        .path = (std::filesystem::current_path() / "GCourtierDefinitionsKernel.ptx").string(),
        .definitions = needs.definitions
    };
    CHECK_THROWS_WITH(
        backend.acquireKernel(prebuilt, needs),
        ContainsSubstring("cannot take the 1 preprocessor definition(s)")
    );
}

// A kernel with several results per item gets their number as its last argument and writes them
// row-major; the backend reads all of them back (guards against a result buffer sized or read back
// for one result per item).
TEST_CASE(
    "courtier(cuda): the CUDA backend reads several results per item",
    "[courtier][cuda][device]"
) {
    const auto kernel = kernelFile("GCourtierResultsKernel.cu", R"(
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item,
    unsigned char *scratch, unsigned long long scratch_bytes_per_item, int n_results) {
    const int item = blockIdx.x * blockDim.x + threadIdx.x;
    if(item < n_items) {
        for(int k = 0; k < n_results; ++k) {
            results[item * n_results + k] = params[item] + 10. * k;
        }
    }
}
)");
    GCUDABackendT<double> backend;
    const GTestKernelNeeds needs;
    backend.acquireKernel(KernelSpec{.path = kernel.string(), .block_x = 32}, needs);

    const std::vector<double> params{1., 2., 3., 4., 5.};
    for(const std::size_t n_results : {1UL, 3UL}) {
        std::vector<double> results(params.size() * n_results, -1.);
        std::vector<std::string> failures(params.size());
        backend.evaluate(
            BatchView<double>{
                .parameters = params,
                .n_items = params.size(),
                .dim = 1,
                .constants = {},
                .results = results,
                .n_results = n_results,
                .failures = failures
            }
        );
        std::vector<double> expected;
        for(const double value : params) {
            for(std::size_t k = 0; k < n_results; ++k) {
                expected.push_back(value + 10. * static_cast<double>(k));
            }
        }
        CHECK(results == expected);
        CHECK(failures == std::vector<std::string>(params.size()));
    }
}

// A kernel that does not declare n_results writes one result per item: with several results per
// item it is refused before the launch, rather than writing the results of item i where those of
// an earlier item are read (guards against results of other items, silently)
TEST_CASE(
    "courtier(cuda): a kernel without n_results is refused for several results per item",
    "[courtier][cuda][device]"
) {
    const auto kernel = kernelFile("GCourtierOneResultKernel.cu", R"(
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item,
    unsigned char *scratch, unsigned long long scratch_bytes_per_item) {
    const int item = blockIdx.x * blockDim.x + threadIdx.x;
    if(item < n_items) {
        results[item] = params[item];
    }
}
)");
    GCUDABackendT<double> backend;
    const GTestKernelNeeds needs;
    backend.acquireKernel(KernelSpec{.path = kernel.string(), .block_x = 32}, needs);

    const std::vector<double> params{1., 2., 3.};
    std::vector<std::string> failures(params.size());
    std::vector<double> results(params.size() * 3, -1.);
    const auto batch_of = [&](std::size_t n_results) {
        return BatchView<double>{
            .parameters = params,
            .n_items = params.size(),
            .dim = 1,
            .constants = {},
            .results = results,
            .n_results = n_results,
            .failures = failures
        };
    };
    CHECK_THROWS_WITH(
        backend.evaluate(batch_of(3)),
        Catch::Matchers::ContainsSubstring("does not declare its argument int n_results")
    );
    // One result per item needs no n_results
    backend.evaluate(batch_of(1));
    CHECK(std::vector<double>(results.begin(), results.begin() + 3) == params);
}
