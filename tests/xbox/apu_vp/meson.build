test_mcpx_apu_vp_voice_list = executable(
  'test-mcpx-apu-vp-voice-list',
  files(
    'test-mcpx-apu-vp-voice-list.c',
  ) + genh,
  c_args: [
    '-DCOMPILING_PER_TARGET',
    '-DCONFIG_TARGET="i386-softmmu-config-target.h"',
    '-DCONFIG_DEVICES="i386-softmmu-config-devices.h"',
  ],
  include_directories: [
    include_directories('../../../target/i386'),
    include_directories('../../../hw/xbox/mcpx/apu/vp'),
  ],
  dependencies: [qemuutil, sdl, libsamplerate],
  build_by_default: false,
)

test_env = environment()
if host_os == 'darwin'
  macos_arch = host_machine.cpu() == 'aarch64' ? 'arm64' : host_machine.cpu()
  test_env.prepend('DYLD_FALLBACK_LIBRARY_PATH', meson.project_source_root() / 'macos-libs' / macos_arch / 'opt/local/lib')
  test_env.prepend('DYLD_LIBRARY_PATH', meson.project_source_root() / 'macos-libs' / macos_arch / 'opt/local/lib')
endif

test('test-mcpx-apu-vp-voice-list', test_mcpx_apu_vp_voice_list,
     args: ['--tap', '-k'],
     protocol: 'tap',
     env: test_env,
     timeout: 30,
     suite: ['xbox'])
