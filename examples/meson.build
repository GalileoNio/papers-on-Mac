gnome = import('gnome')

cflags = [
  '-DG_LOG_DOMAIN="PapersExamples"',
  '-DPAPERS_COMPILATION',
]

# Generate D-Bus code from XML interface
papers_test_dbus_sources = gnome.gdbus_codegen('papers-test-dbus',
  sources: 'org.gnome.Papers.Test.xml',
  interface_prefix: 'org.gnome.Papers.',
  namespace: 'PapersTest',
  autocleanup: 'all',
  extra_args: ['--pragma-once']
)

dbus_test = executable('dbus-test',
  'dbus-test.c',
  'shared-memory.c',
  papers_test_dbus_sources,
  dependencies: [
    gio_dep,
    glib_dep,
    libppsdocument_dep,
    cairo_dep,
  ],
  c_args: cflags,
  include_directories: [
    include_directories('..'),  # Include build root for config.h
  ],
  install: true
)
