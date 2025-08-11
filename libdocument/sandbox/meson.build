gnome = import('gnome')

cflags = [
  '-DG_LOG_DOMAIN="PapersExamples"',
  '-DPAPERS_COMPILATION',
]

document_client = executable('document-client',
  'document-client.c',
  dependencies: [
    gio_dep,
    glib_dep,
    libppsdocument_internal_dep,
    cairo_dep,
  ],
  c_args: cflags,
  include_directories: [
    include_directories('../..'),  # Include build root for config.h
    include_directories('..'),     # Include libdocument for D-Bus headers
  ],
  install: true
)

# Document process executable (main server)
document_process = executable('document-process',
  'document-process.c',
  dependencies: [
    gio_dep,
    glib_dep,
    libppsdocument_internal_dep,
    cairo_dep,
  ],
  c_args: cflags,
  include_directories: [
    include_directories('../..'),  # Include build root for config.h
    include_directories('..'),     # Include libdocument for D-Bus headers
  ],
  install: true,
  install_dir: get_option('libexecdir')
)

# Simple GTK viewer
simple_viewer = executable('simple-viewer',
  'simple-viewer.c',
  dependencies: [
    gio_dep,
    glib_dep,
    libppsdocument_dep,
    cairo_dep,
    dependency('gtk4'),
    dependency('gdk-pixbuf-2.0'),
  ],
  c_args: cflags,
  include_directories: [
    include_directories('../..'),  # Include build root for config.h
  ],
  install: true
)
