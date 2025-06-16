// SPDX-License-Identifier: LGPL-2.1-or-later
/* this file is part of papers, a gnome document viewer
 *
 * Copyright © 2009 Christian Persch
 */

#include <config.h>

#include <glib.h>
#include <glib/gi18n-lib.h>
#include <sys/wait.h>
#include <unistd.h>

#include <exempi/xmp.h>

#include "pps-document-factory.h"
#include "pps-file-helpers.h"
#include "pps-init.h"

static int pps_init_count;
static gboolean daemon_already_spawned = FALSE;

/* Test function to spawn D-Bus daemon with bubblewrap */
static void
_pps_spawn_dbus_daemon (void)
{
	pid_t pid;
	const char *dbus_test_path = NULL;

	g_debug ("Attempting to spawn D-Bus test daemon with bubblewrap");

	/* Try to find the dbus-test executable in various locations */
	const char *search_paths[] = {
		"./examples/dbus-test",          /* Build directory */
		"../examples/dbus-test",         /* Parent build directory */
		"/app/bin/dbus-test",            /* Flatpak application directory */
		"/usr/bin/dbus-test",            /* System directory */
		"/usr/local/bin/dbus-test",      /* Local installation */
		"/usr/libexec/papers/dbus-test", /* Legacy location */
		NULL
	};

	for (int i = 0; search_paths[i] != NULL; i++) {
		if (g_file_test (search_paths[i], G_FILE_TEST_IS_EXECUTABLE)) {
			dbus_test_path = search_paths[i];
			break;
		}
	}

	if (!dbus_test_path) {
		g_debug ("Could not find dbus-test executable in any of the search paths, skipping daemon spawn");
		return;
	}

	g_debug ("Found dbus-test at: %s", dbus_test_path);

	pid = fork ();
	if (pid == 0) {
		/* Child process - set environment variable to prevent recursive spawning */
		setenv ("PPS_DBUS_DAEMON_CHILD", "1", 1);

		/* Child process - exec with bubblewrap */
		/* Commenting out bwrap due to Flatpak permission issues */
		// const char *runtime_dir = g_get_user_runtime_dir ();
		// char *bwrap_args[] = {
		// 	"bwrap",
		// 	"--dev-bind", "/dev", "/dev",
		// 	"--proc", "/proc",
		// 	"--tmpfs", "/tmp",
		// 	"--ro-bind", "/usr", "/usr",
		// 	"--ro-bind", "/lib", "/lib",
		// 	"--ro-bind", "/lib64", "/lib64",
		// 	"--ro-bind", "/bin", "/bin",
		// 	"--ro-bind", "/sbin", "/sbin",
		// 	"--bind", "/run/user", "/run/user", /* For D-Bus session */
		// 	"--setenv", "XDG_RUNTIME_DIR", (char *) runtime_dir,
		// 	"--unshare-all",
		// 	"--share-net",
		// 	"--die-with-parent",
		// 	(char *) dbus_test_path,
		// 	"--daemon",
		// 	NULL
		// };

		// g_debug ("Executing: bwrap with dbus-test --daemon");
		// execvp ("bwrap", bwrap_args);

		// /* If bwrap fails, try running without sandboxing */
		// g_debug ("bwrap failed, trying without sandboxing");

		/* Running without sandboxing due to Flatpak permissions */
		g_debug ("Running dbus-test daemon without sandboxing");
		execlp (dbus_test_path, "dbus-test", "--daemon", NULL);

		/* If we get here, both failed */
		g_debug ("ERROR: Failed to exec dbus-test daemon");
		_exit (1);
	} else if (pid > 0) {
		/* Parent process */
		g_debug ("Spawned D-Bus test daemon with PID: %d", pid);
		/* Don't wait for child - let it run as daemon */
	} else {
		g_debug ("ERROR: Failed to fork for D-Bus daemon");
	}
}

/**
 * pps_init:
 *
 * Initializes the papers document library, and binds the papers
 * gettext domain.
 *
 * You must call this before calling any other function in the papers
 * document library.
 *
 * Returns: %TRUE if any backends were found; %FALSE otherwise
 */
gboolean
pps_init (void)
{
	static gboolean have_backends;

	if (pps_init_count++ > 0)
		return have_backends;

	/* set up translation catalog */
	bindtextdomain (GETTEXT_PACKAGE, PPS_LOCALEDIR);
	bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");

	xmp_init ();
	gdk_pixbuf_init_modules (EXTRA_GDK_PIXBUF_LOADERS_DIR, NULL);
	_pps_file_helpers_init ();
	have_backends = _pps_document_factory_init ();

	/* Test: spawn D-Bus daemon with bubblewrap */
	if (g_getenv ("PPS_ENABLE_DBUS_DAEMON") != NULL &&
	    g_getenv ("PPS_DBUS_DAEMON_CHILD") == NULL &&
	    !daemon_already_spawned) {
		g_debug ("PPS_ENABLE_DBUS_DAEMON set, spawning test daemon");
		daemon_already_spawned = TRUE;
		_pps_spawn_dbus_daemon ();
	} else if (g_getenv ("PPS_ENABLE_DBUS_DAEMON") != NULL) {
		if (g_getenv ("PPS_DBUS_DAEMON_CHILD") != NULL) {
			g_debug ("Skipping daemon spawn - already running as daemon child");
		} else if (daemon_already_spawned) {
			g_debug ("Skipping daemon spawn - daemon already spawned in this process");
		}
	}

	return have_backends;
}

/**
 * pps_shutdown:
 *
 * Shuts the papers document library down.
 */
void
pps_shutdown (void)
{
	g_assert (_pps_is_initialized ());

	if (--pps_init_count > 0)
		return;

	xmp_terminate ();
	_pps_document_factory_shutdown ();
	_pps_file_helpers_shutdown ();
}

/*
 * _pps_is_initialized:
 *
 * Returns: %TRUE if the papers document library has been initialized
 */
gboolean
_pps_is_initialized (void)
{
	return pps_init_count > 0;
}
