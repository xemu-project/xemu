vp_monitor_test = executable('test-xbox-vp-monitor',
  sources: files('test-monitor.c'),
  dependencies: [qemuutil],
  build_by_default: false)

vp_monitor_env = environment()
if host_os == 'darwin'
  vp_monitor_arch = host_machine.cpu() == 'aarch64' ? 'arm64' : host_machine.cpu()
  vp_monitor_env.prepend('DYLD_FALLBACK_LIBRARY_PATH', meson.project_source_root() / 'macos-libs' / vp_monitor_arch / 'opt/local/lib')
  vp_monitor_env.prepend('DYLD_LIBRARY_PATH', meson.project_source_root() / 'macos-libs' / vp_monitor_arch / 'opt/local/lib')
endif

test('xbox-vp-monitor', vp_monitor_test,
     env: vp_monitor_env,
     args: ['--tap', '-k'], protocol: 'tap',
     suite: ['xbox', 'xbox-mcpx'])
