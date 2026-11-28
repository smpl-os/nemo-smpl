/* -*- Mode: C; tab-width: 8; indent-tabs-mode: 8; c-basic-offset: 8 -*- */

/*
 * Nemo
 *
 * Copyright (C) 1999, 2000 Red Hat, Inc.
 * Copyright (C) 1999, 2000 Eazel, Inc.
 *
 * Nemo is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of the
 * License, or (at your option) any later version.
 *
 * Nemo is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Suite 500, MA 02110-1335, USA.
 *
 * Authors: Elliot Lee <sopwith@redhat.com>,
 *          Darin Adler <darin@bentspoon.com>,
 *          John Sullivan <sullivan@eazel.com>
 *
 */

/* nemo-main.c: Implementation of the routines that drive program lifecycle and main window creation/destruction. */

#include <config.h>

#include "nemo-main-application.h"

#include <libnemo-private/nemo-debug.h>
#include <libnemo-private/nemo-malloc-utils.h>
#include <eel/eel-debug.h>

#include <glib/gi18n.h>
#include <gtk/gtk.h>
#include <gio/gdesktopappinfo.h>

#ifdef HAVE_LOCALE_H
#include <locale.h>
#endif
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef HAVE_EXEMPI
#include <exempi/xmp.h>
#endif

#ifdef NEMO_SMPL
static void
terminal_child_setup (gpointer unused)
{
	if (setsid () == -1) {
		const char message[] = "Unable to detach Nemo from the terminal session.\n";
		(void) write (STDERR_FILENO, message, sizeof message - 1);
		_exit (EXIT_FAILURE);
	}
}

static int
launch_from_terminal (int argc, char **argv)
{
	g_autoptr (GError) error = NULL;
	g_autofree char *executable = g_file_read_link ("/proc/self/exe", &error);
	if (executable == NULL) {
		g_printerr ("Unable to locate Nemo for terminal launch: %s\n", error->message);
		return EXIT_FAILURE;
	}
	char **arguments = g_new0 (char *, argc + 2);
	arguments[0] = executable;
	arguments[1] = "--foreground";
	for (int i = 1; i < argc; i++)
		arguments[i + 1] = argv[i];
	gboolean launched = g_spawn_async (NULL, arguments, NULL, 0,
					  terminal_child_setup, NULL, NULL, &error);
	g_free (arguments);
	if (!launched) {
		g_printerr ("Unable to launch Nemo: %s\n", error->message);
		return EXIT_FAILURE;
	}
	return EXIT_SUCCESS;
}
#endif

int
main (int argc, char *argv[])
{
	gint retval;
	NemoApplication *application;

#ifdef NEMO_SMPL
	gboolean foreground = FALSE;
	gboolean informational = FALSE;
	for (int i = 1; i < argc; i++) {
		if (g_str_equal (argv[i], "--"))
			break;
		if (g_str_equal (argv[i], "--foreground")) {
			foreground = TRUE;
			for (int j = i; j < argc; j++)
				argv[j] = argv[j + 1];
			argc--;
			i--;
		} else if (g_str_equal (argv[i], "--version") ||
			   g_str_has_prefix (argv[i], "--help") ||
			   g_str_equal (argv[i], "-h") ||
			   g_str_equal (argv[i], "--check") ||
			   g_str_equal (argv[i], "--quit") ||
			   g_str_equal (argv[i], "--debug")) {
			informational = TRUE;
		}
	}
	if (!foreground && !informational && g_getenv ("NEMO_DEBUG") == NULL &&
	    isatty (STDIN_FILENO) && isatty (STDOUT_FILENO))
		return launch_from_terminal (argc, argv);
#endif

	nemo_malloc_setup ();

	/* This will be done by gtk+ later, but for now, force it to GNOME */
	g_desktop_app_info_set_desktop_env ("GNOME");

	if (g_getenv ("NEMO_DEBUG") != NULL) {
		eel_make_warnings_and_criticals_stop_in_debugger ();
	}
	
	/* Initialize gettext support */
	bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
	bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
	textdomain (GETTEXT_PACKAGE);

	g_set_prgname ("nemo");

#ifdef HAVE_EXEMPI
	xmp_init();
#endif

	/* Parse --class / -c <id> to allow setting a custom WM_CLASS / app-id.
	 * This is consumed here and stripped from argv so GApplication never
	 * sees it as an unknown option.  Useful for compositor window-rules,
	 * e.g. launch with --class nemo-float and set a float rule on that class. */
	const char *custom_app_id = NULL;
	for (int i = 1; i < argc; i++) {
		if ((g_strcmp0 (argv[i], "--class") == 0 || g_strcmp0 (argv[i], "-c") == 0)
		    && i + 1 < argc) {
			custom_app_id = argv[i + 1];
			/* Remove both the flag and its value from argv */
			for (int j = i; j < argc - 2; j++)
				argv[j] = argv[j + 2];
			argc -= 2;
			break;
		}
	}

	/* Run the nemo application. */
	application = nemo_main_application_get_singleton ();

	if (custom_app_id != NULL) {
		/* GApplication requires a valid reverse-DNS ID (must contain dots).
		 * If the user passed a short name like "nemo-float", prefix it so
		 * it becomes "org.Nemo.float" — still unique for compositor rules. */
		gchar *full_id;
		if (strchr (custom_app_id, '.') == NULL) {
			full_id = g_strdup_printf ("org.Nemo.%s", custom_app_id);
		} else {
			full_id = g_strdup (custom_app_id);
		}
		g_application_set_application_id (G_APPLICATION (application), full_id);
		g_set_prgname (full_id);
		g_free (full_id);
	}

    /* hold indefinitely if we're asked to persist */
    if (g_getenv ("NEMO_PERSIST") != NULL) {
        g_application_hold (G_APPLICATION (application));
    }

	retval = g_application_run (G_APPLICATION (application),
				    argc, argv);

#ifdef NEMO_SMPL
    /* Thumbnail shutdown iterates the main context. Keep UI callback targets
     * alive until that final drain is over, including libxapp's bus setup. */
    eel_debug_shut_down ();
    g_object_unref (application);
#else
	g_object_unref (application);
 	eel_debug_shut_down ();
#endif

	return retval;
}
