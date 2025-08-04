gnome = import('gnome')

cflags = [
  '-DG_LOG_DOMAIN="PapersExamples"',
  '-DPAPERS_COMPILATION',
]

# Configuration for D-Bus interface files
dbus_conf = configuration_data()
dbus_conf.set('APP_ID', app_id)

# Configure D-Bus interface files with APP_ID
document_xml = configure_file(
  input: 'org.gnome.Papers.Document.xml',
  output: 'org.gnome.Papers.Document.xml',
  configuration: dbus_conf,
)

page_xml = configure_file(
  input: 'org.gnome.Papers.Page.xml',
  output: 'org.gnome.Papers.Page.xml',
  configuration: dbus_conf,
)

# Generate D-Bus code for Document interface
papers_document_dbus_sources = gnome.gdbus_codegen('papers-document-dbus',
  sources: document_xml,
  interface_prefix: '@0@.'.format(app_id),
  namespace: 'PpsSandboxed',
  autocleanup: 'all',
  extra_args: ['--pragma-once']
)

# Generate D-Bus code for Page interface
papers_page_dbus_sources = gnome.gdbus_codegen('papers-page-dbus',
  sources: page_xml,
  interface_prefix: '@0@.'.format(app_id),
  namespace: 'PpsSandboxed',
  autocleanup: 'all',
  extra_args: ['--pragma-once']
)

# Common source files
process_utils_sources = files(
  'process-utils.c',
  'shared-memory.c',
  'pps-sandboxed-document-factory.c',
  'pps-sandboxed-page.c'
)

document_client = executable('document-client',
  'document-client.c',
  process_utils_sources,
  papers_document_dbus_sources,
  papers_page_dbus_sources,
  dependencies: [
    gio_dep,
    glib_dep,
    libppsdocument_dep,
    cairo_dep,
  ],
  c_args: cflags,
  include_directories: [
    include_directories('../..'),  # Include build root for config.h
  ],
  install: true
)

# Document process executable (main server)
document_process = executable('document-process',
  'document-process.c',
  process_utils_sources,
  papers_document_dbus_sources,
  papers_page_dbus_sources,
  dependencies: [
    gio_dep,
    glib_dep,
    libppsdocument_dep,
    cairo_dep,
  ],
  c_args: cflags,
  include_directories: [
    include_directories('../..'),  # Include build root for config.h
  ],
  install: true,
  install_dir: get_option('libexecdir')
)

# Simple GTK viewer
simple_viewer = executable('simple-viewer',
  'simple-viewer.c',
  process_utils_sources,
  papers_document_dbus_sources,
  papers_page_dbus_sources,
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
