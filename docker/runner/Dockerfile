# Organic Synthesis Planner - compute runner image with CUDA/GPU support
# (OSP-COMPUTE-05). See docs/RUNNER-DOCKER.md.
# SPDX-License-Identifier: Apache-2.0
#
#   docker build -f docker/runner/Dockerfile -t osp-runner:cuda .
#   docker build -f docker/runner/Dockerfile --build-arg WITH_GPU=0 -t osp-runner:cpu .
#
# Contents: osp_cli (runner mode) built from this repository, xtb, tblite,
# PySCF + geomeTRIC + pyscf-dispersion and, with WITH_GPU=1, GPU4PySCF +
# CuPy on the NVIDIA CUDA runtime. No secrets are baked in: the runner pairs
# (OSP_PAIR_CODE or Accept in the Servers tab) and keeps its own token in the
# /home/osp/.config/osp volume, or a token is supplied as a Docker secret.

ARG CUDA_VERSION=12.6.3
ARG UBUNTU_VERSION=24.04

# ---------- build osp_cli ----------
FROM ubuntu:${UBUNTU_VERSION} AS build
RUN apt-get update \
 && apt-get install -y --no-install-recommends build-essential cmake ninja-build ca-certificates \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY CMakeLists.txt LICENSE NOTICE README.md PLAN.md READY_TO_CONNECT.md ./
COPY docs docs
COPY tools/export_routes.cpp tools/
# OSP-RXN-02: the reaction-assessment scripts and their training table are
# installed by CMake, so the build needs them.
COPY tools/rxnmodel tools/rxnmodel
COPY data/rxnmodel data/rxnmodel
COPY src src
COPY third_party third_party
RUN cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DOSP_BUILD_GUI=OFF -DOSP_WITH_RDKIT=OFF \
          -DOSP_BUILD_TESTS=OFF -DOSP_BUNDLE_REACTION_DB=OFF \
 && cmake --build build \
 && cmake --install build --prefix /opt/osp

# ---------- runtime ----------
FROM nvidia/cuda:${CUDA_VERSION}-runtime-ubuntu${UBUNTU_VERSION} AS runtime
ARG WITH_GPU=1
ARG MICROMAMBA_VERSION=1.5.10
LABEL org.opencontainers.image.title="osp-runner" \
      org.opencontainers.image.description="Organic Synthesis Planner compute runner (xtb, tblite, PySCF, GPU4PySCF)" \
      org.opencontainers.image.licenses="Apache-2.0"
RUN apt-get update \
 && apt-get install -y --no-install-recommends ca-certificates curl bzip2 libgomp1 \
 && rm -rf /var/lib/apt/lists/*
# Engines from conda-forge in their own prefix.
RUN curl -fsSL "https://micro.mamba.pm/api/micromamba/linux-64/${MICROMAMBA_VERSION}" \
      | tar -xj -C /usr/local bin/micromamba \
 && MAMBA_ROOT_PREFIX=/opt/mamba micromamba create -y -p /opt/engines -c conda-forge \
      python=3.12 "xtb>=6.7" "tblite>=0.4" pyscf geometric \
 && /opt/engines/bin/pip install --no-cache-dir pyscf-dispersion \
 && MAMBA_ROOT_PREFIX=/opt/mamba micromamba clean -a -y \
 && rm -rf /opt/mamba/pkgs
# GPU4PySCF + CuPy use the CUDA libraries of the base image; CuPy's run-time
# kernel compiler needs the CUDA headers and NVRTC from the NVIDIA wheels. GPU4PySCF loads
# libcusolver by its unversioned name from site-packages/nvidia/cusolver/lib.
RUN if [ "$WITH_GPU" = "1" ]; then \
      /opt/engines/bin/pip install --no-cache-dir gpu4pyscf-cuda12x "cupy-cuda12x[ctk]" \
           nvidia-cuda-runtime-cu12 nvidia-cuda-nvrtc-cu12 \
      && site=$(/opt/engines/bin/python -c 'import site; print(site.getsitepackages()[0])') \
      && mkdir -p "$site/nvidia/cusolver/lib" \
      && ln -sf "$(ls /usr/local/cuda/lib64/libcusolver.so.* | head -n1)" "$site/nvidia/cusolver/lib/libcusolver.so"; \
    fi
COPY --from=build /opt/osp /opt/osp
COPY docker/runner/entrypoint.sh /usr/local/bin/osp-runner-entrypoint
RUN chmod 0755 /usr/local/bin/osp-runner-entrypoint \
 && useradd --system --create-home --uid 10001 osp \
 && install -d -m 0700 -o osp -g osp /home/osp/.config/osp
ENV PATH=/opt/osp/bin:/opt/engines/bin:$PATH \
    OSP_XTB=/opt/engines/bin/xtb \
    OSP_TBLITE=/opt/engines/bin/tblite \
    OSP_PYSCF_PYTHON=/opt/engines/bin/python \
    OSP_PYSCF_RUNNER=/opt/osp/share/osp/engines/osp_pyscf_runner.py \
    OSP_IN_CONTAINER=1 \
    PYTHONNOUSERSITE=1 \
    OMP_STACKSIZE=1G \
    NVIDIA_DRIVER_CAPABILITIES=compute,utility
USER osp
WORKDIR /home/osp
# A paired runner keeps its own token here: mount a volume to keep it.
VOLUME ["/home/osp/.config/osp"]
ENTRYPOINT ["/usr/local/bin/osp-runner-entrypoint"]
