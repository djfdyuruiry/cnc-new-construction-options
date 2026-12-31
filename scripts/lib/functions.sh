#! /usr/bin/env bash
# shellcheck source-path=SCRIPTDIR
set -eEuo pipefail

lib_scripts_path="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

. "${lib_scripts_path}/vars.sh"

function resolve_data_path() {
  local variable="${1}"
  local default_value="${2}"

  if [ -z "${!variable:-}" ]; then
    load_env_file_if_present
  fi

  if [ -z "${!variable:-}" ]; then
    export "${variable}=${default_value}"
  fi
}

function error_and_exit() {
  log_error "$@"
  exit 1
}

# Check for a core dump from the most recent run of the given binary, when
# the process exited with a non-zero code. If one was captured by
# systemd-coredump, print a backtrace for it (via coredumpctl gdb) and save
# the output next to the binary. Never changes the caller's exit code.
function check_for_core_dump() {
  local binary_name="${1}"
  local exit_code="${2:-0}"
  local since_epoch="${3:-0}"

  if [ "${exit_code}" -eq 0 ]; then
    return 0
  fi

  if ! command -v coredumpctl > /dev/null; then
    log_warning "Process exited with code ${exit_code} but coredumpctl is not available; skipping core dump check"
    return 0
  fi

  local listing
  listing="$(coredumpctl list --no-pager --reverse -n 20 --since "@$((since_epoch - 1))" 2> /dev/null || true)"

  local core_id
  core_id="$(printf '%s\n' "${listing}" | grep -F "/${binary_name}" | grep -F " present " | head -n 1 | awk '{print $1}')" || true

  if [ -z "${core_id}" ]; then
    log_warning "Process exited with code ${exit_code}; no core dump found for ${binary_name}"
    return 0
  fi

  local backtrace_file="coredump-${binary_name}-${core_id}.txt"
  log_error "Core dump detected for ${binary_name} (id: ${core_id}); dumping backtrace to ${backtrace_file}"

  if ! command -v gdb > /dev/null; then
    log_warning "gdb is not available; cannot dump backtrace for core dump ${core_id}"
    return 0
  fi

  # coredumpctl prints its own (mangled) stack trace; run it through c++filt
  # so symbol names are demangled even when the binary has been rebuilt
  # since the dump (gdb then refuses to load symbols on build-id mismatch).
  if command -v c++filt > /dev/null; then
    coredumpctl gdb "${core_id}" --no-pager <<'EOF' 2>&1 | c++filt > "${backtrace_file}" || true
bt 30
quit
EOF
  else
    coredumpctl gdb "${core_id}" --no-pager <<'EOF' > "${backtrace_file}" 2>&1 || true
bt 30
quit
EOF
  fi

  log_error "Backtrace:"
  sed -n '/Stack trace of thread/,/^$/p' "${backtrace_file}" | head -n 40 || true
  log_error "Full backtrace saved to: $(pwd)/${backtrace_file}"
  return 0
}

function pushd_silent() {
  pushd "$@" &> /dev/null
}

function popd_silent() {
  popd &> /dev/null
}

function stop_logging() {
  exec > /dev/tty 2>&1
}

function start_logging() {
  local log_file="${1}"
  local append_flag="${2:-}"

  if [ "${append_flag}" != "--append" ]; then
    rm -f "${log_file}"
  fi

  exec > >(tee -ia "${log_file}") 2>&1
}

function _log_with_color() {
  local level="${1}"
  local color="${2}"
  local message="${3}"

  shift 3

  local timestamp
  timestamp="$(date --iso-8601=seconds)"

  local formatted_message
  # shellcheck disable=SC2059
  formatted_message="$(printf -- "${message}" "$@")"

  printf "\e[${color}m[%s] %s | %s\e[0m\n" \
    "${level}" \
    "${timestamp}" \
    "${formatted_message}"
}

# Log functions for different levels
function log_trace() {
  _log_with_color "TRACE" "90" "$@" # Light gray for TRACE
}

function log_debug() {
  _log_with_color "DEBUG" "34" "$@" # Blue for DEBUG
}

function log_info() {
  _log_with_color "INFO" "32" "$@" # Green for INFO
}

function log_warning() {
  _log_with_color "WARNING" "33" "$@" # Yellow for WARNING
}

function log_error() {
  _log_with_color "ERROR" "31" "$@" # Red for ERROR
}

function load_env_file_if_present() {
  if [ ! -r "${env_file_path}" ]; then
    log_warning "Optional env file not found: ${env_file_path}"
    return
  fi

  local key value
  while IFS='=' read -r key value || [ -n "${key}" ]; do
    case "${key}" in
      ''|'#'*) continue ;;
    esac
    # Do not override variables already set in the environment.
    if [ -z "${!key:-}" ]; then
      export "${key}=${value}"
    fi
  done < "${env_file_path}"
}
