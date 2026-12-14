# Generator - Sega Genesis Emulator
# Justfile for building and running different UI backends

# Default recipe - show available commands
default:
    @just --list

# Build console version
build-console:
    meson setup --wipe build -Dui-backend=console
    meson compile -C build

# Build GTK4 version
build-gtk4:
    meson setup --wipe build -Dui-backend=gtk4
    meson compile -C build

# Build NodalKit version (the macOS-capable GUI backend)
build-nodalkit:
    meson setup --wipe build -Dui-backend=nodalkit
    meson compile -C build

# Record a golden baseline for a ROM (regression safety net; artifacts
# under tmp/, never committed). Check with `just baseline-check ROM`.
baseline-record ROM:
    python3 scripts/golden_baseline.py record ./build/src/ui/headless/generator-headless "{{ROM}}"

baseline-check ROM:
    python3 scripts/golden_baseline.py check ./build/src/ui/headless/generator-headless "{{ROM}}"

# Compare two per-frame hash logs and report the first divergence (see
# scripts/compare_frame_hashes.py).
frame-diff LOG_A LOG_B:
    python3 scripts/compare_frame_hashes.py "{{LOG_A}}" "{{LOG_B}}"

# Build console version (release mode, optimized)
build-console-release:
    meson setup --wipe build --buildtype=release -Dui-backend=console
    meson compile -C build

# Build GTK4 version (release mode, optimized)
build-gtk4-release:
    meson setup --wipe build --buildtype=release -Dui-backend=gtk4
    meson compile -C build

# Build NodalKit version (release mode, optimized)
build-nodalkit-release:
    meson setup --wipe build --buildtype=release -Dui-backend=nodalkit
    meson compile -C build

# Run console version with custom ROM
run-console ROM: build-console
    ./build/src/app/generator-console "{{ROM}}"

# Run GTK4 version with custom ROM
run-gtk4 ROM: build-gtk4
    ./build/src/app/generator-gtk4 "{{ROM}}"

# Run NodalKit version with custom ROM
run-nodalkit ROM: build-nodalkit
    ./build/src/app/generator-nodalkit "{{ROM}}"

# Run console version (release) with custom ROM
run-console-release ROM: build-console-release
    ./build/src/app/generator-console "{{ROM}}"

# Run GTK4 version (release) with custom ROM
run-gtk4-release ROM: build-gtk4-release
    ./build/src/app/generator-gtk4 "{{ROM}}"

# Run NodalKit version (release) with custom ROM
run-nodalkit-release ROM: build-nodalkit-release
    ./build/src/app/generator-nodalkit "{{ROM}}"

# Clean build artifacts
clean:
    rm -rf build

# Reconfigure without wiping (preserves build artifacts)
reconfigure-console:
    meson setup --reconfigure build -Dui-backend=console

reconfigure-gtk4:
    meson setup --reconfigure build -Dui-backend=gtk4

reconfigure-nodalkit:
    meson setup --reconfigure build -Dui-backend=nodalkit

# Quick compile without reconfigure (fast iteration)
compile:
    meson compile -C build

# Rebuild (clean + compile, keeps current config)
rebuild:
    meson compile -C build --clean
    meson compile -C build

# Quick rebuild and run with custom ROM (console)
run-console-quick ROM: compile
    ./build/src/app/generator-console "{{ROM}}"

# Quick rebuild and run with custom ROM (GTK4)
run-gtk4-quick ROM: compile
    ./build/src/app/generator-gtk4 "{{ROM}}"

# Quick rebuild and run with custom ROM (NodalKit)
run-nodalkit-quick ROM: compile
    ./build/src/app/generator-nodalkit "{{ROM}}"

# Show build configuration
show-config:
    @if [ -d build ]; then \
        meson configure build | grep -E "(ui-backend|buildtype)"; \
    else \
        echo "No build directory found. Run 'just build-console', 'just build-gtk4' or 'just build-nodalkit' first."; \
    fi

# Run with debug verbosity
run-console-verbose ROM: build-console
    ./build/src/app/generator-console -v 3 "{{ROM}}"

run-gtk4-verbose ROM: build-gtk4
    ./build/src/app/generator-gtk4 -v 3 "{{ROM}}"

run-nodalkit-verbose ROM: build-nodalkit
    ./build/src/app/generator-nodalkit -v 3 "{{ROM}}"

# Build and run with memory debugging (valgrind)
run-console-valgrind ROM: build-console
    valgrind --leak-check=full ./build/src/app/generator-console "{{ROM}}"

# Install to system
install:
    meson install -C build

# Uninstall from system
uninstall:
    ninja -C build uninstall

# =============================================================================
# Static Analysis & Code Quality
# =============================================================================

# Keep the normal build intact; dependencies must already be available locally.
test-sanitize:
    #!/usr/bin/env bash
    set -euo pipefail
    setup_args=(--wrap-mode=nodownload -Dui-backend=console -Dnetplay=false
                -Dbuildtype=debugoptimized -Dgcc-version=no
                -Db_sanitize=address,undefined
                "-Dcpp_args=-fno-omit-frame-pointer -fno-sanitize-recover=undefined -D_GLIBCXX_ASSERTIONS")
    if [[ -f build-ub-check/meson-private/coredata.dat ]]; then
        setup_args+=(--reconfigure)
    fi
    meson setup build-ub-check "${setup_args[@]}"
    meson compile -C build-ub-check
    meson test -C build-ub-check --timeout-multiplier 3 --print-errorlogs

# Exercise 68000 and both SH-2s without commercial firmware or cartridges.
test-32x-builds:
    #!/usr/bin/env bash
    set -euo pipefail
    for optimized in false true; do
        directory="build-compare-32x-$optimized"
        flags=(--wrap-mode=nodownload --buildtype=debug -Dui-backend=console
               -Dnetplay=false "-Ddebug-32x-optimizations=$optimized")
        if [[ -f "$directory/meson-private/coredata.dat" ]]; then
            flags+=(--reconfigure)
        fi
        meson setup "$directory" "${flags[@]}"
        meson compile -C "$directory" generator-headless
    done
    python3 scripts/check_32x_builds.py build-compare-32x-{false,true}/src/ui/headless/generator-headless

# Run Clang Static Analyzer (requires clang)
analyze:
    @if [ ! -d build ]; then \
        echo "Setting up build directory..."; \
        meson setup build -Dui-backend=gtk4; \
    fi
    ninja -C build scan-build

# Run analyzer with HTML report (opens in browser)
analyze-report:
    @if [ ! -d build ]; then \
        meson setup build -Dui-backend=gtk4; \
    fi
    scan-build -o ./analysis-report -V meson compile -C build
    @echo "Report saved to ./analysis-report/"

# Run analyzer for CI (fails on bugs found)
analyze-ci:
    @if [ ! -d build ]; then \
        meson setup build -Dui-backend=gtk4; \
    fi
    SCANBUILD="scan-build --status-bugs" ninja -C build scan-build

# Format all source files with clang-format
format:
    find src -name '*.c' -o -name '*.h' -o -name '*.cpp' -o -name '*.hpp' | grep -v '^src/xbrz/' | xargs clang-format -i
    @echo "Formatted all source files"

# Check formatting without modifying files
# (src/xbrz is vendored scaler code kept in upstream style; clang-format
# is not idempotent on its macro blocks, so it is exempt)
format-check:
    find src -name '*.c' -o -name '*.h' -o -name '*.cpp' -o -name '*.hpp' | grep -v '^src/xbrz/' | xargs clang-format --dry-run --Werror
    @echo "All files are properly formatted"

# Run clang-tidy (requires compile_commands.json)
tidy:
    @if [ ! -f build/compile_commands.json ]; then \
        echo "Setting up build directory..."; \
        meson setup build -Dui-backend=gtk4; \
    fi
    find src -name '*.c' -o -name '*.cpp' | xargs clang-tidy -p build

# Clean analysis reports
clean-reports:
    rm -rf analysis-report

# Check markdown docs for stale source-file references (renamed/removed files)
check-doc-refs:
    python3 scripts/check_doc_refs.py
