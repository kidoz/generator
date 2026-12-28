# Verifying a Generator build

Run these commands from the same checkout with local dependencies available.
The offline setup uses installed libraries and populated Meson subprojects.
Record the compiler, platform, Meson version, and dependency versions alongside
the commit. Use a fresh directory for each configuration.

```bash
meson setup build-gcc --wrap-mode=nodownload -Dui-backend=gtk4 -Dnetplay=true
CC=clang CXX=clang++ meson setup build-clang --wrap-mode=nodownload -Dui-backend=console
meson setup build-lto --wrap-mode=nodownload -Dui-backend=console --buildtype=release -Db_lto=true
for dir in build-gcc build-clang build-lto; do
  meson compile -C "$dir" && meson test -C "$dir" --timeout-multiplier 6 || exit 1
done
python scripts/check_determinism.py build-gcc build-clang build-lto
```

The comparison generates NTSC and PAL Genesis programs plus a Master System
program in a temporary directory. It compares all 24 frame hashes, WAV bytes
and final state bytes across builds. Each build also resumes a frame-12 save
from the first build and checks the remaining video frames, PCM samples and
final state. Use the same sample rate, platform and assertion settings because
the state contains build metadata. These short tests cover startup and
continuation. They cannot establish game compatibility.

## Sanitizers

```bash
meson setup build-san --wrap-mode=nodownload -Dui-backend=gtk4 -Dnetplay=true \
  -Db_sanitize=address,undefined -Doptimization=1 -Dgcc-version=no \
  "-Dcpp_args=-fno-omit-frame-pointer -fno-sanitize-recover=undefined"
meson compile -C build-san
meson test -C build-san --suite generator --timeout-multiplier 8
meson setup build-tsan --wrap-mode=nodownload -Dui-backend=console -Dnetplay=true \
  -Db_sanitize=thread -Doptimization=1 -Dgcc-version=no
meson test -C build-tsan emulator_thread netplay_session sms
```

The [CI matrix](../.github/workflows/ci.yml) also builds NodalKit and Console
with AddressSanitizer and UndefinedBehaviorSanitizer. It runs the two GTK
display suites under Xvfb. Those two processes can retain GTK, Fontconfig and
D-Bus allocations at exit, so CI disables leak detection only for those
processes. Run the full command above on a display to collect unfiltered
reports. Check the Catch2 output for skipped GUI cases if no display is
available.

## Release records

```bash
python scripts/release_manifest.py build-lto
```

Keep these files with the build under review.

- `build-manifest.json` records the commit, workspace status, toolchain,
  selected Meson options, wrap file hashes and SHA-256 of both executables.
- `generator.cdx.json` contains a CycloneDX 1.5 inventory of dependencies and
  subprojects identified by Meson. Review transitive libraries and vendored
  sources separately. A configured test dependency may appear even when the
  application does not link it.
- `meson-logs/*.junit.xml` records the test results.

Generate the manifest immediately after building from a clean checkout.
A dirty build cannot be reproduced from its recorded revision alone. The
workflow uses a rolling Linux image, so also retain the resolved package
versions when exact environment reproduction matters.
