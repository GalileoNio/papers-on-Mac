cflags = [
  '-DG_LOG_DOMAIN="PapersExamples"',
  '-DPAPERS_COMPILATION',
]

dbus_test = executable('dbus-test',
  'dbus-test.c',
  dependencies: [
    gio_dep,
    glib_dep,
    libppsdocument_dep,
  ],
  c_args: cflags,
  install: true
)
