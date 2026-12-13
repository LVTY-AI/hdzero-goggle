#!/usr/bin/env bash
# Run every host unit test suite and report all failures at the end.
cd "$(dirname "$0")/.." || exit 1
failed=()
for makefile in test/*/Makefile; do
    echo "== ${makefile%/Makefile}"
    make -C "${makefile%/Makefile}" run || failed+=("${makefile%/Makefile}")
done
for script in test/safety/*.py; do
    echo "== $script"
    python3 "$script" || failed+=("$script")
done
if (( ${#failed[@]} )); then
    printf 'FAILED: %s\n' "${failed[@]}"
    exit 1
fi
