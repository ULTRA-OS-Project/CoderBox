#!/usr/bin/env bash
# The Debian / Ubuntu packages a Linux CI job needs, installed only when
# missing: a runner that has them all - one of CoderBox's own
# (CODERBOX_LINUX_RUNNER) set up beforehand - needs neither apt nor sudo.
#
#   .github/install-linux-packages.sh <package>...
#
# Missing ones are installed with apt-get: as root, or through sudo where it
# asks no password. Where neither can be, the job fails naming the packages
# to install on the runner.
set -euo pipefail

missing=()
if command -v dpkg-query >/dev/null 2>&1; then
    for package in "$@"; do
        status=$(dpkg-query -W -f='${Status}' "$package" 2>/dev/null || true)
        [[ "$status" == "install ok installed" ]] || missing+=("$package")
    done
else
    echo "::error::No dpkg on this runner: the CI jobs need Debian or Ubuntu packages: $*"
    exit 1
fi

if [[ ${#missing[@]} -eq 0 ]]; then
    echo "All installed: $*"
    exit 0
fi

echo "To install: ${missing[*]}"
if [[ $(id -u) -eq 0 ]]; then
    as_root=()
elif command -v sudo >/dev/null 2>&1 && sudo -n true 2>/dev/null; then
    as_root=(sudo)
else
    echo "::error::Missing on this runner, which has no sudo without a password: ${missing[*]} - install them on it (apt-get install ${missing[*]})"
    exit 1
fi
export DEBIAN_FRONTEND=noninteractive
"${as_root[@]}" apt-get update
"${as_root[@]}" apt-get install -y --no-install-recommends "${missing[@]}"
