#!/bin/sh
# Organic Synthesis Planner - runner container entrypoint (OSP-COMPUTE-05).
# SPDX-License-Identifier: Apache-2.0
#
# Environment:
#   OSP_SERVER          coordinator host:port (empty = find it by discovery)
#   OSP_RUNNER_ID       runner name shown on the coordinator (default: hostname)
#   OSP_ANNOUNCE_TO     extra unicast targets for announcements (comma list),
#                       e.g. the coordinator's IP when broadcasts cannot leave
#                       the container network
#   OSP_THREADS         CPU threads for calculations (default: all)
#   OSP_PAIR_CODE       one-time PIN from the coordinator's "Add runner"; without
#                       it (and without a token) the runner asks to join and waits
#                       for Accept in the Servers tab
#   OSP_WORKER_TOKEN_FILE / OSP_WORKER_TOKEN   join token; the Docker secret
#                       /run/secrets/osp_worker_token is used when present,
#                       otherwise the paired token in /home/osp/.config/osp
# Any other command runs instead of the runner (e.g. `osp_cli --discover 10`).
set -eu
if [ -z "${OSP_WORKER_TOKEN:-}" ] && [ -z "${OSP_WORKER_TOKEN_FILE:-}" ] \
   && [ -r /run/secrets/osp_worker_token ]; then
  export OSP_WORKER_TOKEN_FILE=/run/secrets/osp_worker_token
fi
: "${OSP_WORKER_TOKEN_FILE:=/home/osp/.config/osp/worker-token}"
export OSP_WORKER_TOKEN_FILE
if [ "$#" -gt 0 ]; then
  exec "$@"
fi
set -- osp_cli --runner --id "${OSP_RUNNER_ID:-$(hostname)}"
[ -n "${OSP_SERVER:-}" ] && set -- "$@" --server "$OSP_SERVER"
[ -n "${OSP_ANNOUNCE_TO:-}" ] && set -- "$@" --announce-to "$OSP_ANNOUNCE_TO"
[ -n "${OSP_THREADS:-}" ] && set -- "$@" --threads "$OSP_THREADS"
exec "$@"
