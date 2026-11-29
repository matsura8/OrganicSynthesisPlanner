// Organic Synthesis Planner - native CUDA device probe (OSP-COMPUTE-01).
// SPDX-License-Identifier: Apache-2.0
//
// Compiled only when OSP_WITH_CUDA=ON and a CUDA Toolkit plus CUDA compiler
// were found (see src/core/CMakeLists.txt). Queries the CUDA runtime for
// device facts via cudaGetDeviceCount/cudaGetDeviceProperties. Returns
// device facts only - never chemistry results - and never throws: runtime
// errors yield nullopt (reported as ProbeFailed), zero devices yield an
// empty list (NotInstalled).
#include "core/osp/cuda_probe.hpp"

#include <cuda_runtime.h>

namespace osp {
namespace {

std::optional<std::vector<CudaDeviceInfo>> query_devices() noexcept {
    try {
        int count = 0;
        if (cudaGetDeviceCount(&count) != cudaSuccess) return std::nullopt;
        if (count <= 0) return std::vector<CudaDeviceInfo>{};
        std::vector<CudaDeviceInfo> out;
        out.reserve(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i) {
            cudaDeviceProp prop{};
            if (cudaGetDeviceProperties(&prop, i) != cudaSuccess) continue;
            CudaDeviceInfo info;
            info.index = i;
            info.name = prop.name;
            info.major = prop.major;
            info.minor = prop.minor;
            info.total_memory_bytes =
                static_cast<std::uint64_t>(prop.totalGlobalMem);
            info.multiprocessors = prop.multiProcessorCount;
            info.clock_khz = prop.clockRate;
            out.push_back(std::move(info));
        }
        return out;
    } catch (...) {
        return std::nullopt;
    }
}

}  // namespace

CudaProbe native_cuda_probe() {
    return CudaProbe{[] { return query_devices(); }};
}

std::string_view native_cuda_probe_provenance() noexcept {
    return "native CUDA probe via cudaGetDeviceCount/"
           "cudaGetDeviceProperties (OSP_WITH_CUDA=ON)";
}

}  // namespace osp
