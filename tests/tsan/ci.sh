#!/usr/bin/env bash
# TSan in CI (design 0032): ci.yml's tsan job and tsan.yml's weekly run (design 0097).
# Runs tests/tsan/run.py in the image asked for ($TAG), or else a branch's own image, named
# as tsan-image.yml names it, if the branch changed the image; else master's.
set -euo pipefail
repo="ghcr.io/${GITHUB_REPOSITORY_OWNER,,}/sonde-tsan-qt"
if [ -z "${TAG:-}" ]; then
  TAG=6.8.5
  # A pull request's branch is GITHUB_HEAD_REF; a push's is GITHUB_REF_NAME.
  branch="${GITHUB_HEAD_REF:-$GITHUB_REF_NAME}"
  if [ "$branch" != master ]; then
    own="$TAG-$(echo "$branch" | tr -c 'A-Za-z0-9_.\n-' - | cut -c1-80)"
    if docker manifest inspect "$repo:$own" > /dev/null 2>&1; then
      TAG="$own"
    fi
  fi
fi
python3 tests/tsan/run.py --image "$repo:$TAG"
