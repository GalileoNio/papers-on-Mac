SRCDIR = meson.current_source_dir()

cflags = [
  '-DG_LOG_DOMAIN="PapersDocumentTests"',
  '-DPAPERS_COMPILATION',
  '-DSRCDIR="@0@"'.format(SRCDIR)
]

test_executable = executable(
  'test-pps-sandbox',
  'test-pps-sandbox.c',
  include_directories: [top_inc, libdocument_inc],
  dependencies: [
    libppsdocument_internal_dep,
    gio_dep,
    glib_dep,
    cairo_dep,
  ],
  c_args: cflags
)

test('pps-sandbox-test', test_executable, env: backend_env)
