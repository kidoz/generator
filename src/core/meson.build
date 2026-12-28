# The core.
#
# EmulatorCore is the shell every UI backend constructs; Machine behind it is
# the machine aggregate that owns the chips and runs the master-clock
# scheduler. The chip translation units are collected here because they are
# only ever linked together -- Machine is the single seam that reaches them.

core_sources = files(
  'machine.cpp',
  'machine_audio.cpp',
  'machine_cartridge.cpp',
  'machine_persistence.cpp',
  'machine_scheduler.cpp',
  'machine_state.cpp',
  'device_state.cpp',
  'device_state.hpp',
  'bounded_file.cpp',
  'bounded_file.hpp',
  'emulator_core.cpp',
  'emulator_core_impl.cpp',
  'media_detect.cpp',
  'state_files.cpp',
  'state_v3.cpp',
)

core_sources += z80_sources
core_sources += bus_sources
core_sources += vdp_sources
core_sources += audio_sources
core_sources += sms_sources
core_sources += segacd_sources

core_deps = [common_deps, z80f_dep, chdr_dep]
optimized_chips = []
if get_option('debug-32x-optimizations') and get_option('buildtype') == 'debug'
  optimized_chips += static_library('gen_32x',
    sources: x32_sources + sh2_sources,
    include_directories: inc,
    dependencies: core_deps,
    override_options: ['optimization=2'],
  )
  optimized_chips += static_library('gen_m68k',
    sources: m68k_sources,
    include_directories: inc,
    dependencies: core_deps,
    override_options: ['optimization=g'],
  )
else
  core_sources += m68k_sources + x32_sources + sh2_sources
endif

core_lib = static_library('gen_core',
  sources: core_sources,
  include_directories: inc,
  dependencies: core_deps,
  link_whole: optimized_chips,
)

core_dep = declare_dependency(
  link_with: core_lib,
  include_directories: inc
)
