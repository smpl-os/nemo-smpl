/* -*- Mode: C; indent-tabs-mode: t; c-basic-offset: 8; tab-width: 8 -*- */
/*
 * nemo-progress-ui-handler.c: file operation progress user interface.
 *
 * Copyright (C) 2007, 2011 Red Hat, Inc.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of the
 * License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street - Suite 500,
 * Boston, MA 02110-1335, USA.
 *
 * Authors: Alexander Larsson <alexl@redhat.com>
 *          Cosimo Cecchi <cosimoc@redhat.com>
 *
 */

#include <config.h>

#include "nemo-progress-ui-handler.h"

#include "nemo-application.h"
#include "nemo-progress-info-widget.h"
#ifdef NEMO_SMPL
#include "nemo-window.h"
#include <libnemo-private/nemo-global-preferences.h>
#endif

#include <gio/gio.h>
#include <glib/gi18n.h>

#include <eel/eel-string.h>

#include <libnemo-private/nemo-progress-info.h>
#include <libnemo-private/nemo-progress-info-manager.h>

#include <libxapp/xapp-gtk-window.h>
#include <libxapp/xapp-status-icon.h>

struct _NemoProgressUIHandlerPriv {
	NemoProgressInfoManager *manager;

	GtkWidget *progress_window;
	GtkWidget *window_vbox;

    GtkWidget *list;

	guint active_infos;
    guint active_percent;
    gboolean active_indeterminate;
	GList *infos;

	XAppStatusIcon *status_icon;
    gboolean should_show_status_icon;
#ifdef NEMO_SMPL
    GHashTable *operations;
    GtkWidget *completed_list;
    GtkWidget *completed_section;
    GtkWidget *history_notice;
    GtkWidget *dock_button;
    GtkWidget *close_button;
    GtkWidget *quiet_check;
    GtkWidget *dock_area;
    GtkWindow *dock_window;
    GWeakRef preferred_window;
    GList *dialogs;
    gboolean awaiting_dock_host;
    GSimpleAction *show_action;
    guint completed_count;
    gboolean window_held;
    gboolean shutting_down;
#endif
};

G_DEFINE_TYPE (NemoProgressUIHandler, nemo_progress_ui_handler, G_TYPE_OBJECT);

#ifdef NEMO_SMPL
#define COMPLETION_HISTORY_LIMIT 50
#define COMPLETION_TEXT_LIMIT (64 * 1024)

static void progress_ui_handler_clear_completed (NemoProgressUIHandler *self);
static void progress_ui_handler_ensure_window (NemoProgressUIHandler *self);
static void progress_ui_handler_present (NemoProgressUIHandler *self, gboolean user_requested);
static void progress_ui_handler_hide (NemoProgressUIHandler *self);
static void progress_ui_handler_undock (NemoProgressUIHandler *self);
static void progress_ui_handler_hide_status (NemoProgressUIHandler *self);
static void progress_ui_handler_show_results (GSimpleAction *action,
                                             GVariant *parameter,
                                             NemoProgressUIHandler *self);
#endif

static void
status_icon_activate_cb (XAppStatusIcon        *icon,
                         guint                  button,
                         guint                  _time,
                         NemoProgressUIHandler *self)
{
#ifdef NEMO_SMPL
    if (self->priv->shutting_down)
        return;
#endif
    self->priv->should_show_status_icon = FALSE;
    xapp_status_icon_set_visible (icon, FALSE);
#ifdef NEMO_SMPL
    progress_ui_handler_present (self, TRUE);
#else
    gtk_window_present (GTK_WINDOW (self->priv->progress_window));
#endif
}

static void
progress_ui_handler_ensure_status_icon (NemoProgressUIHandler *self)
{
	XAppStatusIcon *status_icon;

	if (self->priv->status_icon != NULL) {
		return;
	}

    status_icon = xapp_status_icon_new ();
    xapp_status_icon_set_icon_name (status_icon, "nemo-progress-0-symbolic");
    g_signal_connect (status_icon, "activate",
                      (GCallback) status_icon_activate_cb,
                      self);

	xapp_status_icon_set_visible (status_icon, FALSE);

	self->priv->status_icon = status_icon;
}

static gchar *
get_icon_name_from_percent (guint pct)
{
    gchar *icon_name;
    guint rounded = 0;
    gint ones = pct % 10;

    if (ones < 5)
        rounded = pct - ones;
    else
        rounded = pct + (10 - ones);

#ifdef NEMO_SMPL
    if (pct < 100)
        rounded = MIN (rounded, 90);
#endif
    icon_name = g_strdup_printf ("nemo-progress-%d-symbolic", rounded);

    return icon_name;
}

static void
progress_ui_handler_update_status_icon (NemoProgressUIHandler *self)
{
	gchar *tooltip;

#ifdef NEMO_SMPL
    if (!self->priv->should_show_status_icon ||
        (self->priv->active_infos == 0 && self->priv->completed_count == 0)) {
        if (self->priv->status_icon != NULL)
            xapp_status_icon_set_visible (self->priv->status_icon, FALSE);
        return;
    }
#endif
	progress_ui_handler_ensure_status_icon (self);
#ifdef NEMO_SMPL
    if (self->priv->active_infos == 0) {
        xapp_status_icon_set_tooltip_text (self->priv->status_icon,
                                          _("Completed file operations"));
        xapp_status_icon_set_icon_name (self->priv->status_icon, "system-run");
        xapp_status_icon_set_visible (self->priv->status_icon,
                                     self->priv->should_show_status_icon &&
                                     self->priv->completed_count > 0);
        return;
    }
#endif
    gchar *launchpad_sucks = THOU_TO_STR (self->priv->active_infos);
    if (self->priv->active_indeterminate) {
        tooltip = g_strdup_printf (ngettext ("%s file operation active. Waiting for completion.",
                                             "%s file operations active. Waiting for completion.",
                                             self->priv->active_infos), launchpad_sucks);
    } else {
        tooltip = g_strdup_printf (ngettext ("%1$s file operation active.  %2$d%% complete.",
                                            "%1$s file operations active.  %2$d%% complete.",
                                            self->priv->active_infos),
                                    launchpad_sucks, self->priv->active_percent);
    }
	xapp_status_icon_set_tooltip_text (self->priv->status_icon, tooltip);
    gchar *name = get_icon_name_from_percent (self->priv->active_percent);
    xapp_status_icon_set_icon_name (self->priv->status_icon, name);
    g_free (name);
	g_free (tooltip);
    g_free (launchpad_sucks);

	xapp_status_icon_set_visible (self->priv->status_icon, self->priv->should_show_status_icon);
}

static gboolean
progress_window_delete_event (GtkWidget *widget,
			      GdkEvent *event,
			      NemoProgressUIHandler *self)
{
#ifdef NEMO_SMPL
    progress_ui_handler_clear_completed (self);
    self->priv->awaiting_dock_host = FALSE;
    progress_ui_handler_hide (self);
#else
    gtk_widget_hide (widget);
#endif

    self->priv->should_show_status_icon = TRUE;
    progress_ui_handler_update_status_icon (self);

    return TRUE;
}

#ifdef NEMO_SMPL
static void
progress_window_close_clicked (GtkButton *button,
                               NemoProgressUIHandler *self)
{
    progress_window_delete_event (self->priv->progress_window, NULL, self);
}

static gboolean
progress_window_key_press (GtkWidget *widget, GdkEventKey *event,
                           NemoProgressUIHandler *self)
{
    if (gdk_keyval_to_lower (event->keyval) == GDK_KEY_c &&
        (event->state & gtk_accelerator_get_default_mod_mask ()) == GDK_MOD1_MASK) {
        progress_window_close_clicked (NULL, self);
        return TRUE;
    }
    if ((event->state & gtk_accelerator_get_default_mod_mask ()) == 0 &&
        (event->keyval == GDK_KEY_Escape || event->keyval == GDK_KEY_Return ||
         event->keyval == GDK_KEY_KP_Enter || event->keyval == GDK_KEY_ISO_Enter)) {
        progress_window_close_clicked (NULL, self);
        return TRUE;
    }
    return FALSE;
}

static void
progress_window_shown (GtkWidget *widget, NemoProgressUIHandler *self)
{
    if (self->priv->shutting_down) {
        gtk_widget_hide (widget);
        return;
    }
    if (!self->priv->window_held) {
        g_application_hold (G_APPLICATION (nemo_application_get_singleton ()));
        self->priv->window_held = TRUE;
    }
}

static void
progress_window_hidden (GtkWidget *widget, NemoProgressUIHandler *self)
{
    if (self->priv->window_held) {
        self->priv->window_held = FALSE;
        g_application_release (G_APPLICATION (nemo_application_get_singleton ()));
    }
}

static GtkWidget *
get_dock_area (GtkWindow *window)
{
    if (window == NULL || !NEMO_IS_WINDOW (window) ||
        gtk_widget_in_destruction (GTK_WIDGET (window)))
        return NULL;
    return nemo_window_get_transfer_area (NEMO_WINDOW (window));
}

static GtkWindow *
find_dock_window (NemoProgressUIHandler *self)
{
    GtkWindow *window = g_weak_ref_get (&self->priv->preferred_window);
    if (get_dock_area (window) != NULL)
        return window;
    g_clear_object (&window);
    GApplication *app = G_APPLICATION (nemo_application_get_singleton ());
    if (GTK_IS_APPLICATION (app)) {
        for (GList *l = gtk_application_get_windows (GTK_APPLICATION (app)); l != NULL; l = l->next) {
            if (get_dock_area (l->data) != NULL && gtk_widget_get_visible (l->data))
                return g_object_ref (l->data);
        }
    }
    return NULL;
}

static void
update_dock_button (NemoProgressUIHandler *self)
{
    if (self->priv->dock_button == NULL)
        return;
    GtkWindow *window = find_dock_window (self);
    gboolean docked = self->priv->dock_window != NULL;
    gtk_button_set_label (GTK_BUTTON (self->priv->dock_button), docked ? _("_Undock") : _("_Dock"));
    gtk_widget_set_sensitive (self->priv->dock_button,
        (docked || window != NULL) &&
        g_settings_is_writable (nemo_preferences, NEMO_PREFERENCES_DOCK_FILE_TRANSFERS));
    gtk_widget_set_tooltip_text (self->priv->dock_button, docked ?
        _("Show file operations in a separate window") : window != NULL ?
        _("Dock file operations at the bottom of Nemo") : _("Open a Nemo window to dock file operations"));
    g_clear_object (&window);
}

static void
reparent_dialogs (NemoProgressUIHandler *self)
{
    GtkWindow *parent = self->priv->dock_window != NULL ?
        self->priv->dock_window : GTK_WINDOW (self->priv->progress_window);
    for (GList *l = self->priv->dialogs; l != NULL; l = l->next) {
        GtkWindow *dialog = l->data;
        /* Changing the stacking parent must preserve the original modal grab. */
        GtkWindowGroup *group = g_object_ref (gtk_window_get_group (dialog));
        gtk_window_set_transient_for (dialog, parent);
        gtk_window_group_add_window (group, dialog);
        g_object_unref (group);
    }
}

static void
move_progress_content (NemoProgressUIHandler *self, GtkWidget *parent)
{
    GtkWidget *content = self->priv->window_vbox;
    GtkWidget *old_parent = gtk_widget_get_parent (content);
    if (old_parent == parent)
        return;
    g_object_ref (content);
    gtk_container_remove (GTK_CONTAINER (old_parent), content);
    gtk_container_add (GTK_CONTAINER (parent), content);
    g_object_unref (content);
}

static void
dock_window_destroyed (GtkWidget *window, NemoProgressUIHandler *self)
{
    progress_ui_handler_undock (self);
    g_weak_ref_set (&self->priv->preferred_window, NULL);
    self->priv->awaiting_dock_host = TRUE;
    self->priv->should_show_status_icon = TRUE;
    progress_ui_handler_update_status_icon (self);
}

static void
progress_ui_handler_undock (NemoProgressUIHandler *self)
{
    if (self->priv->dock_window == NULL)
        return;
    g_signal_handlers_disconnect_by_func (self->priv->dock_window, dock_window_destroyed, self);
    g_signal_handlers_disconnect_by_func (self->priv->dock_area, progress_window_key_press, self);
    gtk_widget_hide (self->priv->dock_area);
    move_progress_content (self, self->priv->progress_window);
    self->priv->dock_window = NULL;
    self->priv->dock_area = NULL;
    reparent_dialogs (self);
    gtk_window_set_default (GTK_WINDOW (self->priv->progress_window), self->priv->close_button);
    update_dock_button (self);
}

static void
progress_ui_handler_dock (NemoProgressUIHandler *self, GtkWindow *window)
{
    GtkWidget *area = get_dock_area (window);
    g_return_if_fail (area != NULL);
    if (window != self->priv->dock_window) {
        progress_ui_handler_undock (self);
        gtk_window_set_default (GTK_WINDOW (self->priv->progress_window), NULL);
        move_progress_content (self, area);
        self->priv->dock_window = window;
        self->priv->dock_area = area;
        g_signal_connect_object (window, "destroy", G_CALLBACK (dock_window_destroyed), self, 0);
        g_signal_connect_object (area, "key-press-event", G_CALLBACK (progress_window_key_press), self, 0);
        reparent_dialogs (self);
    }
    gtk_widget_hide (self->priv->progress_window);
    gtk_widget_show (area);
    GtkWidget *paned = gtk_widget_get_parent (area);
    if (GTK_IS_PANED (paned)) {
        gboolean positioned;
        g_object_get (paned, "position-set", &positioned, NULL);
        int height = gtk_widget_get_allocated_height (paned);
        if (height > 1 && (!positioned || gtk_paned_get_position (GTK_PANED (paned)) >= height - 20))
            gtk_paned_set_position (GTK_PANED (paned), height - MIN (280, height / 3));
    }
    self->priv->awaiting_dock_host = FALSE;
    update_dock_button (self);
}

static void
progress_ui_handler_hide (NemoProgressUIHandler *self)
{
    if (self->priv->dock_area != NULL)
        gtk_widget_hide (self->priv->dock_area);
    if (self->priv->progress_window != NULL)
        gtk_widget_hide (self->priv->progress_window);
}

static void
progress_ui_handler_present (NemoProgressUIHandler *self, gboolean user_requested)
{
    if (self->priv->shutting_down)
        return;
    progress_ui_handler_ensure_window (self);
    if (g_settings_get_boolean (nemo_preferences, NEMO_PREFERENCES_DOCK_FILE_TRANSFERS)) {
        GtkWindow *window = find_dock_window (self);
        if (window != NULL) {
            progress_ui_handler_dock (self, window);
            self->priv->should_show_status_icon = FALSE;
            progress_ui_handler_hide_status (self);
            if (user_requested)
                gtk_window_present (window);
            g_object_unref (window);
            return;
        }
        self->priv->awaiting_dock_host = TRUE;
        if (!user_requested) {
            progress_ui_handler_hide (self);
            self->priv->should_show_status_icon = TRUE;
            progress_ui_handler_update_status_icon (self);
            return;
        }
    } else
        self->priv->awaiting_dock_host = FALSE;
    progress_ui_handler_undock (self);
    update_dock_button (self);
    self->priv->should_show_status_icon = FALSE;
    progress_ui_handler_hide_status (self);
    gtk_window_present (GTK_WINDOW (self->priv->progress_window));
}

static void
dock_button_clicked (GtkButton *button, NemoProgressUIHandler *self)
{
    if (!g_settings_set_boolean (nemo_preferences, NEMO_PREFERENCES_DOCK_FILE_TRANSFERS,
                                  self->priv->dock_window == NULL)) {
        g_warning ("Could not save file-operation docking preference");
        return;
    }
    progress_ui_handler_present (self, TRUE);
}

static void
nemo_window_mapped (GtkWidget *window, NemoProgressUIHandler *self)
{
    if (self->priv->shutting_down)
        return;
    if (self->priv->awaiting_dock_host && get_dock_area (GTK_WINDOW (window)) != NULL &&
        (self->priv->active_infos > 0 || self->priv->completed_count > 0) &&
        g_settings_get_boolean (nemo_preferences, NEMO_PREFERENCES_DOCK_FILE_TRANSFERS)) {
        g_weak_ref_set (&self->priv->preferred_window, window);
        progress_ui_handler_present (self, FALSE);
    }
    update_dock_button (self);
}

static void
nemo_window_added (GtkApplication *application, GtkWindow *window, NemoProgressUIHandler *self)
{
    g_signal_connect_object (window, "map", G_CALLBACK (nemo_window_mapped), self, G_CONNECT_AFTER);
}

static void
decision_dialog_destroyed (GtkWidget *dialog, NemoProgressUIHandler *self)
{
    self->priv->dialogs = g_list_remove (self->priv->dialogs, dialog);
}

static gboolean
show_transfer_result (NemoProgressInfo *info)
{
    NemoProgressResult result;
    if (g_settings_get_boolean (nemo_preferences, NEMO_PREFERENCES_SHOW_SUCCESSFUL_TRANSFERS))
        return TRUE;
    return !nemo_progress_info_get_result (info, &result) ||
           result.outcome != NEMO_PROGRESS_OUTCOME_SUCCESS ||
           result.failed_items > 0 || result.skipped_items > 0 ||
           result.unverified_retained_files > 0;
}
#endif

static void
ensure_first_separator_hidden (NemoProgressUIHandler *self)
{
    GList *l = gtk_container_get_children (GTK_CONTAINER (self->priv->list));

    if (l == NULL)
        return;

    NemoProgressInfoWidgetPriv *priv = NEMO_PROGRESS_INFO_WIDGET (l->data)->priv;

    gtk_widget_hide (GTK_WIDGET (priv->separator));

    g_list_free (l);
}

static void
progress_ui_handler_sort_by_active (NemoProgressUIHandler *self)
{
    gint first_pending = -1;
    gint current_index = 0;
    GList *iter;
    GList *l = gtk_container_get_children (GTK_CONTAINER (self->priv->list));

    if (l == NULL)
        return;

    for (iter = l; iter != NULL; iter = iter->next) {
        NemoProgressInfoWidgetPriv *priv = NEMO_PROGRESS_INFO_WIDGET (iter->data)->priv;

        if (nemo_progress_info_get_is_started (priv->info)) {
            if (first_pending > 0) {
                gtk_box_reorder_child (GTK_BOX (self->priv->list), GTK_WIDGET (iter->data), first_pending);
                break;
            }
        } else {
            if (first_pending == -1) {
                first_pending = current_index;
            }
        }

        current_index++;
    }

    g_list_free (l);
}

static void
progress_ui_handler_ensure_window (NemoProgressUIHandler *self)
{
    NemoProgressUIHandlerPriv *priv = NEMO_PROGRESS_UI_HANDLER (self)->priv;

    GtkWidget *main_box, *progress_window;
    GtkWidget *w, *frame;

	if (self->priv->progress_window != NULL) {
		return;
	}
	
	progress_window = xapp_gtk_window_new (GTK_WINDOW_TOPLEVEL);
	self->priv->progress_window = progress_window;

    gtk_window_set_type_hint (GTK_WINDOW (progress_window), GDK_WINDOW_TYPE_HINT_DIALOG);
    gtk_window_set_resizable (GTK_WINDOW (progress_window), FALSE);
    gtk_window_set_default_size (GTK_WINDOW (progress_window), 500, -1);

	gtk_window_set_title (GTK_WINDOW (progress_window),
			      _("File Operations"));
	gtk_window_set_wmclass (GTK_WINDOW (progress_window),
				"file_progress", "Nemo");
	gtk_window_set_position (GTK_WINDOW (progress_window),
				 GTK_WIN_POS_CENTER);
	xapp_gtk_window_set_icon_name (XAPP_GTK_WINDOW (progress_window),
                                   "system-run");

	main_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
	gtk_container_add (GTK_CONTAINER (progress_window),
                       main_box);
	self->priv->window_vbox = main_box;

#ifdef NEMO_SMPL
    GtkWidget *scroll = gtk_scrolled_window_new (NULL, NULL);
    GtkWidget *body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
    gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_min_content_height (GTK_SCROLLED_WINDOW (scroll), 80);
    gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroll), 350);
    gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroll), TRUE);
    gtk_container_add (GTK_CONTAINER (scroll), body);
    gtk_box_pack_start (GTK_BOX (main_box), scroll, TRUE, TRUE, 0);
#else
    GtkWidget *body = main_box;
#endif
    frame = gtk_frame_new (NULL);
    gtk_frame_set_shadow_type (GTK_FRAME (frame), GTK_SHADOW_NONE);

    w = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    priv->list = w;
    gtk_container_add (GTK_CONTAINER (frame), w);

    g_object_set (priv->list,
                  "margin-left", 5,
                  "margin-right", 5,
                  "margin-top", 5,
                  "margin-bottom", 5,
                  NULL);

    gtk_box_pack_start (GTK_BOX (body), frame, FALSE, FALSE, 0);
#ifdef NEMO_SMPL
    priv->completed_section = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *completed_heading = gtk_label_new (_("Finished operations (newest first)"));
    gtk_label_set_xalign (GTK_LABEL (completed_heading), 0.0);
    gtk_widget_set_margin_start (completed_heading, 12);
    gtk_box_pack_start (GTK_BOX (priv->completed_section), completed_heading, FALSE, FALSE, 6);
    priv->completed_list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width (GTK_CONTAINER (priv->completed_list), 12);
    gtk_container_add (GTK_CONTAINER (priv->completed_section), priv->completed_list);
    gtk_box_pack_start (GTK_BOX (body), priv->completed_section, FALSE, FALSE, 0);
    priv->history_notice = gtk_label_new (_("Only the latest 50 completed operations are shown."));
    gtk_box_pack_start (GTK_BOX (body), priv->history_notice, FALSE, FALSE, 4);
    priv->quiet_check = gtk_check_button_new_with_label (_("Don't show successful transfers again"));
    gtk_widget_set_tooltip_text (priv->quiet_check,
        _("Errors and incomplete transfers will still be reported. Verification remains unchanged."));
    gtk_widget_set_margin_start (priv->quiet_check, 12);
    gtk_widget_set_margin_end (priv->quiet_check, 12);
    gtk_widget_set_no_show_all (priv->quiet_check, TRUE);
    g_settings_bind (nemo_preferences, NEMO_PREFERENCES_SHOW_SUCCESSFUL_TRANSFERS,
                     priv->quiet_check, "active", G_SETTINGS_BIND_INVERT_BOOLEAN);
    gtk_box_pack_start (GTK_BOX (main_box), priv->quiet_check, FALSE, FALSE, 0);
    GtkWidget *buttons = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_container_set_border_width (GTK_CONTAINER (buttons), 12);
    gtk_box_pack_start (GTK_BOX (main_box), buttons, FALSE, FALSE, 0);
    priv->dock_button = gtk_button_new_with_mnemonic (_("_Dock"));
    g_signal_connect (priv->dock_button, "clicked", G_CALLBACK (dock_button_clicked), self);
    gtk_box_pack_start (GTK_BOX (buttons), priv->dock_button, FALSE, FALSE, 0);
    w = gtk_button_new_with_mnemonic (_("_Close"));
    gtk_widget_set_tooltip_text (w, _("Close file operations (Alt+C) without cancelling transfers"));
    priv->close_button = w;
    gtk_box_pack_end (GTK_BOX (buttons), w, FALSE, FALSE, 0);
    gtk_widget_set_can_default (w, TRUE);
    gtk_widget_grab_default (w);
    gtk_widget_grab_focus (w);
    g_signal_connect (w, "clicked", G_CALLBACK (progress_window_close_clicked), self);
    g_signal_connect (progress_window, "key-press-event",
                      G_CALLBACK (progress_window_key_press), self);
    g_signal_connect (progress_window, "show", G_CALLBACK (progress_window_shown), self);
    g_signal_connect (progress_window, "hide", G_CALLBACK (progress_window_hidden), self);
#endif
    gtk_widget_show_all (main_box);
#ifdef NEMO_SMPL
    gtk_widget_hide (priv->completed_section);
    gtk_widget_hide (priv->history_notice);
    update_dock_button (self);
#endif

	g_signal_connect (progress_window,
			  "delete-event",
			  (GCallback) progress_window_delete_event, self);
}

static void
progress_ui_handler_add_to_window (NemoProgressUIHandler *self,
				   NemoProgressInfo *info)
{
	GtkWidget *progress;

	progress = nemo_progress_info_widget_new (info);

	progress_ui_handler_ensure_window (self);

    gtk_box_pack_start (GTK_BOX (self->priv->list), progress, FALSE, FALSE, 0);
    gtk_widget_show (progress);

    ensure_first_separator_hidden (self);
    progress_ui_handler_sort_by_active (self);
}

#ifndef NEMO_SMPL
static void
progress_ui_handler_show_complete_notification (NemoProgressUIHandler *self)
{
	GNotification *complete_notification;

	complete_notification = g_notification_new (_("File Operations"));
	g_notification_set_body (complete_notification, _("All file operations have been successfully completed"));
	
	g_application_send_notification (G_APPLICATION (nemo_application_get_singleton ()), NULL, complete_notification);
	g_object_unref (complete_notification);
}
#endif

static void
progress_ui_handler_hide_status (NemoProgressUIHandler *self)
{
	if (self->priv->status_icon != NULL) {
        self->priv->should_show_status_icon = FALSE;
		xapp_status_icon_set_visible (self->priv->status_icon, FALSE);
	}
}

#ifndef NEMO_SMPL
static void
progress_info_finished_cb (NemoProgressInfo *info,
			   NemoProgressUIHandler *self)
{
	self->priv->active_infos--;
	self->priv->infos = g_list_remove (self->priv->infos, info);

	if (self->priv->active_infos > 0) {
		if (!gtk_widget_get_visible (self->priv->progress_window)) {
			progress_ui_handler_update_status_icon (self);
		}
        ensure_first_separator_hidden (self);
	} else {
		if (gtk_widget_get_visible (self->priv->progress_window)) {
			gtk_widget_hide (self->priv->progress_window);
		} else {
			progress_ui_handler_hide_status (self);
			progress_ui_handler_show_complete_notification (self);
		}
	}
}
#endif

static void
progress_info_changed_cb (NemoProgressInfo *info,
			   NemoProgressUIHandler *self)
{	
#ifdef NEMO_SMPL
    if (self->priv->progress_window == NULL)
        return;
#endif
	if (g_list_length(self->priv->infos) > 0) {
        NemoProgressInfo *first_info = (NemoProgressInfo *) g_list_first(self->priv->infos)->data;
        GList *l;
        g_autofree gchar *status = nemo_progress_info_get_status (first_info);
#ifdef NEMO_SMPL
        g_autofree gchar *details = nemo_progress_info_get_details (first_info);
        g_autofree gchar *phase = g_strdup_printf ("%s - %s", status, details);
        const gchar *title = phase;
#else
        const gchar *title = status;
#endif
        double progress = 0.0;
        int i = 0;
        gboolean indeterminate = FALSE;
        for (l = self->priv->infos; l != NULL; l = l->next) {
            if (nemo_progress_info_get_is_finished (l->data)) {
                continue;
            }
            double current = nemo_progress_info_get_smooth_progress (l->data);
            indeterminate |= current < 0;
            progress += MAX (current, 0);
            i++;
        }
        progress = i > 0 ? progress / i : 0;
        self->priv->active_indeterminate = indeterminate;
        self->priv->active_percent = 0;
        if (!indeterminate && progress > 0) {
            int iprogress = progress * 100;
            gchar *str = g_strdup_printf (_("%d%% %s"), iprogress, title);
            gtk_window_set_title (GTK_WINDOW (self->priv->progress_window), str);
            xapp_gtk_window_set_progress (XAPP_GTK_WINDOW (self->priv->progress_window), iprogress);
            g_free (str);
            self->priv->active_percent = iprogress;
        }
        else {
            gtk_window_set_title (GTK_WINDOW (self->priv->progress_window), title);
            xapp_gtk_window_set_progress (XAPP_GTK_WINDOW (self->priv->progress_window), 0);
        }
        if (self->priv->should_show_status_icon)
            progress_ui_handler_update_status_icon (self);
    } 
}

static void
progress_info_started_cb (NemoProgressUIHandler *self)
{
#ifdef NEMO_SMPL
    if (self->priv->list == NULL)
        return;
#endif
    progress_ui_handler_sort_by_active (self);
    ensure_first_separator_hidden (self);
}

#ifndef NEMO_SMPL
static void
handle_new_progress_info (NemoProgressUIHandler *self,
			  NemoProgressInfo *info)
{
	self->priv->infos = g_list_append (self->priv->infos, info);	
	
	g_signal_connect_after (info, "finished",
			  G_CALLBACK (progress_info_finished_cb), self);

    g_signal_connect_swapped (info, "started",
              G_CALLBACK (progress_info_started_cb), self);
			  
	g_signal_connect (info, "progress-changed",
			  G_CALLBACK (progress_info_changed_cb), self);

	self->priv->active_infos++;

	if (self->priv->active_infos == 1) {
		/* this is the only active operation, present the window */
		progress_ui_handler_add_to_window (self, info);
        gtk_window_present (GTK_WINDOW (self->priv->progress_window));
        gchar *details = nemo_progress_info_get_details (info);
		gtk_window_set_title (GTK_WINDOW (self->priv->progress_window), details);
        g_free (details);
        xapp_gtk_window_set_icon_name (XAPP_GTK_WINDOW (self->priv->progress_window), "system-run");
	} else {
		progress_ui_handler_add_to_window (self, info);
        if (self->priv->should_show_status_icon) {
            progress_ui_handler_update_status_icon (self);
        }
        if (gtk_widget_get_visible (GTK_WIDGET (self->priv->progress_window))) {
            gtk_window_present (GTK_WINDOW (self->priv->progress_window));
        }
	}
}

typedef struct {
	NemoProgressInfo *info;
	NemoProgressUIHandler *self;
} TimeoutData;

static void
timeout_data_free (TimeoutData *data)
{
	g_clear_object (&data->self);
	g_clear_object (&data->info);

	g_free (data);
}

static TimeoutData *
timeout_data_new (NemoProgressUIHandler *self,
		  NemoProgressInfo *info)
{
	TimeoutData *retval;

	retval = g_new0 (TimeoutData, 1);
	retval->self = g_object_ref (self);
	retval->info = g_object_ref (info);

	return retval;
}

static gboolean
new_op_queued_timeout (TimeoutData *data)
{
	NemoProgressInfo *info = data->info;
	NemoProgressUIHandler *self = data->self;

	if (nemo_progress_info_get_is_paused (info)) {
		return TRUE;
	}

	if (!nemo_progress_info_get_is_finished (info)) {
		handle_new_progress_info (self, info);
	}

	timeout_data_free (data);

	return FALSE;
}

static void
release_application (NemoProgressInfo *info,
		     NemoProgressUIHandler *self)
{
	NemoApplication *app;

	/* release the GApplication hold we acquired */
	app = nemo_application_get_singleton ();
	g_application_release (G_APPLICATION (app));
}

static void
progress_info_queued_cb (NemoProgressInfo *info,
			  NemoProgressUIHandler *self)
{
	NemoApplication *app;
	TimeoutData *data;

	/* hold GApplication so we never quit while there's an operation pending */
	app = nemo_application_get_singleton ();
	g_application_hold (G_APPLICATION (app));

	g_signal_connect (info, "finished",
			  G_CALLBACK (release_application), self);

	data = timeout_data_new (self, info);

	/* timeout for the progress window to appear */
	g_timeout_add_seconds (2,
			       (GSourceFunc) new_op_queued_timeout,
			       data);
}
#else
typedef struct {
    NemoProgressUIHandler *self;
    NemoProgressInfo *info;
    guint timeout_id;
} OperationWatch;

static void
operation_watch_free (gpointer data)
{
    OperationWatch *watch = data;

    if (watch->timeout_id != 0)
        g_source_remove (watch->timeout_id);
    g_signal_handlers_disconnect_by_data (watch->info, watch);
    g_signal_handlers_disconnect_by_data (watch->info, watch->self);
    g_object_unref (watch->info);
    g_application_release (G_APPLICATION (nemo_application_get_singleton ()));
    g_free (watch);
}

static void
progress_ui_handler_dismiss_result (GtkWidget *label)
{
    const char *id = g_object_get_data (G_OBJECT (label), "notification-id");

    if (id != NULL)
        g_application_withdraw_notification (G_APPLICATION (nemo_application_get_singleton ()), id);
    gtk_widget_destroy (label);
}

static void
progress_ui_handler_clear_completed (NemoProgressUIHandler *self)
{
    if (self->priv->completed_list == NULL)
        return;
    GList *children = gtk_container_get_children (GTK_CONTAINER (self->priv->completed_list));

    g_list_free_full (children, (GDestroyNotify) progress_ui_handler_dismiss_result);
    self->priv->completed_count = 0;
    gtk_widget_hide (self->priv->completed_section);
    gtk_widget_hide (self->priv->quiet_check);
    gtk_widget_hide (self->priv->history_notice);
}

static GtkWidget *
completion_label_new (const char *text)
{
    GtkWidget *label = gtk_label_new (text);

    gtk_label_set_xalign (GTK_LABEL (label), 0.0);
    gtk_label_set_line_wrap (GTK_LABEL (label), TRUE);
    gtk_label_set_line_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars (GTK_LABEL (label), 65);
    gtk_label_set_selectable (GTK_LABEL (label), TRUE);
    return label;
}

static GtkWidget *
progress_ui_handler_add_completed (NemoProgressUIHandler *self,
                                   const char *summary,
                                   const char *text,
                                   gboolean expand_details,
                                   NemoProgressOutcome outcome)
{
    GtkWidget *row, *label, *details;

    progress_ui_handler_ensure_window (self);
    if (self->priv->completed_count == COMPLETION_HISTORY_LIMIT) {
        GList *children = gtk_container_get_children (GTK_CONTAINER (self->priv->completed_list));
        progress_ui_handler_dismiss_result (GTK_WIDGET (g_list_last (children)->data));
        g_list_free (children);
        self->priv->completed_count--;
        gtk_widget_show (self->priv->history_notice);
    }
    row = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
    g_object_set_data_full (G_OBJECT (row), "result-text", g_strdup (text), g_free);
    if (outcome == NEMO_PROGRESS_OUTCOME_SUCCESS) {
        GtkWidget *bar = gtk_progress_bar_new ();
        gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (bar), 1.0);
        gtk_progress_bar_set_show_text (GTK_PROGRESS_BAR (bar), TRUE);
        gtk_progress_bar_set_text (GTK_PROGRESS_BAR (bar), _("100% - Done"));
        g_object_set_data (G_OBJECT (row), "completion-bar", bar);
        gtk_box_pack_start (GTK_BOX (row), bar, FALSE, FALSE, 0);
    }
    label = completion_label_new (summary);
    g_object_set_data (G_OBJECT (row), "summary-label", label);
    gtk_box_pack_start (GTK_BOX (row), label, FALSE, FALSE, 0);
    details = gtk_expander_new_with_mnemonic (_("_Details"));
    g_object_set_data (G_OBJECT (row), "details-expander", details);
    gtk_container_add (GTK_CONTAINER (details), completion_label_new (text));
    gtk_expander_set_expanded (GTK_EXPANDER (details), expand_details);
    gtk_box_pack_start (GTK_BOX (row), details, FALSE, FALSE, 0);
    gtk_box_pack_start (GTK_BOX (self->priv->completed_list), row, FALSE, FALSE, 0);
    gtk_box_reorder_child (GTK_BOX (self->priv->completed_list), row, 0);
    gtk_widget_show_all (row);
    gtk_widget_show (self->priv->completed_section);
    gtk_widget_show (self->priv->quiet_check);
    self->priv->completed_count++;
    return row;
}

static void
progress_ui_handler_show_results (GSimpleAction *action,
                                  GVariant *parameter,
                                  NemoProgressUIHandler *self)
{
    const char *text = g_variant_get_string (parameter, NULL);
    gboolean found = FALSE;

    if (self->priv->shutting_down)
        return;
    if (strlen (text) > COMPLETION_TEXT_LIMIT || !g_utf8_validate (text, -1, NULL)) {
        g_warning ("Ignoring an invalid file-operation notification result");
        return;
    }

    /* The notification carries its result across application restarts. */
    if (self->priv->completed_list != NULL) {
        GList *children = gtk_container_get_children (GTK_CONTAINER (self->priv->completed_list));
        for (GList *l = children; l != NULL; l = l->next) {
            if (g_strcmp0 (text, g_object_get_data (G_OBJECT (l->data), "result-text")) == 0) {
                found = TRUE;
                break;
            }
        }
        g_list_free (children);
    }
    if (!found) {
        progress_ui_handler_add_completed (self, _("Earlier completion notification"),
                                           text, TRUE, NEMO_PROGRESS_OUTCOME_UNKNOWN);
    }
    self->priv->should_show_status_icon = FALSE;
    progress_ui_handler_hide_status (self);
    progress_ui_handler_present (self, TRUE);
}

static gboolean
progress_window_is_visible (NemoProgressUIHandler *self)
{
    GdkWindow *window;

    GtkWidget *toplevel = self->priv->dock_window != NULL ?
        GTK_WIDGET (self->priv->dock_window) : self->priv->progress_window;
    if (toplevel == NULL || !gtk_widget_get_visible (toplevel) ||
        (self->priv->dock_area != NULL && !gtk_widget_get_visible (self->priv->dock_area)))
        return FALSE;
    if (self->priv->dock_window != NULL) {
        if (!gtk_window_is_active (self->priv->dock_window))
            return FALSE;
        GtkWidget *paned = gtk_widget_get_parent (self->priv->dock_area);
        if (GTK_IS_PANED (paned) && gtk_widget_get_allocated_height (paned) > 20 &&
            gtk_paned_get_position (GTK_PANED (paned)) >= gtk_widget_get_allocated_height (paned) - 20)
            return FALSE;
    }
    window = gtk_widget_get_window (toplevel);
    return window == NULL || !(gdk_window_get_state (window) & GDK_WINDOW_STATE_ICONIFIED);
}

static void
operation_finished (NemoProgressInfo *info, OperationWatch *watch)
{
    NemoProgressUIHandler *self = watch->self;
    NemoProgressResult result;
    gboolean transfer = nemo_progress_info_get_result (info, &result) &&
                        result.operation != NEMO_PROGRESS_OPERATION_UNKNOWN;
    gboolean report = transfer && show_transfer_result (info);
    g_autofree char *text = transfer ? nemo_progress_info_get_completion_text (info) : NULL;
    g_autofree char *summary = transfer ? nemo_progress_info_get_completion_summary (info) : NULL;
    gboolean visible = progress_window_is_visible (self);
    GtkWidget *row = NULL;

    self->priv->active_infos--;
    self->priv->infos = g_list_remove (self->priv->infos, info);
    if (self->priv->list != NULL) {
        GList *children = gtk_container_get_children (GTK_CONTAINER (self->priv->list));
        for (GList *l = children; l != NULL; l = l->next) {
            NemoProgressInfoWidget *widget = NEMO_PROGRESS_INFO_WIDGET (l->data);
            if (widget->priv->info == info)
                gtk_widget_destroy (GTK_WIDGET (widget));
        }
        g_list_free (children);
    }
    /* Generic jobs (permissions, trash, etc.) report errors in their own dialogs;
     * they do not supply a transfer result to preserve in this history. */
    if (report)
        row = progress_ui_handler_add_completed (self, summary, text,
                                                 result.outcome != NEMO_PROGRESS_OUTCOME_SUCCESS,
                                                 result.outcome);
    if (self->priv->list != NULL)
        ensure_first_separator_hidden (self);
    if (self->priv->active_infos == 0 && self->priv->progress_window != NULL) {
        self->priv->active_percent = 0;
        self->priv->active_indeterminate = FALSE;
        gtk_window_set_title (GTK_WINDOW (self->priv->progress_window), _("File Operations"));
        xapp_gtk_window_set_progress (XAPP_GTK_WINDOW (self->priv->progress_window), 0);
        if (self->priv->completed_count == 0)
            progress_ui_handler_hide (self);
    } else {
        progress_info_changed_cb (NULL, self);
    }
    if (report && !visible) {
        GNotification *notification = g_notification_new (_("File operation finished"));
        GIcon *icon = g_themed_icon_new ("system-file-manager");
        char *id = g_strdup_printf ("file-operation-%" G_GINT64_FORMAT,
                                    g_get_monotonic_time ());

        g_object_set_data_full (G_OBJECT (row), "notification-id", id, g_free);
        g_notification_set_body (notification, summary);
        g_notification_set_icon (notification, icon);
        g_notification_set_default_action_and_target (notification,
                                                      "app.show-file-operation-results",
                                                      "s", text);
        g_application_send_notification (G_APPLICATION (nemo_application_get_singleton ()),
                                         id, notification);
        g_object_unref (icon);
        g_object_unref (notification);
        self->priv->should_show_status_icon = TRUE;
    }
    progress_ui_handler_update_status_icon (self);

    /* Release the job hold only after a visible summary has acquired its hold. */
    g_hash_table_remove (self->priv->operations, info);
}

static gboolean
operation_show_timeout (gpointer data)
{
    OperationWatch *watch = data;
    NemoProgressUIHandler *self = watch->self;
    gboolean first_window = self->priv->progress_window == NULL;

    if (nemo_progress_info_get_is_paused (watch->info))
        return G_SOURCE_CONTINUE;
    watch->timeout_id = 0;
    if (!nemo_progress_info_get_is_finished (watch->info)) {
        progress_ui_handler_add_to_window (self, watch->info);
        progress_info_changed_cb (watch->info, self);
        if (first_window || !self->priv->should_show_status_icon)
            progress_ui_handler_present (self, FALSE);
        progress_ui_handler_update_status_icon (self);
    }
    return G_SOURCE_REMOVE;
}

static void
progress_info_queued_cb (NemoProgressInfo *info,
                         NemoProgressUIHandler *self)
{
    OperationWatch *watch;
    NemoProgressResult result;
    gboolean immediate, new_batch;

    if (self->priv->shutting_down)
        return;
    if (g_hash_table_contains (self->priv->operations, info))
        return;
    immediate = nemo_progress_info_get_result (info, &result) &&
                (result.operation == NEMO_PROGRESS_OPERATION_COPY ||
                 result.operation == NEMO_PROGRESS_OPERATION_MOVE);
    new_batch = self->priv->active_infos == 0;
    if (new_batch) {
        self->priv->should_show_status_icon = FALSE;
        GtkWindow *origin = nemo_progress_info_get_parent_window (info);
        g_weak_ref_set (&self->priv->preferred_window, origin);
        g_clear_object (&origin);
    }
    watch = g_new0 (OperationWatch, 1);
    watch->self = self;
    watch->info = g_object_ref (info);
    g_application_hold (G_APPLICATION (nemo_application_get_singleton ()));
    g_hash_table_insert (self->priv->operations, info, watch);
    self->priv->infos = g_list_append (self->priv->infos, info);
    self->priv->active_infos++;
    g_signal_connect_after (info, "finished", G_CALLBACK (operation_finished), watch);
    g_signal_connect_swapped (info, "started", G_CALLBACK (progress_info_started_cb), self);
    g_signal_connect (info, "progress-changed", G_CALLBACK (progress_info_changed_cb), self);
    g_signal_connect (info, "changed", G_CALLBACK (progress_info_changed_cb), self);
    if (immediate) {
        if (nemo_progress_info_get_is_finished (info) && !show_transfer_result (info))
            return;
        /* Fast jobs can already be finished when their queued signal arrives.
         * Show their summary too, without relying on a tray or notifications. */
        if (!nemo_progress_info_get_is_finished (info))
            progress_ui_handler_add_to_window (self, info);
        else
            progress_ui_handler_ensure_window (self);
        progress_info_changed_cb (info, self);
        if (new_batch || (!progress_window_is_visible (self) &&
                          !self->priv->should_show_status_icon))
            progress_ui_handler_present (self, FALSE);
        progress_ui_handler_update_status_icon (self);
    } else {
        progress_info_changed_cb (info, self);
        watch->timeout_id = g_timeout_add_seconds (2, operation_show_timeout, watch);
    }
}
#endif

#ifdef NEMO_SMPL
static void
progress_info_show_dialog (NemoProgressInfo *info, GtkWindow *dialog,
                           NemoProgressUIHandler *self)
{
    if (self->priv->shutting_down)
        return;
    /* This also runs before the queued idle when a worker needs input quickly.
     * A later presentation of progress must stay behind the decision dialog. */
    progress_ui_handler_ensure_window (self);
    if (self->priv->dock_window == NULL &&
        g_settings_get_boolean (nemo_preferences, NEMO_PREFERENCES_DOCK_FILE_TRANSFERS)) {
        GtkWindow *origin = nemo_progress_info_get_parent_window (info);
        g_weak_ref_set (&self->priv->preferred_window, origin);
        g_clear_object (&origin);
        progress_ui_handler_present (self, FALSE);
    }
    if (g_list_find (self->priv->dialogs, dialog) == NULL) {
        self->priv->dialogs = g_list_prepend (self->priv->dialogs, dialog);
        g_signal_connect_object (dialog, "destroy", G_CALLBACK (decision_dialog_destroyed), self, 0);
    }
    reparent_dialogs (self);
}
#endif

static void
new_progress_info_cb (NemoProgressInfoManager *manager,
		      NemoProgressInfo *info,
		      NemoProgressUIHandler *self)
{
    g_signal_connect_object (info, "queued",
                             G_CALLBACK (progress_info_queued_cb), self, 0);
#ifdef NEMO_SMPL
    g_signal_connect_object (info, "show-dialog",
                             G_CALLBACK (progress_info_show_dialog), self, 0);
#endif
}

#ifdef NEMO_SMPL
void
nemo_progress_ui_handler_shutdown (NemoProgressUIHandler *self)
{
    if (self->priv->shutting_down)
        return;
    self->priv->shutting_down = TRUE;
    g_signal_handlers_disconnect_by_data (nemo_application_get_singleton (), self);
    progress_ui_handler_hide (self);
    progress_ui_handler_undock (self);
    for (GList *l = self->priv->dialogs; l != NULL; l = l->next)
        g_signal_handlers_disconnect_by_data (l->data, self);
    g_clear_pointer (&self->priv->dialogs, g_list_free);
    if (self->priv->manager != NULL) {
        g_signal_handlers_disconnect_by_data (self->priv->manager, self);
        GList *infos = nemo_progress_info_manager_get_all_infos (self->priv->manager);
        for (GList *l = infos; l != NULL; l = l->next)
            g_signal_handlers_disconnect_by_data (l->data, self);
    }
    if (self->priv->show_action != NULL) {
        g_simple_action_set_enabled (self->priv->show_action, FALSE);
        g_action_map_remove_action (G_ACTION_MAP (nemo_application_get_singleton ()),
                                    "show-file-operation-results");
        g_clear_object (&self->priv->show_action);
    }
    g_clear_pointer (&self->priv->operations, g_hash_table_unref);
    g_clear_pointer (&self->priv->infos, g_list_free);
    self->priv->active_infos = 0;
    if (self->priv->progress_window != NULL)
        gtk_widget_hide (self->priv->progress_window);
    if (self->priv->status_icon != NULL) {
        g_signal_handlers_disconnect_by_data (self->priv->status_icon, self);
        xapp_status_icon_set_visible (self->priv->status_icon, FALSE);
    }
}
#endif

static void
nemo_progress_ui_handler_dispose (GObject *obj)
{
	NemoProgressUIHandler *self = NEMO_PROGRESS_UI_HANDLER (obj);

#ifdef NEMO_SMPL
    nemo_progress_ui_handler_shutdown (self);
    if (self->priv->progress_window != NULL) {
        progress_window_hidden (self->priv->progress_window, self);
        gtk_widget_destroy (self->priv->progress_window);
        self->priv->progress_window = NULL;
    }
    g_clear_object (&self->priv->status_icon);
#endif
    if (self->priv->manager != NULL) {
        g_signal_handlers_disconnect_by_data (self->priv->manager, self);
    }
	g_clear_object (&self->priv->manager);

	G_OBJECT_CLASS (nemo_progress_ui_handler_parent_class)->dispose (obj);
}

static void
nemo_progress_ui_handler_finalize (GObject *obj)
{
#ifdef NEMO_SMPL
    g_weak_ref_clear (&NEMO_PROGRESS_UI_HANDLER (obj)->priv->preferred_window);
#endif
    G_OBJECT_CLASS (nemo_progress_ui_handler_parent_class)->finalize (obj);
}

static void
nemo_progress_ui_handler_init (NemoProgressUIHandler *self)
{
	self->priv = G_TYPE_INSTANCE_GET_PRIVATE (self, NEMO_TYPE_PROGRESS_UI_HANDLER,
						  NemoProgressUIHandlerPriv);

	self->priv->manager = nemo_progress_info_manager_new ();
	g_signal_connect (self->priv->manager, "new-progress-info",
			  G_CALLBACK (new_progress_info_cb), self);
    self->priv->should_show_status_icon = FALSE;
#ifdef NEMO_SMPL
    g_weak_ref_init (&self->priv->preferred_window, NULL);
    GApplication *app = G_APPLICATION (nemo_application_get_singleton ());
    if (GTK_IS_APPLICATION (app)) {
        g_signal_connect_object (app, "window-added", G_CALLBACK (nemo_window_added), self, 0);
        for (GList *l = gtk_application_get_windows (GTK_APPLICATION (app)); l != NULL; l = l->next)
            nemo_window_added (GTK_APPLICATION (app), l->data, self);
    }
    self->priv->operations = g_hash_table_new_full (g_direct_hash, g_direct_equal,
                                                   NULL, operation_watch_free);
    self->priv->show_action = g_simple_action_new ("show-file-operation-results", G_VARIANT_TYPE_STRING);
    g_signal_connect_object (self->priv->show_action, "activate",
                             G_CALLBACK (progress_ui_handler_show_results), self, 0);
    g_action_map_add_action (G_ACTION_MAP (nemo_application_get_singleton ()),
                             G_ACTION (self->priv->show_action));
#endif
}

static void
nemo_progress_ui_handler_class_init (NemoProgressUIHandlerClass *klass)
{
	GObjectClass *oclass;

	oclass = G_OBJECT_CLASS (klass);
	oclass->dispose = nemo_progress_ui_handler_dispose;
	oclass->finalize = nemo_progress_ui_handler_finalize;
	
	g_type_class_add_private (klass, sizeof (NemoProgressUIHandlerPriv));
}

NemoProgressUIHandler *
nemo_progress_ui_handler_new (void)
{
	return g_object_new (NEMO_TYPE_PROGRESS_UI_HANDLER, NULL);
}
