// Organic Synthesis Planner - native CUDA probe seam (OSP-COMPUTE-01).
// SPDX-License-Identifier: Apache-2.0
//
// Optional native CUDA device probe. The default CPU-only build compiles the
// fallback translation unit (cuda_probe.cpp), which provides no native probe
// and keeps the core fully offline and portable with zero CUDA linkage. When
// the project is configured with OSP_WITH_CUDA=ON and a CUDA Toolkit plus a
// CUDA compiler are found, the native translation unit (cuda_probe.cu)
// is compiled instead and queries the CUDA runtime for device facts.
//
// Both builds share this header and the injected CudaProbe hook from
// scheduler.hpp, so capability checks (probe_cuda) and CPU-fallback
// decisions (decide_acceleration) stay identical and deterministic. The
// native probe returns device facts only (name, compute capability,
// memory, clocks) - never chemistry results - and never throws: an
// unresponsive runtime yields nullopt (ProbeFailed), zero devices yields an
// empty list (NotInstalled).
#pragma once

#include <string_view>

#include "core/osp/scheduler.hpp"

namespace osp {

// Native CUDA probe hook for probe_cuda(). Empty when this build has no
// native CUDA support (OSP_WITH_CUDA=OFF or toolkit absent); a runtime
// query otherwise. The returned hook never throws.
[[nodiscard]] CudaProbe native_cuda_probe();

// Human-readable provenance for the native probe in this build. Always
// states whether native CUDA was compiled in.
[[nodiscard]] std::string_view native_cuda_probe_provenance() noexcept;

}  // namespace osp
