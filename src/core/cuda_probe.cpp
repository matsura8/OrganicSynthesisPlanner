// Organic Synthesis Planner - CPU-only CUDA probe fallback (OSP-COMPUTE-01).
// SPDX-License-Identifier: Apache-2.0
//
// Compiled when OSP_WITH_CUDA=OFF (the default) or when no CUDA Toolkit was
// found. Provides no native probe so the core stays dependency-free,
// offline and portable. Capability discovery still works through injected
// CudaProbe hooks (tests) and reports NotProbed when no hook is given.
#include "core/osp/cuda_probe.hpp"

namespace osp {

CudaProbe native_cuda_probe() {
    // No native runtime linked: return an empty hook so probe_cuda() reports
    // NotProbed explicitly (never assumed).
    return CudaProbe{};
}

std::string_view native_cuda_probe_provenance() noexcept {
    return "native CUDA probe not compiled (OSP_WITH_CUDA=OFF): CPU-only "
           "build, capability detection through injected probes only";
}

}  // namespace osp
