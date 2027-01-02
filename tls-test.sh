#!/bin/bash
# Tests https on this computer, in a container: nets (built for it) against
# made-up good and bad servers. Needs ./userland.sh first (lwIP, BearSSL).
# Arguments: real https:// addresses to fetch as well.
cd "$(dirname "$0")"
docker run --rm --user root --cap-add NET_ADMIN --cap-add SYS_ADMIN --security-opt apparmor=unconfined --device /dev/net/tun \
  -v "${WORKVOL:-dsl-work}:/home/build/work:ro" -v "$PWD/userland:/userland:ro" \
  -v "$PWD/docker:/scripts:ro" dsl-build bash /userland/tests/tls/run.sh "$@"
