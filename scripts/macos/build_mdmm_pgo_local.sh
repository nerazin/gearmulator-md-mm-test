#!/bin/bash
# Local profile-guided build of the MD/MM standalone apps and VST3 plug-ins for this Mac.
# It builds an instrumented mdmmPerfBench, trains it on your own firmware, then builds the
# products with ThinLTO and that profile. Nothing is packaged, and bin/plugins is not touched.
#
#   GEARMULATOR_MD_FIRMWARE_BIN=/path/md-1.63.bin GEARMULATOR_MM_FIRMWARE_BIN=/path/mm-1.32b.bin \
#     scripts/macos/build_mdmm_pgo_local.sh [build-dir]
#
# Products land in <build-dir>/products/Release. See doc/mdmm-apple-optimization.md.

set -euo pipefail

source_dir="$(cd "$(dirname "$0")/../.." && pwd)"
build_dir="${1:-${source_dir}/build/pgo-local}"
: "${GEARMULATOR_MD_FIRMWARE_BIN:?set it to your Machinedrum OS 1.63 firmware image}"
: "${GEARMULATOR_MM_FIRMWARE_BIN:?set it to your Monomachine OS 1.32b firmware image}"
jobs="${GEARMULATOR_BUILD_JOBS:-$(sysctl -n hw.perflevel0.physicalcpu 2>/dev/null || sysctl -n hw.ncpu)}"

common=(-G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_OSX_ARCHITECTURES=$(uname -m)"
	-DCMAKE_OSX_DEPLOYMENT_TARGET=11.0 -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DDSP56300_DEBUGGER=OFF
	-Dgearmulator_BUILD_FX_PLUGIN=OFF -Dgearmulator_SYNTH_ELEKTRON=ON -Dgearmulator_SYNTH_OSIRUS=OFF
	-Dgearmulator_SYNTH_OSTIRUS=OFF -Dgearmulator_SYNTH_VAVRA=OFF -Dgearmulator_SYNTH_XENIA=OFF
	-Dgearmulator_SYNTH_NODALRED2X=OFF -Dgearmulator_SYNTH_JE8086=OFF
	-DGEARMULATOR_MDMM_APPLE_THINLTO=ON -DGEARMULATOR_MDMM_APPLE_OPTIMIZE_DSP=ON)

# 1. Instrumented machine core, headless
cmake -S "${source_dir}" -B "${build_dir}/train" "${common[@]}" -DBUILD_TESTING=ON \
	-Dgearmulator_BUILD_JUCEPLUGIN=OFF -DGEARMULATOR_MDMM_APPLE_PGO_MODE=generate
cmake --build "${build_dir}/train" --target mdmmPerfBench --parallel "${jobs}"

# 2. Train: boot, idle and trigger every track of both machines
profiles="${build_dir}/profiles"
mkdir -p "${profiles}"
find "${profiles}" -name '*.profraw' -delete
bench="$(find "${build_dir}/train" -name mdmmPerfBench -type f | head -1)"
for model in md mm; do
	(cd "${profiles}" && LLVM_PROFILE_FILE="${profiles}/${model}-%p.profraw" "${bench}" "${model}" 20 2>/dev/null)
done
xcrun llvm-profdata merge -o "${profiles}/local.profdata" "${profiles}"/*.profraw

# 3. Products with the profile
cmake -S "${source_dir}" -B "${build_dir}/release" "${common[@]}" -DBUILD_TESTING=ON \
	-Dgearmulator_BUILD_JUCEPLUGIN=ON -Dgearmulator_BUILD_JUCEPLUGIN_Standalone=ON \
	-Dgearmulator_BUILD_JUCEPLUGIN_VST3=ON -Dgearmulator_BUILD_JUCEPLUGIN_VST2=OFF \
	-Dgearmulator_BUILD_JUCEPLUGIN_AU=OFF -Dgearmulator_BUILD_JUCEPLUGIN_CLAP=OFF \
	-Dgearmulator_BUILD_JUCEPLUGIN_LV2=OFF \
	"-DGEARMULATOR_JUCE_PRODUCTS_ROOT=${build_dir}/products" \
	-DGEARMULATOR_MDMM_APPLE_PGO_MODE=use "-DGEARMULATOR_MDMM_APPLE_PGO_PROFILE=${profiles}/local.profdata"
cmake --build "${build_dir}/release" --parallel "${jobs}" --target \
	mdJucePlugin_Standalone mdJucePlugin_VST3 mmJucePlugin_Standalone mmJucePlugin_VST3 mdmmPerfBench

echo "Built: ${build_dir}/products/Release"
bench="$(find "${build_dir}/release" -name mdmmPerfBench -type f | head -1)"
for model in md mm; do
	(cd "${profiles}" && "${bench}" "${model}" 20 2>/dev/null | grep -E '^(mdmmPerfBench|idle|active)')
done
