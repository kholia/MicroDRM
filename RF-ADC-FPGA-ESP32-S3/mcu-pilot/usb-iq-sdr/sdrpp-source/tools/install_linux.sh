#!/usr/bin/env bash
# Build, test, install, and register the Dream Baby SDR source for Linux.

set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
project_dir="$(cd -- "${script_dir}/.." && pwd -P)"

sdrpp_source="${SDRPP_SOURCE_DIR:-${HOME}/repos/SDRPlusPlus}"
sdrpp_build="${SDRPP_BUILD_DIR:-${sdrpp_source}/build}"
plugin_build="${DREAM_SDRPP_PLUGIN_BUILD:-${project_dir}/build-linux}"
install_prefix="${DREAM_SDRPP_PREFIX:-${HOME}/.local}"
config_file="${XDG_CONFIG_HOME:-${HOME}/.config}/sdrpp/config.json"
jobs="${BUILD_JOBS:-}"
run_tests=1
run_smoke=1
register_module=1
select_source=1
sdrpp_bin=""

usage() {
    cat <<'EOF'
Usage: install_linux.sh [options]

Build, test, and install the Dream Baby SDR source plugin for the matching
SDR++ checkout.  The default installation is entirely per-user and does not
need sudo.

Options:
  --sdrpp-source DIR   Matching SDR++ source checkout
                      (default: $SDRPP_SOURCE_DIR or ~/repos/SDRPlusPlus)
  --sdrpp-build DIR    Matching SDR++ build tree
                      (default: $SDRPP_BUILD_DIR or SOURCE/build)
  --sdrpp-bin FILE     Matching SDR++ executable used for the load smoke test
                      (default: BUILD/sdrpp)
  --build-dir DIR      Plugin build directory (default: PROJECT/build-linux)
  --prefix DIR         Per-user install prefix (default: ~/.local)
  --config FILE        SDR++ config.json (default: XDG config/sdrpp/config.json)
  --jobs N             Parallel build jobs (default: online CPU count)
  --no-tests           Skip the CDC unit test
  --no-smoke           Skip the SDR++ ABI/module-load smoke test
  --no-register        Install the .so without editing SDR++ config.json
  --no-select          Register the plugin without selecting it as the source
  -h, --help           Show this help

The installed module is PREFIX/lib/sdrpp/plugins/dream_baby_sdr_source.so.
SDR++ must have been run once before registration so config.json exists.
EOF
}

die() {
    printf 'error: %s\n' "$*" >&2
    exit 1
}

need_value() {
    [[ $# -ge 2 && -n "$2" ]] || die "$1 requires a value"
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --sdrpp-source)
            need_value "$@"; sdrpp_source="$2"; shift 2 ;;
        --sdrpp-build)
            need_value "$@"; sdrpp_build="$2"; shift 2 ;;
        --sdrpp-bin)
            need_value "$@"; sdrpp_bin="$2"; shift 2 ;;
        --build-dir)
            need_value "$@"; plugin_build="$2"; shift 2 ;;
        --prefix)
            need_value "$@"; install_prefix="$2"; shift 2 ;;
        --config)
            need_value "$@"; config_file="$2"; shift 2 ;;
        --jobs)
            need_value "$@"; jobs="$2"; shift 2 ;;
        --no-tests)
            run_tests=0; shift ;;
        --no-smoke)
            run_smoke=0; shift ;;
        --no-register)
            register_module=0; shift ;;
        --no-select)
            select_source=0; shift ;;
        -h|--help)
            usage; exit 0 ;;
        *)
            die "unknown option: $1 (try --help)" ;;
    esac
done

[[ "$(uname -s)" == "Linux" ]] ||
    die "this installer targets Linux; current system is $(uname -s)"

for command_name in cmake pkg-config python3; do
    command -v "${command_name}" >/dev/null 2>&1 ||
        die "required command not found: ${command_name}"
done

if [[ -z "${jobs}" ]]; then
    jobs="$(getconf _NPROCESSORS_ONLN 2>/dev/null || printf '1')"
fi
[[ "${jobs}" =~ ^[1-9][0-9]*$ ]] || die "--jobs must be a positive integer"

[[ -f "${sdrpp_source}/core/src/module.h" ]] ||
    die "SDR++ headers not found at ${sdrpp_source}; use --sdrpp-source"

core_library=""
for candidate in \
    "${sdrpp_build}/core/libsdrpp_core.so" \
    "${sdrpp_build}/core/libsdrpp_core.so.1"; do
    if [[ -f "${candidate}" ]]; then
        core_library="${candidate}"
        break
    fi
done
if [[ -z "${core_library}" ]]; then
    core_library="$(find "${sdrpp_build}/core" -maxdepth 1 \
        -type f -name 'libsdrpp_core.so*' -print -quit 2>/dev/null || true)"
fi
[[ -n "${core_library}" ]] ||
    die "matching libsdrpp_core.so not found in ${sdrpp_build}/core; build that SDR++ checkout first"

missing_packages=()
for package_name in rtaudio volk fftw3f; do
    pkg-config --exists "${package_name}" || missing_packages+=("${package_name}")
done
if [[ ${#missing_packages[@]} -ne 0 ]]; then
    printf 'error: missing pkg-config packages: %s\n' "${missing_packages[*]}" >&2
    cat >&2 <<'EOF'
Install the development dependencies, for example:
  Debian/Ubuntu: sudo apt install build-essential cmake pkg-config python3 librtaudio-dev libvolk2-dev libfftw3-dev
  Fedora:        sudo dnf install gcc-c++ cmake pkgconf-pkg-config python3 rtaudio-devel volk-devel fftw-devel
  Arch Linux:    sudo pacman -S base-devel cmake pkgconf python rtaudio volk fftw
EOF
    exit 1
fi

if [[ ${register_module} -eq 1 ]]; then
    [[ -f "${config_file}" ]] ||
        die "SDR++ config not found at ${config_file}; run SDR++ once, or use --config/--no-register"
    if command -v pgrep >/dev/null 2>&1 && pgrep -x sdrpp >/dev/null 2>&1; then
        die "SDR++ is running; close it before changing config.json"
    fi
fi

if [[ -z "${sdrpp_bin}" ]]; then
    sdrpp_bin="${sdrpp_build}/sdrpp"
fi

printf 'Configuring Dream Baby SDR plugin (Release)\n'
printf '  SDR++ source: %s\n' "${sdrpp_source}"
printf '  SDR++ build:  %s\n' "${sdrpp_build}"
printf '  Plugin build: %s\n' "${plugin_build}"
printf '  Install:      %s\n' "${install_prefix}"

cmake -S "${project_dir}" -B "${plugin_build}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DSDRPP_SOURCE_DIR="${sdrpp_source}" \
    -DSDRPP_BUILD_DIR="${sdrpp_build}"
cmake --build "${plugin_build}" --parallel "${jobs}"

module_build="${plugin_build}/dream_baby_sdr_source.so"
[[ -f "${module_build}" ]] || die "build succeeded but module is missing: ${module_build}"

if [[ ${run_tests} -eq 1 ]]; then
    ctest --test-dir "${plugin_build}" --output-on-failure
fi

if [[ ${run_smoke} -eq 1 ]]; then
    if [[ -x "${sdrpp_bin}" ]]; then
        printf 'Checking that the matching SDR++ executable can load the module\n'
        LD_LIBRARY_PATH="${sdrpp_build}/core${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}" \
            python3 "${script_dir}/smoke_server.py" \
            --sdrpp "${sdrpp_bin}" --module "${module_build}"
    else
        printf 'warning: skipping ABI/load smoke test; executable not found: %s\n' \
            "${sdrpp_bin}" >&2
    fi
fi

cmake --install "${plugin_build}" --prefix "${install_prefix}"
installed_module="${install_prefix}/lib/sdrpp/plugins/dream_baby_sdr_source.so"
[[ -f "${installed_module}" ]] ||
    die "installed module was not created at ${installed_module}"

if [[ ${register_module} -eq 1 ]]; then
    configure_args=(
        --config "${config_file}"
        --module "${installed_module}"
    )
    if [[ ${select_source} -eq 1 ]]; then
        configure_args+=(--select)
    fi
    python3 "${script_dir}/configure_sdrpp.py" "${configure_args[@]}"
fi

printf '\nDream Baby SDR Linux installation complete.\n'
printf 'Module: %s\n' "${installed_module}"
if [[ ${register_module} -eq 1 ]]; then
    printf 'Config: %s\n' "${config_file}"
    printf 'Start SDR++, choose "Dream Baby SDR", and press Play.\n'
else
    printf 'The module was not registered (--no-register).\n'
fi
