# ORD snapshot manifest reader

The C++ reader loads the pinned Linux host ORD metadata from SNAPSHOT.json and
DATASETS.jsonl. It records the source, revision, and license and reports
metadata errors with the file, line where applicable, and field. The core
API is declared in src/core/osp/ord_snapshot.hpp.

## Manifest fields

- SNAPSHOT.json lists the repository, Hugging Face and GitHub revisions,
  license, and files. Each file entry has a relative path, byte count,
  SHA-256 digest, and a nullable remote LFS digest.
- DATASETS.jsonl lists the dataset ID, name, description, relative path,
  source, byte count, record count, SHA-256 digest, and remote LFS digest.
  Each nonblank line describes one dataset.

The reader checks required fields, nonnegative counts, digest syntax,
unique identities and paths, and the pinned CC BY-SA 4.0 license label.
It compares the recorded size and digests across manifests for each dataset
path. A missing remote LFS digest in the snapshot remains unknown. File
contents and reaction records are outside the reader's scope.

## Verification

On Linux host, the Linux Release build and CTest passed with the included
synthetic fixtures. A separate local read of the original Linux host manifests
found 97 file entries, 94 dataset rows, and zero cross-manifest mismatches.
The original manifests stay outside the checkout. Windows validation is pending.

Run the test suite with the normal CMake entry points.

\`\`\`sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
\`\`\`
