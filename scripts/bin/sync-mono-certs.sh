#!/usr/bin/env bash
# shellcheck source-path=SCRIPTDIR
set -eEuo pipefail

# Populate Mono's BoringSSL (btls) trust store from the system CA bundle.
# The btls provider does not read /etc/ssl/certs; it reads PEM files named
# <subject-hash>.0 from /usr/share/.mono/new-certs/Trust. Ubuntu 26.04 ships
# no cert-sync/ca-certificates-mono to do this, so sync manually.
# This mirrors what Mono's cert-sync tool does for the btls machine store.

work_dir=""

function main() {
  local bundle="${MONO_CERT_BUNDLE:-/etc/ssl/certs/ca-certificates.crt}"
  local trust_dir="${MONO_TRUST_DIR:-/usr/share/.mono/new-certs/Trust}"

  if [ ! -f "${bundle}" ]; then
    echo "error: CA bundle not found: ${bundle}" >&2
    return 1
  fi

  mkdir -p "${trust_dir}" 2>/dev/null || sudo mkdir -p "${trust_dir}"

  work_dir="$(mktemp -d)"
  trap 'rm -rf "${work_dir}"' EXIT

  # Split the concatenated PEM bundle into one file per certificate.
  awk -v dest="${work_dir}" '
    /-----BEGIN CERTIFICATE-----/ { n++ }
    n > 0 { print > (dest "/cert-" n ".pem") }
  ' "${bundle}"

  local cert hash dest_file
  for cert in "${work_dir}"/*.pem; do
    hash="$(openssl x509 -in "${cert}" -noout -hash)"
    dest_file="${trust_dir}/${hash}.0"
    # Match cert-sync: first certificate for a given subject hash wins.
    if [ ! -f "${dest_file}" ]; then
      cp "${cert}" "${dest_file}" 2>/dev/null || sudo cp "${cert}" "${dest_file}"
    fi
  done

  local count
  count="$(find "${trust_dir}" -maxdepth 1 -name '*.0' -type f | wc -l)"
  if [ "${count}" -eq 0 ]; then
    echo "error: no certificates installed into ${trust_dir}" >&2
    return 1
  fi

  # Sanity check: every installed file must parse as a certificate.
  for dest_file in "${trust_dir}"/*.0; do
    openssl x509 -in "${dest_file}" -noout -subject >/dev/null
  done

  echo "Synced ${count} root certificates into ${trust_dir}"
}

main "$@"
