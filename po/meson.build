i18n = import('i18n')
fs = import('fs')
embedded_catalogs = false

if not get_option('gettext').disabled()
  xgettext = find_program('xgettext', required: get_option('gettext'))
  msgfmt = find_program('msgfmt', required: get_option('gettext'))
  if xgettext.found() and msgfmt.found()
    i18n.gettext('xemu',
                 args: [
                   '--add-location=file',
                   '--msgid-bugs-address=qemu-devel@nongnu.org',
                 ],
                 preset: 'glib')
    if host_os == 'windows'
      catalogs = []
      foreach line : fs.read('LINGUAS').split('\n')
        foreach language : line.split('#')[0].split()
          catalogs += files(language + '.po')
        endforeach
      endforeach

      embedded_catalog = custom_target(
        'xemu embedded translation catalogs',
        input: catalogs,
        output: 'xemu-embedded-catalogs.cc',
        command: [python, files('../scripts/embed-mo-catalog.py'), msgfmt,
                  '@INPUT@', '@OUTPUT@'])
      system_ss.add(embedded_catalog)
      embedded_catalogs = true
    endif
  endif
endif

if host_os == 'windows' and not embedded_catalogs
  system_ss.add(files('xemu-empty-catalogs.cc'))
endif
