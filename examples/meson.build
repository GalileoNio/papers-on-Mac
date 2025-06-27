gnome = import('gnome')

cflags = [
  '-DG_LOG_DOMAIN="PapersExamples"',
  '-DPAPERS_COMPILATION',
]

# Generate D-Bus code from XML interface
papers_document_processor_dbus_sources = gnome.gdbus_codegen('papers-document-processor-dbus',
  sources: 'org.gnome.Papers.DocumentProcessor.xml',
  interface_prefix: 'org.gnome.Papers.',
  namespace: 'PapersDocumentProcessor',
  autocleanup: 'all',
  extra_args: ['--pragma-once']
)

# Common source files
process_utils_sources = files(
  'process-utils.c',
  'shared-memory.c'
)

document_client = executable('document-client',
  'document-client.c',
  process_utils_sources,
  papers_document_processor_dbus_sources,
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
  install: false  # Development tool only
)

# Document process executable (main server)
document_process = executable('document-process',
  'document-process.c',
  process_utils_sources,
  papers_document_processor_dbus_sources,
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
