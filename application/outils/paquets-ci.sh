#!/usr/bin/env bash
# Acquire just the requested tools on the pinned ubuntu-24.04 GitHub runner.
# Slow mirrors can be retried safely before dpkg starts installing anything.
set -euo pipefail
sources_file="${RUNNER_TEMP:?}/sandboxer-ubuntu.list"
apt_options=(-o "Dir::Etc::sourcelist=$sources_file" -o Dir::Etc::sourceparts=-
             -o Acquire::Languages=none -o Acquire::Retries=1
             -o Acquire::https::Timeout=15 -o Dpkg::Use-Pty=0)
for mirror in archive.ubuntu.com azure.archive.ubuntu.com; do
    for suite in noble noble-updates noble-security; do
        printf 'deb [arch=amd64 signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg] https://%s/ubuntu %s main universe\n' "$mirror" "$suite"
    done > "$sources_file"
    if timeout 150s sudo apt-get "${apt_options[@]}" update -q &&
       timeout 180s sudo apt-get "${apt_options[@]}" install --download-only --no-install-recommends -y "$@"; then
        sudo apt-get "${apt_options[@]}" install --no-download --no-install-recommends -y "$@"
        exit 0
    fi
done
exit 1
