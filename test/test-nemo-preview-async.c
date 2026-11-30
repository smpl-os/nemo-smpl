/* Isolated GTK regressions: no Nemo application, desktop, or device access.
 * Include the widgets so delayed backend completions can be injected without
 * adding fault switches or test-only APIs to production code. */
#include <config.h>
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <libnemo-private/nemo-file-operations.h>
#include <libnemo-private/nemo-file-utilities.h>
#include "../src/nemo-quick-preview.h"
#ifdef HAVE_GSTREAMER
#include <gst/gst.h>
#include "preview-media-fixture.h"
#endif
#ifdef HAVE_LIBRAW
#include <libraw/libraw.h>
#endif

static GThread *main_thread;
static const char *test_program;
static GMutex delay_lock;
static GCond delay_cond;
static gboolean release_io;
static gint delayed_calls;
static gint finished_calls;
static gint delay_open;
static gint delay_info;
static gint delay_directory;
static gint delay_state;
static gint fail_state;
static gint fail_preview_thread;
static gint fail_media_push;
static guint heartbeats;
static GFile *delete_target;
static NemoDeleteCallback delete_callback;
static gpointer delete_callback_data;
static guint delete_calls;
static gboolean real_preview_delete;

int
__wrap_nemo_inhibit_power_manager (const char *message)
{
	return -1;
}

static void
test_preview_trash (GList *files, GtkWindow *parent, NemoDeleteCallback callback, gpointer data)
{
	g_assert_cmpuint (g_list_length (files), ==, 1);
	g_assert_true (NEMO_IS_QUICK_PREVIEW (parent));
	if (real_preview_delete) {
		nemo_file_operations_trash_or_delete (files, parent, callback, data);
		return;
	}
	delete_calls++;
	g_set_object (&delete_target, files->data);
	delete_callback = callback;
	delete_callback_data = data;
}

static GThread *
test_thread_try_new (const char *name, GThreadFunc function, gpointer data, GError **error)
{
	if (g_atomic_int_compare_and_exchange (&fail_preview_thread, 1, 0)) {
		g_set_error_literal (error, G_THREAD_ERROR, G_THREAD_ERROR_AGAIN, "Test thread unavailable");
		return NULL;
	}
	return g_thread_try_new (name, function, data, error);
}

static gboolean
test_pool_push (GThreadPool *pool, gpointer data, GError **error)
{
	gboolean queued = g_thread_pool_push (pool, data, error);
	if (queued && g_atomic_int_compare_and_exchange (&fail_media_push, 1, 0)) {
		/* GLib queues the item even when a thread-creation error is returned. */
		g_set_error_literal (error, G_THREAD_ERROR, G_THREAD_ERROR_AGAIN, "Test worker unavailable");
		return FALSE;
	}
	return queued;
}

static void
hold_backend (void)
{
	g_assert_true (g_thread_self () != main_thread);
	g_mutex_lock (&delay_lock);
	g_atomic_int_inc (&delayed_calls);
	while (!release_io)
		g_cond_wait (&delay_cond, &delay_lock);
	g_atomic_int_inc (&finished_calls);
	g_mutex_unlock (&delay_lock);
}

static GFileInputStream *
test_read (GFile *file, GCancellable *cancel, GError **error)
{
	if (g_atomic_int_get (&delay_open)) {
		char *name = g_file_get_basename (file);
		if (g_str_has_prefix (name, "slow"))
			hold_backend ();
		g_free (name);
	}
	/* Deliberately model a backend which completes despite cancellation. */
	return g_file_read (file, NULL, error);
}

static GFileInfo *
test_query_info (GFile *file, const char *attributes, GFileQueryInfoFlags flags,
		 GCancellable *cancel, GError **error)
{
	char *name = g_file_get_basename (file);
	if (g_atomic_int_get (&delay_info) && g_str_has_prefix (name, "slow"))
		hold_backend ();
	g_free (name);
	return g_file_query_info (file, attributes, flags, NULL, error);
}

static GFileEnumerator *
test_enumerate (GFile *file, const char *attributes, GFileQueryInfoFlags flags,
		GCancellable *cancel, GError **error)
{
	char *name = g_file_get_basename (file);
	if (g_atomic_int_get (&delay_directory) && g_str_has_prefix (name, "slow"))
		hold_backend ();
	g_free (name);
	return g_file_enumerate_children (file, attributes, flags, NULL, error);
}

#ifdef HAVE_GSTREAMER
static GstStateChangeReturn
test_set_state (GstElement *pipeline, GstState state)
{
	g_assert_true (g_thread_self () != main_thread);
	if (g_atomic_int_get (&delay_state) && state == GST_STATE_PAUSED)
		hold_backend ();
	if (g_atomic_int_get (&fail_state) && state == GST_STATE_PAUSED)
		return GST_STATE_CHANGE_FAILURE;
	return gst_element_set_state (pipeline, state);
}

static gboolean
test_query_position (GstElement *pipeline, GstFormat format, gint64 *position)
{
	g_assert_false (g_atomic_int_get (&delay_state));
	return gst_element_query_position (pipeline, format, position);
}
#endif

#ifdef HAVE_LIBRAW
static int
test_raw_open (libraw_data_t *raw, const char *path)
{
	g_assert_true (g_thread_self () != main_thread);
	return libraw_open_file (raw, path);
}
#endif

#define g_file_read test_read
#ifdef HAVE_LIBRAW
#define libraw_open_file test_raw_open
#endif
#include "../src/nemo-image-viewer.c"
#undef libraw_open_file
#undef g_file_read

#define g_file_query_info test_query_info
#define g_file_enumerate_children test_enumerate
#define gst_element_query_position test_query_position
#define nemo_file_operations_trash_or_delete test_preview_trash
#define gst_element_factory_make preview_media_factory_make
#include "../src/nemo-quick-preview.c"
#undef gst_element_factory_make
#undef nemo_file_operations_trash_or_delete
#undef gst_element_query_position
#undef g_file_enumerate_children
#undef g_file_query_info

#define gst_element_set_state test_set_state
#define g_thread_try_new test_thread_try_new
#define g_thread_pool_push test_pool_push
#include "../src/nemo-preview-utils.c"
#undef g_thread_pool_push
#undef g_thread_try_new
#undef gst_element_set_state
#ifdef HAVE_GSTREAMER
#include "../src/nemo-media-effects.c"
#endif

/* The directory analyzer's desktop navigation callbacks are not exercised. */
#include "../src/nemo-window-slot.h"
GType nemo_window_get_type (void) { return GTK_TYPE_WINDOW; }
NemoWindowSlot *nemo_window_get_active_slot (NemoWindow *window)
{
	g_assert_not_reached ();
}
void nemo_window_slot_open_location_full (NemoWindowSlot *slot, GFile *location,
	NemoWindowOpenFlags flags, GList *selection, NemoWindowGoToCallback callback,
	gpointer data)
{
	g_assert_not_reached ();
}

static gboolean
heartbeat (gpointer data)
{
	heartbeats++;
	return G_SOURCE_CONTINUE;
}

static void
iterate_for (guint milliseconds)
{
	gint64 end = g_get_monotonic_time () + milliseconds * 1000;
	while (g_get_monotonic_time () < end) {
		while (g_main_context_iteration (NULL, FALSE));
		g_usleep (1000);
	}
}

#define WAIT_UNTIL(condition) G_STMT_START { \
	gint64 deadline = g_get_monotonic_time () + 5000000; \
	while (!(condition) && g_get_monotonic_time () < deadline) \
		iterate_for (5); \
	g_assert_true (condition); \
} G_STMT_END

static void
reset_delay (void)
{
	g_mutex_lock (&delay_lock);
	release_io = FALSE;
	delayed_calls = finished_calls = 0;
	g_mutex_unlock (&delay_lock);
}

static void
release_backend (void)
{
	g_mutex_lock (&delay_lock);
	release_io = TRUE;
	g_cond_broadcast (&delay_cond);
	g_mutex_unlock (&delay_lock);
}

static void
assert_responsive (void)
{
	guint before = heartbeats;
	iterate_for (80);
	g_assert_cmpuint (heartbeats, >=, before + 4);
}

static GFile *
write_image (const char *directory, const char *name, guint32 colour)
{
	char *path = g_build_filename (directory, name, NULL);
	GdkPixbuf *pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 4, 4);
	GError *error = NULL;
	GFile *file = g_file_new_for_path (path);
	gdk_pixbuf_fill (pixbuf, colour);
	g_assert_true (gdk_pixbuf_save (pixbuf, path, "png", &error, NULL));
	g_assert_no_error (error);
	g_object_unref (pixbuf);
	g_free (path);
	return file;
}

static void
remove_fixture (GFile *file)
{
	GError *error = NULL;
	g_assert_true (g_file_delete (file, NULL, &error));
	g_assert_no_error (error);
	g_object_unref (file);
}

static void
test_image_switch_and_destroy (void)
{
	char *directory = g_dir_make_tmp ("nemo-image-async-XXXXXX", NULL);
	GFile *slow = write_image (directory, "slow.png", 0xff0000ff);
	GFile *fast = write_image (directory, "fast.png", 0x0000ffff);
	NemoImageViewer *viewer = nemo_image_viewer_new ();
	gpointer weak;
	g_object_ref_sink (viewer);
	reset_delay ();
	g_atomic_int_set (&delay_open, TRUE);
	nemo_image_viewer_load_location (viewer, slow);
	WAIT_UNTIL (g_atomic_int_get (&delayed_calls) == 1);
	assert_responsive ();
	nemo_image_viewer_load_location (viewer, fast);
	WAIT_UNTIL (viewer->original_pixbuf != NULL);
	g_assert_cmpuint (gdk_pixbuf_get_pixels (viewer->original_pixbuf)[2], ==, 255);
	release_backend ();
	WAIT_UNTIL (g_atomic_int_get (&finished_calls) == 1);
	iterate_for (100);
	g_assert_cmpuint (gdk_pixbuf_get_pixels (viewer->original_pixbuf)[2], ==, 255);

	reset_delay ();
	nemo_image_viewer_load_location (viewer, slow);
	WAIT_UNTIL (g_atomic_int_get (&delayed_calls) == 1);
	weak = viewer;
	g_object_add_weak_pointer (G_OBJECT (viewer), &weak);
	gtk_widget_destroy (GTK_WIDGET (viewer));
	g_object_unref (viewer);
	g_assert_null (weak);
	assert_responsive ();
	release_backend ();
	WAIT_UNTIL (g_atomic_int_get (&finished_calls) == 1);
	iterate_for (100);
	g_atomic_int_set (&delay_open, FALSE);
	remove_fixture (slow);
	remove_fixture (fast);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
	g_free (directory);
}

static gboolean
preview_workers_idle (void)
{
	gboolean idle;
	g_mutex_lock (&preview_work_lock);
	idle = preview_active_workers == 0 && g_queue_is_empty (&preview_pending_work);
	g_mutex_unlock (&preview_work_lock);
	return idle;
}

static void
test_rapid_selection_worker_bound (void)
{
	char *directory = g_dir_make_tmp ("nemo-bounded-async-XXXXXX", NULL);
	GFile *slow = write_image (directory, "slow.png", 0xff0000ff);
	GFile *fast = write_image (directory, "fast.png", 0x0000ffff);
	NemoImageViewer *old = nemo_image_viewer_new ();
	NemoImageViewer *latest = nemo_image_viewer_new ();
	gpointer weak = old;

	g_object_ref_sink (old);
	g_object_ref_sink (latest);
	g_object_add_weak_pointer (G_OBJECT (old), &weak);
	WAIT_UNTIL (preview_workers_idle ());
	reset_delay ();
	g_atomic_int_set (&delay_open, TRUE);
	for (guint i = 0; i < 4; i++) {
		nemo_image_viewer_load_location (old, slow);
		WAIT_UNTIL (g_atomic_int_get (&delayed_calls) == (gint) i + 1);
	}
	for (guint i = 0; i < 100; i++)
		nemo_image_viewer_load_location (old, slow);
	g_mutex_lock (&preview_work_lock);
	g_assert_cmpuint (preview_active_workers, ==, 4);
	g_assert_cmpuint (g_queue_get_length (&preview_pending_work), ==, 1);
	g_mutex_unlock (&preview_work_lock);

	gtk_widget_destroy (GTK_WIDGET (old));
	g_object_unref (old);
	g_assert_null (weak);
	nemo_image_viewer_load_location (latest, fast);
	g_mutex_lock (&preview_work_lock);
	g_assert_cmpuint (g_queue_get_length (&preview_pending_work), ==, 1);
	g_mutex_unlock (&preview_work_lock);
	assert_responsive ();
	g_assert_cmpint (g_atomic_int_get (&delayed_calls), ==, 4);
	release_backend ();
	WAIT_UNTIL (latest->original_pixbuf != NULL && preview_workers_idle ());
	g_assert_cmpuint (gdk_pixbuf_get_pixels (latest->original_pixbuf)[2], ==, 255);
	g_assert_cmpint (g_atomic_int_get (&finished_calls), ==, 4);
	g_atomic_int_set (&delay_open, FALSE);
	gtk_widget_destroy (GTK_WIDGET (latest));
	g_object_unref (latest);
	remove_fixture (slow);
	remove_fixture (fast);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
	g_free (directory);
}

static void
test_worker_creation_failure (void)
{
	char *directory = g_dir_make_tmp ("nemo-worker-failure-XXXXXX", NULL);
	GFile *file = write_image (directory, "fast.png", 0x0000ffff);
	NemoImageViewer *viewer = nemo_image_viewer_new ();
	g_object_ref_sink (viewer);
	WAIT_UNTIL (preview_workers_idle ());
	g_atomic_int_set (&fail_preview_thread, 1);
	nemo_image_viewer_load_location (viewer, file);
	WAIT_UNTIL (g_strcmp0 (gtk_label_get_text (GTK_LABEL (viewer->status_label)),
			      "Test thread unavailable") == 0);
	g_assert_true (preview_workers_idle ());
	nemo_image_viewer_load_location (viewer, file);
	WAIT_UNTIL (viewer->original_pixbuf != NULL);
	gtk_widget_destroy (GTK_WIDGET (viewer));
	g_object_unref (viewer);
	remove_fixture (file);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
	g_free (directory);
}

static void
test_quick_navigation_races (void)
{
	char *directory = g_dir_make_tmp ("nemo-quick-async-XXXXXX", NULL);
	char *slow_directory = g_build_filename (directory, "slow-dir", NULL);
	GFile *slow, *fast, *other;
	NemoQuickPreview *preview;
	gpointer weak;

	g_assert_cmpint (g_mkdir (slow_directory, 0700), ==, 0);
	slow = write_image (slow_directory, "slow.png", 0xff0000ff);
	fast = write_image (directory, "fast.png", 0x0000ffff);
	other = write_image (directory, "other.png", 0x00ff00ff);
	preview = g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL);
	g_object_ref_sink (preview);
	reset_delay ();
	g_atomic_int_set (&delay_info, TRUE);
	g_atomic_int_set (&delay_directory, TRUE);
	nemo_quick_preview_show_file (preview, slow, NULL);
	g_assert_true (gtk_widget_get_visible (GTK_WIDGET (preview)));
	WAIT_UNTIL (g_atomic_int_get (&delayed_calls) == 2);
	assert_responsive ();
	nemo_quick_preview_show_file (preview, fast, NULL);
	WAIT_UNTIL (preview->mode == PREVIEW_IMAGE && preview->dir_files != NULL &&
		    preview->image_viewer->original_pixbuf != NULL);
	g_assert_cmpstr (gtk_header_bar_get_title (GTK_HEADER_BAR (preview->header_bar)), ==, "fast.png");
	release_backend ();
	WAIT_UNTIL (g_atomic_int_get (&finished_calls) == 2);
	iterate_for (100);
	g_assert_true (g_file_equal (preview->current_file, fast));
	g_assert_cmpstr (gtk_header_bar_get_title (GTK_HEADER_BAR (preview->header_bar)), ==, "fast.png");
	navigate_to_offset (preview, 1);
	WAIT_UNTIL (g_strcmp0 (gtk_header_bar_get_title (GTK_HEADER_BAR (preview->header_bar)), "other.png") == 0);
	navigate_to_offset (preview, -1);
	WAIT_UNTIL (g_strcmp0 (gtk_header_bar_get_title (GTK_HEADER_BAR (preview->header_bar)), "fast.png") == 0);

	reset_delay ();
	nemo_quick_preview_show_file (preview, slow, NULL);
	WAIT_UNTIL (g_atomic_int_get (&delayed_calls) == 2);
	nemo_quick_preview_dismiss (preview);
	g_assert_false (gtk_widget_get_visible (GTK_WIDGET (preview)));
	weak = preview;
	g_object_add_weak_pointer (G_OBJECT (preview), &weak);
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	g_assert_null (weak);
	assert_responsive ();
	release_backend ();
	WAIT_UNTIL (g_atomic_int_get (&finished_calls) == 2);
	iterate_for (100);
	g_atomic_int_set (&delay_info, FALSE);
	g_atomic_int_set (&delay_directory, FALSE);
	remove_fixture (slow);
	remove_fixture (fast);
	remove_fixture (other);
	g_assert_cmpint (g_rmdir (slow_directory), ==, 0);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
	g_free (slow_directory);
	g_free (directory);
}

static void
test_image_error_and_raw_worker (void)
{
	NemoImageViewer *viewer = nemo_image_viewer_new ();
	char *directory = g_dir_make_tmp ("nemo-raw-async-XXXXXX", NULL);
	char *path = g_build_filename (directory, "broken.dng", NULL);
	GFile *file = g_file_new_for_path (path);
	g_object_ref_sink (viewer);
	g_assert_true (g_file_set_contents (path, "not a raw image", -1, NULL));
	nemo_image_viewer_load_location (viewer, file);
	WAIT_UNTIL (g_strcmp0 (gtk_label_get_text (GTK_LABEL (viewer->status_label)), "Loading...") != 0);
	g_assert_true (gtk_widget_get_visible (viewer->status_label));
	g_assert_null (viewer->original_pixbuf);
	gtk_widget_destroy (GTK_WIDGET (viewer));
	g_object_unref (viewer);
	remove_fixture (file);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
	g_free (path);
	g_free (directory);
}

typedef struct {
	const char *text;
	gboolean found;
} VisibleText;

static void
find_visible_text (GtkWidget *widget, gpointer data)
{
	VisibleText *match = data;
	if (GTK_IS_LABEL (widget) && gtk_widget_get_visible (widget) &&
	    g_str_equal (gtk_label_get_text (GTK_LABEL (widget)), match->text))
		match->found = TRUE;
	else if (!match->found && GTK_IS_CONTAINER (widget))
		gtk_container_forall (GTK_CONTAINER (widget), find_visible_text, data);
}

static gboolean
details_have_text (NemoQuickPreview *preview, const char *text)
{
	VisibleText match = { text, FALSE };
	find_visible_text (GTK_WIDGET (preview->details), &match);
	return match.found;
}

static void
test_quick_image_information (void)
{
	char *directory = g_dir_make_tmp ("nemo-quick-info-XXXXXX", NULL);
	GFile *file = write_image (directory, "image & <one>.png", 0x00ff00ff);
	GFile *other = write_image (directory, "other.png", 0x0000ffff);
	NemoQuickPreview *preview = g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL);
	g_object_ref_sink (preview);
	nemo_quick_preview_show_file (preview, file, NULL);
	WAIT_UNTIL (preview->mode == PREVIEW_IMAGE &&
		    preview->image_viewer->original_pixbuf != NULL);
	g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (preview->filename_label)),
			==, "image & <one>.png");
	g_assert_true (gtk_widget_get_visible (preview->image_viewer->ctrl_box));
	g_assert_false (gtk_widget_get_visible (preview->details_scroll));

	GdkEventKey key = { .type = GDK_KEY_PRESS, .keyval = GDK_KEY_i };
	g_assert_true (on_key_press (GTK_WIDGET (preview), &key, NULL));
	g_assert_true (gtk_widget_get_visible (preview->details_scroll));
	g_assert_true (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (preview->info_button)));
	WAIT_UNTIL (details_have_text (preview, "4 × 4"));
	g_assert_true (details_have_text (preview, "1:1 (1.000:1)"));
	assert_responsive ();
	double fit = MIN ((gtk_widget_get_allocated_width (preview->image_viewer->scroll) - 20.0) / 4,
			  (gtk_widget_get_allocated_height (preview->image_viewer->scroll) - 20.0) / 4);
	g_assert_cmpfloat_with_epsilon (nemo_image_viewer_get_zoom (preview->image_viewer), fit, 0.001);
	gint footer_x, footer_y, image_x, image_y;
	g_assert_true (gtk_widget_translate_coordinates (preview->filename_label,
		GTK_WIDGET (preview), 0, 0, &footer_x, &footer_y));
	g_assert_true (gtk_widget_translate_coordinates (GTK_WIDGET (preview->image_viewer),
		GTK_WIDGET (preview), 0, 0, &image_x, &image_y));
	g_assert_cmpint (footer_y, >=,
		image_y + gtk_widget_get_allocated_height (GTK_WIDGET (preview->image_viewer)));

	nemo_quick_preview_show_file (preview, other, NULL);
	WAIT_UNTIL (preview->mode == PREVIEW_IMAGE &&
		    preview->image_viewer->original_pixbuf != NULL);
	g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (preview->filename_label)), ==, "other.png");
	g_assert_true (gtk_widget_get_visible (preview->details_scroll));
	key.keyval = GDK_KEY_I;
	g_assert_true (on_key_press (GTK_WIDGET (preview), &key, NULL));
	g_assert_false (gtk_widget_get_visible (preview->details_scroll));
	key.state = GDK_CONTROL_MASK;
	g_assert_false (on_key_press (GTK_WIDGET (preview), &key, NULL));
	g_assert_false (gtk_widget_get_visible (preview->details_scroll));

	nemo_quick_preview_dismiss (preview);
	g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (preview->filename_label)), ==, "");
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	iterate_for (100);
	remove_fixture (file);
	remove_fixture (other);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
	g_free (directory);
}

static void
test_quick_page_keys (void)
{
	char *directory = g_dir_make_tmp ("nemo-page-keys-XXXXXX", NULL);
	char *path = g_build_filename (directory, "first.txt", NULL);
	char *other_path = g_build_filename (directory, "second.txt", NULL);
	GString *text = g_string_new (NULL);
	for (guint i = 0; i < 1000; i++)
		g_string_append_printf (text, "Line %u: page navigation fixture\n", i);
	g_assert_true (g_file_set_contents (path, text->str, text->len, NULL));
	g_assert_true (g_file_set_contents (other_path, text->str, text->len, NULL));
	g_string_free (text, TRUE);
	GFile *file = g_file_new_for_path (path);
	GFile *other = g_file_new_for_path (other_path);
	NemoQuickPreview *preview = g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL);
	g_object_ref_sink (preview);
	nemo_quick_preview_show_file (preview, file, NULL);
	WAIT_UNTIL (preview->mode == PREVIEW_TEXT && preview->dir_files != NULL);
	GList *children = gtk_container_get_children (GTK_CONTAINER (preview->paged_viewer));
	GtkAdjustment *adjustment = NULL;
	for (GList *l = children; l != NULL; l = l->next)
		if (GTK_IS_SCROLLBAR (l->data))
			adjustment = gtk_range_get_adjustment (GTK_RANGE (l->data));
	g_list_free (children);
	g_assert_nonnull (adjustment);
	WAIT_UNTIL (gtk_adjustment_get_upper (adjustment) > 100);
	gtk_widget_grab_focus (preview->next_button);
	GdkEventKey event = { .type = GDK_KEY_PRESS, .keyval = GDK_KEY_Page_Down };
	g_assert_true (on_key_press (GTK_WIDGET (preview), &event, NULL));
	WAIT_UNTIL (gtk_adjustment_get_value (adjustment) > 0);
	g_assert_true (g_file_equal (preview->current_file, file));
	event.keyval = GDK_KEY_KP_Page_Up;
	g_assert_true (on_key_press (GTK_WIDGET (preview), &event, NULL));
	WAIT_UNTIL (gtk_adjustment_get_value (adjustment) == 0);
	event.keyval = GDK_KEY_Right;
	g_assert_false (on_key_press (GTK_WIDGET (preview), &event, NULL));
	g_assert_true (g_file_equal (preview->current_file, file));
	event.state = GDK_CONTROL_MASK;
	g_assert_true (on_key_press (GTK_WIDGET (preview), &event, NULL));
	WAIT_UNTIL (g_file_equal (preview->current_file, other));
	g_settings_set_string (nemo_keybinding_settings, "quick-preview-previous-file", "<Control><Alt>p");
	g_autofree char *label = gtk_accelerator_get_label (GDK_KEY_p, GDK_CONTROL_MASK | GDK_MOD1_MASK);
	g_autofree char *tooltip = gtk_widget_get_tooltip_text (preview->prev_button);
	g_assert_nonnull (strstr (tooltip, label));
	event.keyval = GDK_KEY_Left;
	g_assert_false (on_key_press (GTK_WIDGET (preview), &event, NULL));
	event.keyval = GDK_KEY_p;
	event.state = GDK_CONTROL_MASK | GDK_MOD1_MASK;
	g_assert_true (on_key_press (GTK_WIDGET (preview), &event, NULL));
	WAIT_UNTIL (g_file_equal (preview->current_file, file));
	gtk_search_bar_set_search_mode (GTK_SEARCH_BAR (preview->search_bar), TRUE);
	gtk_widget_grab_focus (preview->search_entry);
	event.keyval = GDK_KEY_Right;
	event.state = GDK_CONTROL_MASK;
	g_assert_false (on_key_press (GTK_WIDGET (preview), &event, NULL));
	event.keyval = GDK_KEY_space;
	event.state = 0;
	g_assert_false (on_key_press (GTK_WIDGET (preview), &event, NULL));
	g_assert_true (g_file_equal (preview->current_file, file));
	gtk_widget_grab_focus (preview->next_button);
	g_settings_set_string (nemo_keybinding_settings, "quick-preview-next-file", "");
	event.keyval = GDK_KEY_Right;
	event.state = GDK_CONTROL_MASK;
	g_assert_false (on_key_press (GTK_WIDGET (preview), &event, NULL));
	g_settings_reset (nemo_keybinding_settings, "quick-preview-next-file");
	g_settings_reset (nemo_keybinding_settings, "quick-preview-previous-file");
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	iterate_for (100);
	remove_fixture (file);
	remove_fixture (other);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
	g_free (path);
	g_free (other_path);
	g_free (directory);
}

static void
test_quick_text_search_and_modes (void)
{
	char *directory = g_dir_make_tmp ("nemo-text-async-XXXXXX", NULL);
	char *path = g_build_filename (directory, "example.txt", NULL);
	GFile *file = g_file_new_for_path (path);
	GFile *folder = g_file_new_for_path (directory);
	NemoQuickPreview *preview = g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL);

	g_object_ref_sink (preview);
	g_assert_true (g_file_set_contents (path, "first line\nneedle here\nlast line\n", -1, NULL));
	nemo_quick_preview_show_file (preview, file, NULL);
	WAIT_UNTIL (preview->mode == PREVIEW_TEXT);
	gtk_search_bar_set_search_mode (GTK_SEARCH_BAR (preview->search_bar), TRUE);
	gtk_entry_set_text (GTK_ENTRY (preview->search_entry), "needle");
	GdkEventKey info_key = { .type = GDK_KEY_PRESS, .keyval = GDK_KEY_i };
	gtk_widget_grab_focus (preview->search_entry);
	g_assert_false (on_key_press (GTK_WIDGET (preview), &info_key, NULL));
	g_assert_false (gtk_widget_get_visible (preview->details_scroll));
	on_search_changed (GTK_SEARCH_ENTRY (preview->search_entry), preview);
	WAIT_UNTIL (!nemo_paged_viewer_search_is_pending (preview->paged_viewer) &&
		    nemo_paged_viewer_search_has_match (preview->paged_viewer));
	g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (preview->search_match_label)), ==, "");
	gtk_entry_set_text (GTK_ENTRY (preview->search_entry), "absent");
	on_search_changed (GTK_SEARCH_ENTRY (preview->search_entry), preview);
	WAIT_UNTIL (!nemo_paged_viewer_search_is_pending (preview->paged_viewer));
	g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (preview->search_match_label)), ==, "No matches");
	preview_show_paged (preview, file, NEMO_VIEWER_MODE_HEX);
	g_assert_cmpint (preview->mode, ==, PREVIEW_HEX);
	g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (preview->stack)), ==, "paged");

	nemo_quick_preview_show_file (preview, folder, NULL);
	WAIT_UNTIL (preview->mode == PREVIEW_DIR);
	WAIT_UNTIL (nemo_dir_analyzer_get_entries (preview->dir_analyzer) != NULL);
	nemo_quick_preview_dismiss (preview);
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	iterate_for (100);
	remove_fixture (file);
	remove_fixture (folder);
	g_free (path);
	g_free (directory);
}

#ifdef HAVE_DOCUMENT_PREVIEW
#include "document-preview-fixture.h"

static void
test_quick_rich_document (void)
{
	gboolean sandbox = document_sandbox_available ();
	char *directory = g_dir_make_tmp ("nemo-rich-preview-XXXXXX", NULL);
	char *path = g_build_filename (directory, "book.md", NULL);
	char *other_path = g_build_filename (directory, "next.txt", NULL);
	GString *markdown = g_string_new ("# Native document preview\n");
	g_autofree char *manager = g_strdup_printf ("/run/user/%u/systemd/private", (unsigned) getuid ());
	if (g_file_test (manager, G_FILE_TEST_EXISTS) &&
	    g_file_test (NEMO_MERMAID_BROWSER_PATH, G_FILE_TEST_IS_EXECUTABLE))
		g_string_append (markdown, "\n```mermaid\nflowchart LR\nA[Grid] --> B[Loads]\n```\n");
	for (guint i = 0; i < 48; i++)
		g_string_append_printf (markdown, "\n\n## Section %u\n\n"
			"Readable native document content with **bold words**, tables and paging.\n\n"
			"| Name | Value |\n| --- | --- |\n| Entry | %u |\n", i, i);
	g_string_append (markdown, "\n\nunique document needle\n");
	g_assert_true (g_file_set_contents (path, markdown->str, markdown->len, NULL));
	g_string_free (markdown, TRUE);
	g_assert_true (g_file_set_contents (other_path, "Another file", -1, NULL));
	GFile *file = g_file_new_for_path (path);
	GFile *other = g_file_new_for_path (other_path);
	NemoQuickPreview *preview = g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL);
	g_object_ref_sink (preview);
	DocumentResult result = { 0 };
	g_signal_connect (preview->document_viewer, "load-finished", G_CALLBACK (document_finished_cb), &result);
	nemo_quick_preview_show_file (preview, file, NULL);
	WAIT_UNTIL (preview->mode == PREVIEW_DOCUMENT);
	g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (preview->stack)), ==, "document");
	WAIT_UNTIL (result.finished);
	if (!sandbox) {
		g_assert_nonnull (result.error);
		g_assert_cmpuint (nemo_document_viewer_get_page_count (preview->document_viewer), ==, 0);
	} else {
		g_assert_no_error (result.error);
		g_assert_true (preview->document_ready);
		g_assert_cmpuint (nemo_document_viewer_get_page_count (preview->document_viewer), >, 1);
		GList *children = gtk_container_get_children (GTK_CONTAINER (preview->document_viewer));
		GtkWidget *scroll = NULL;
		for (GList *item = children; item; item = item->next)
			if (GTK_IS_SCROLLED_WINDOW (item->data))
				scroll = item->data;
		g_list_free (children);
		g_assert_nonnull (scroll);
		GtkWidget *drawing = gtk_bin_get_child (GTK_BIN (gtk_bin_get_child (GTK_BIN (scroll))));
		int width, enlarged;
		gtk_widget_get_size_request (drawing, &width, NULL);
		GdkEventScroll wheel = { .type = GDK_SCROLL, .state = GDK_CONTROL_MASK,
		                        .direction = GDK_SCROLL_UP };
		gboolean handled = FALSE;
		g_signal_emit_by_name (drawing, "scroll-event", &wheel, &handled);
		g_assert_true (handled);
		gtk_widget_get_size_request (drawing, &enlarged, NULL);
		g_assert_cmpint (enlarged, >, width);
		wheel.direction = GDK_SCROLL_DOWN;
		g_signal_emit_by_name (scroll, "scroll-event", &wheel, &handled);
		g_assert_true (handled);
		gtk_widget_get_size_request (drawing, &enlarged, NULL);
		g_assert_cmpint (ABS (enlarged - width), <=, 1);
		gtk_widget_grab_focus (preview->next_button);
		GdkEventKey event = { .type = GDK_KEY_PRESS, .keyval = GDK_KEY_Page_Down };
		for (guint i = 0; i < 12 && nemo_document_viewer_get_page (preview->document_viewer) == 0; i++) {
			g_assert_true (on_key_press (GTK_WIDGET (preview), &event, NULL));
			iterate_for (250);
		}
		WAIT_UNTIL (nemo_document_viewer_get_page (preview->document_viewer) > 0);
		g_assert_true (g_file_equal (preview->current_file, file));
		gtk_search_bar_set_search_mode (GTK_SEARCH_BAR (preview->search_bar), TRUE);
		gtk_entry_set_text (GTK_ENTRY (preview->search_entry), "unique document needle");
		on_search_changed (GTK_SEARCH_ENTRY (preview->search_entry), preview);
		WAIT_UNTIL (!nemo_document_viewer_search_is_pending (preview->document_viewer) &&
		            nemo_document_viewer_search_has_match (preview->document_viewer));
		iterate_for (500);
		g_assert_false (nemo_document_viewer_search_is_pending (preview->document_viewer));
	}
	WAIT_UNTIL (preview->dir_files != NULL);
	gtk_widget_grab_focus (preview->next_button);
	GdkEventKey next = { .type = GDK_KEY_PRESS, .keyval = GDK_KEY_Right, .state = GDK_CONTROL_MASK };
	g_assert_true (on_key_press (GTK_WIDGET (preview), &next, NULL));
	WAIT_UNTIL (g_file_equal (preview->current_file, other) && preview->mode == PREVIEW_TEXT);
	g_assert_cmpuint (nemo_document_viewer_get_page_count (preview->document_viewer), ==, 0);
	g_signal_handlers_disconnect_by_data (preview->document_viewer, &result);
	g_clear_error (&result.error);
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	iterate_for (100);
	remove_fixture (file);
	remove_fixture (other);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
	g_free (path);
	g_free (other_path);
	g_free (directory);
}
#endif

#ifdef HAVE_GSTREAMER
static void
test_bounded_media_stop (void)
{
	GstElement *pipelines[5];
	reset_delay ();
	g_atomic_int_set (&delay_state, TRUE);
	for (guint i = 0; i < 5; i++) {
		pipelines[i] = gst_pipeline_new (NULL);
		if (i < 4)
			g_assert_true (nemo_preview_media_set_state_async (pipelines[i], GST_STATE_PAUSED));
		else
			g_assert_false (nemo_preview_media_set_state_async (pipelines[i], GST_STATE_PAUSED));
	}
	WAIT_UNTIL (g_atomic_int_get (&delayed_calls) == 2);
	assert_responsive ();
	for (guint i = 0; i < 5; i++) {
		g_assert_true (nemo_preview_media_set_state_async (pipelines[i], GST_STATE_NULL));
		gst_object_unref (pipelines[i]);
	}
	assert_responsive ();
	g_assert_cmpint (g_atomic_int_get (&delayed_calls), ==, 2);
	release_backend ();
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	g_assert_cmpint (g_atomic_int_get (&delayed_calls), ==, 2);
	g_atomic_int_set (&delay_state, FALSE);
}

static guint frames_seen;

static void
test_quick_close_while_media_loading (void)
{
	char *directory = g_dir_make_tmp ("nemo-media-async-XXXXXX", NULL);
	char *path = g_build_filename (directory, "missing-video.avi", NULL);
	GFile *file = g_file_new_for_path (path);
	NemoQuickPreview *preview = g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL);
	gpointer weak = preview;

	g_object_ref_sink (preview);
	g_object_add_weak_pointer (G_OBJECT (preview), &weak);
	reset_delay ();
	g_atomic_int_set (&delay_state, TRUE);
	preview_show_media (preview, file, FALSE);
	WAIT_UNTIL (g_atomic_int_get (&delayed_calls) == 1);
	GdkEventKey key = { .type = GDK_KEY_PRESS, .keyval = GDK_KEY_Right };
	g_assert_true (on_key_press (GTK_WIDGET (preview), &key, NULL));
	key.keyval = GDK_KEY_period;
	g_assert_true (on_key_press (GTK_WIDGET (preview), &key, NULL));
	seek_position_update_cb (preview);
	seek_release_cb (preview->seek_scale, NULL, preview);
	preview_show_media (preview, file, FALSE);
	WAIT_UNTIL (g_atomic_int_get (&delayed_calls) == 2);
	for (guint i = 0; i < 20; i++)
		preview_show_media (preview, file, FALSE);
	g_assert_cmpint (g_atomic_int_get (&media_pipeline_count), <=, 4);
	nemo_quick_preview_dismiss (preview);
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	g_assert_null (weak);
	assert_responsive ();
	release_backend ();
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	g_atomic_int_set (&delay_state, FALSE);
	g_object_unref (file);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
	g_free (path);
	g_free (directory);
}

static void
test_media_start_error (void)
{
	NemoQuickPreview *preview = g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL);
	GFile *file = g_file_new_for_uri ("test-preview:///video.avi");
	g_object_ref_sink (preview);
	g_atomic_int_set (&fail_state, TRUE);
	preview_show_media (preview, file, FALSE);
	WAIT_UNTIL (g_strcmp0 (gtk_stack_get_visible_child_name (GTK_STACK (preview->stack)), "status") == 0);
	g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (preview->status_label)),
			==, "Unable to start media preview.");
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	g_atomic_int_set (&fail_state, FALSE);
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	g_object_unref (file);
}

static void
test_media_push_failure (void)
{
	GstElement *pipeline = gst_pipeline_new (NULL);
	g_atomic_int_set (&fail_media_push, 1);
	g_assert_false (nemo_preview_media_set_state_async (pipeline, GST_STATE_PAUSED));
	g_assert_true (nemo_preview_media_set_state_async (pipeline, GST_STATE_NULL));
	gst_object_unref (pipeline);
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	iterate_for (50);
	g_assert_cmpint (g_atomic_int_get (&media_pipeline_count), ==, 0);
}

static void
consume_test_frame (GObject *widget, GstSample *sample)
{
	g_assert_true (g_thread_self () == main_thread);
	frames_seen++;
	process_video_sample (NEMO_QUICK_PREVIEW (widget), sample);
}

static void
test_media_frame_lifetime (void)
{
	NemoQuickPreview *preview = g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL);
	GError *error = NULL;
	GstElement *pipeline = gst_parse_launch (
		"videotestsrc num-buffers=10 ! video/x-raw,format=BGRx,width=32,height=32 ! appsink name=output",
		&error);
	GstElement *sink;
	NemoPreviewMediaFrames *frames;
	g_object_ref_sink (preview);
	g_assert_no_error (error);
	g_assert_nonnull (pipeline);
	sink = gst_bin_get_by_name (GST_BIN (pipeline), "output");
	frames = nemo_preview_media_connect_sink (sink, G_OBJECT (preview), consume_test_frame);
	gst_object_unref (sink);
	frames_seen = 0;
	g_assert_true (nemo_preview_media_set_state_async (pipeline, GST_STATE_PAUSED));
	WAIT_UNTIL (frames_seen > 0);
	g_assert_nonnull (preview->frame_surface);
	nemo_preview_media_frames_stop (frames);
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	g_assert_true (nemo_preview_media_set_state_async (pipeline, GST_STATE_NULL));
	gst_object_unref (pipeline);
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	iterate_for (100);
}

static void
test_media_long_webm (void)
{
	g_autofree char *path = preview_media_fixture (3840, 2160);
	GFile *file = g_file_new_for_path (path);

	for (int cycle = 0; cycle < 8; cycle++) {
		NemoQuickPreview *preview = g_object_ref_sink (
			g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));
		nemo_quick_preview_show_file (preview, file, NULL);
		WAIT_UNTIL (preview->media_ready && preview->frame_surface != NULL);
		g_assert_nonnull (preview->pipeline);
		g_assert_cmpuint (preview->media_load_timeout_id, ==, 0);
		g_assert_cmpint (preview->video_width, ==, 1920);
		g_assert_cmpint (preview->video_height, ==, 1080);
		if (cycle == 0) {
			GdkEventKey key = { .type = GDK_KEY_PRESS, .keyval = GDK_KEY_i };
			g_assert_true (on_key_press (GTK_WIDGET (preview), &key, NULL));
			WAIT_UNTIL (details_have_text (preview, "3840 × 2160"));
			g_assert_true (details_have_text (preview, "16:9 (1.778:1)"));
		}
		guint32 pixel;
		memcpy (&pixel, cairo_image_surface_get_data (preview->frame_surface), sizeof pixel);
		g_assert_cmphex (pixel & 0x00ff0000, >, 0x00800000);
		gint64 duration = -1;
		g_assert_true (gst_element_query_duration (preview->pipeline, GST_FORMAT_TIME, &duration));
		g_assert_cmpint (duration, >=, 5400 * GST_SECOND);
		preview->media_ready = FALSE;
		g_assert_true (gst_element_seek_simple (preview->pipeline, GST_FORMAT_TIME,
			GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT, 3600 * GST_SECOND));
		WAIT_UNTIL (preview->media_ready);
		gint64 position = -1;
		g_assert_true (gst_element_query_position (preview->pipeline, GST_FORMAT_TIME, &position));
		g_assert_cmpint (position, >=, 3600 * GST_SECOND);
		play_pause_clicked_cb (GTK_BUTTON (preview->play_btn), preview);
		iterate_for (30);
		play_pause_clicked_cb (GTK_BUTTON (preview->play_btn), preview);
		gpointer weak_pipeline = preview->pipeline;
		GstElement *sink;
		g_object_add_weak_pointer (G_OBJECT (preview->pipeline), &weak_pipeline);
		g_object_get (preview->pipeline, "video-sink", &sink, NULL);
		gpointer weak_sink = sink;
		g_object_add_weak_pointer (G_OBJECT (sink), &weak_sink);
		gst_object_unref (sink);
		gtk_widget_destroy (GTK_WIDGET (preview));
		g_object_unref (preview);
		WAIT_UNTIL (weak_pipeline == NULL && weak_sink == NULL);
		g_assert_cmpint (g_atomic_int_get (&media_pipeline_count), ==, 0);
	}
	g_object_unref (file);
	g_assert_cmpint (g_unlink (path), ==, 0);
}

static void
test_media_missing_video (void)
{
	g_autofree char *path = preview_media_fixture (128, 72);
	GFile *file = g_file_new_for_path (path);
	GPtrArray *ranks = preview_disable_video_decoders ();
	NemoQuickPreview *preview = g_object_ref_sink (
		g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));
	preview_show_media (preview, file, FALSE);
	WAIT_UNTIL (preview->pipeline == NULL);
	g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (preview->stack)), ==, "status");
	g_assert_nonnull (strstr (gtk_label_get_text (GTK_LABEL (preview->status_label)), "VP8"));
	g_assert_cmpuint (preview->media_load_timeout_id, ==, 0);
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	g_ptr_array_unref (ranks);
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	g_object_unref (file);
	g_assert_cmpint (g_unlink (path), ==, 0);
}

static void
test_media_loading_timeout (void)
{
	NemoQuickPreview *preview = g_object_ref_sink (
		g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));
	GFile *file = g_file_new_for_uri ("test-preview:///video.webm");
	reset_delay ();
	g_atomic_int_set (&delay_state, TRUE);
	preview_show_media (preview, file, FALSE);
	WAIT_UNTIL (g_atomic_int_get (&delayed_calls) == 1);
	g_assert_cmpuint (preview->media_load_timeout_id, >, 0);
	g_source_remove (preview->media_load_timeout_id);
	g_assert_false (media_load_timed_out (preview));
	g_assert_null (preview->pipeline);
	g_assert_cmpuint (preview->media_load_timeout_id, ==, 0);
	g_assert_nonnull (strstr (gtk_label_get_text (GTK_LABEL (preview->status_label)), "timed out"));
	assert_responsive ();
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	release_backend ();
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	g_atomic_int_set (&delay_state, FALSE);
	g_object_unref (file);
}

static void
test_media_audio_only (void)
{
	g_autofree char *path = preview_media_fixture (0, 0);
	GFile *file = g_file_new_for_path (path);
	NemoQuickPreview *preview = g_object_ref_sink (
		g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));
	preview_show_media (preview, file, TRUE);
	WAIT_UNTIL (preview->media_ready);
	g_assert_nonnull (preview->pipeline);
	g_assert_null (preview->frame_surface);
	g_assert_cmpuint (preview->media_load_timeout_id, ==, 0);
	media_stop (preview);
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	preview_show_media (preview, file, FALSE);
	WAIT_UNTIL (preview->pipeline == NULL);
	g_assert_nonnull (strstr (gtk_label_get_text (GTK_LABEL (preview->status_label)), "video stream"));
	g_assert_cmpuint (preview->media_load_timeout_id, ==, 0);
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	g_object_unref (file);
	g_assert_cmpint (g_unlink (path), ==, 0);
}

static gint64
media_position (NemoQuickPreview *preview)
{
	gint64 position = -1;
	g_assert_true (gst_element_query_position (preview->pipeline, GST_FORMAT_TIME, &position));
	return position;
}

static void
media_seek_to (NemoQuickPreview *preview, gint64 position)
{
	preview->media_ready = FALSE;
	g_assert_true (gst_element_seek_simple (preview->pipeline, GST_FORMAT_TIME,
		GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE, position));
	WAIT_UNTIL (preview->media_ready);
	g_assert_cmpint (media_position (preview), ==, position);
}

static void
test_media_resume (gconstpointer data)
{
	gboolean audio = GPOINTER_TO_INT (data);
	if (g_test_subprocess ()) {
		GFile *file = g_file_new_for_uri (g_getenv ("NEMO_TEST_SAVED_MEDIA_URI"));
		NemoQuickPreview *preview = g_object_ref_sink (g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));
		nemo_quick_preview_show_file (preview, file, NULL);
		WAIT_UNTIL (preview->media_ready);
		g_assert_cmpint (media_position (preview), ==, 5 * GST_SECOND);
		g_assert_false (preview->video_playing);
		gtk_widget_destroy (GTK_WIDGET (preview));
		g_object_unref (preview);
		WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
		g_object_unref (file);
		return;
	}
	g_autofree char *generated = audio ? preview_media_encode_fixture (
		"audiotestsrc num-buffers=480 samplesperbuffer=1000 ! "
		"audio/x-raw,rate=48000 ! audioconvert ! opusenc ! oggmux ! filesink name=output", "ogg")
		: preview_media_encode_fixture (
		"videotestsrc num-buffers=300 ! video/x-raw,width=128,height=72,framerate=30/1 ! "
		"vp8enc deadline=1 keyframe-max-dist=1 ! webmmux ! filesink name=output", "webm");
	g_autofree char *directory = g_dir_make_tmp ("nemo-media-resume-XXXXXX", NULL);
	g_autofree char *path = g_build_filename (directory, audio ? "first.ogg" : "first.webm", NULL);
	g_assert_cmpint (g_rename (generated, path), ==, 0);
	GFile *file = g_file_new_for_path (path);
	GFile *other = write_image (directory, "second.png", 0x00ff00ff);
	NemoQuickPreview *preview = g_object_ref_sink (g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));
	g_settings_set_boolean (nemo_preferences, NEMO_PREFERENCES_REMEMBER_DOCUMENT_POSITION, TRUE);
	nemo_quick_preview_show_file (preview, file, NULL);
	WAIT_UNTIL (preview->media_ready && preview->dir_files != NULL);
	g_assert_cmpint (preview->media_is_audio, ==, audio);
	media_seek_to (preview, 3 * GST_SECOND);
	seek_position_update_cb (preview);
	g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (preview->time_label)), ==,
		audio ? "00:00:03" : "00:00:03:00  Frame 90");

	/* Navigation changes current_file before teardown; save the outgoing file. */
	navigate_to_offset (preview, 1);
	WAIT_UNTIL (preview->mode == PREVIEW_IMAGE);
	gint64 saved;
	g_assert_true (nemo_media_position_lookup (file, &saved));
	g_assert_cmpint (saved, ==, 3 * GST_SECOND);
	g_assert_false (nemo_media_position_lookup (other, &saved));
	navigate_to_offset (preview, -1);
	WAIT_UNTIL (preview->media_ready);
	g_assert_cmpint (media_position (preview), ==, 3 * GST_SECOND);
	g_assert_false (preview->video_playing);
	GstState state;
	gst_element_get_state (preview->pipeline, &state, NULL, 0);
	g_assert_cmpint (state, ==, GST_STATE_PAUSED);
	media_seek_to (preview, 5 * GST_SECOND);
	nemo_quick_preview_dismiss (preview);

	g_autofree char *user_dir = nemo_get_user_directory ();
	g_autofree char *positions_path = g_build_filename (user_dir, "document-positions", NULL);
	g_autoptr (GKeyFile) positions = g_key_file_new ();
	g_assert_true (g_key_file_load_from_file (positions, positions_path, G_KEY_FILE_NONE, NULL));
	g_autofree char *uri = g_file_get_uri (file);
	g_autofree char *escaped = g_uri_escape_string (uri, "/:@+$,-_.!~*'()", FALSE);
	g_autofree char *group = g_strconcat ("media:", escaped, NULL);
	g_assert_cmpint (g_key_file_get_int64 (positions, group, "nanoseconds", NULL), ==, 5 * GST_SECOND);
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);

	g_autoptr (GSubprocessLauncher) launcher = g_subprocess_launcher_new (
		G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
	g_subprocess_launcher_setenv (launcher, "NEMO_TEST_SAVED_MEDIA_URI", uri, TRUE);
	g_autoptr (GError) error = NULL;
	g_autoptr (GSubprocess) reader = g_subprocess_launcher_spawn (
		launcher, &error, test_program, "-p", g_test_get_path (), "--GTestSubprocess", NULL);
	g_assert_no_error (error);
	g_assert_nonnull (reader);
	g_autofree char *reader_output = NULL;
	g_autofree char *reader_error = NULL;
	g_assert_true (g_subprocess_communicate_utf8 (reader, NULL, NULL,
		&reader_output, &reader_error, &error));
	g_assert_no_error (error);
	if (!g_subprocess_get_successful (reader))
		g_error ("Fresh Nemo preview process failed: %s\n%s", reader_output, reader_error);

	preview = g_object_ref_sink (g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));
	nemo_quick_preview_show_file (preview, file, NULL);
	WAIT_UNTIL (preview->media_ready);
	g_assert_cmpint (media_position (preview), ==, 5 * GST_SECOND);
	nemo_quick_preview_dismiss (preview);
	g_settings_set_boolean (nemo_preferences, NEMO_PREFERENCES_REMEMBER_DOCUMENT_POSITION, FALSE);
	nemo_quick_preview_show_file (preview, file, NULL);
	WAIT_UNTIL (preview->media_ready);
	g_assert_cmpint (media_position (preview), ==, 0);
	nemo_quick_preview_dismiss (preview);
	g_settings_set_boolean (nemo_preferences, NEMO_PREFERENCES_REMEMBER_DOCUMENT_POSITION, TRUE);
	g_assert_true (nemo_media_position_lookup (file, &saved));
	g_assert_cmpint (saved, ==, 5 * GST_SECOND);
	g_autoptr (GFileInfo) info = g_file_query_info (file, G_FILE_ATTRIBUTE_TIME_MODIFIED,
		G_FILE_QUERY_INFO_NONE, NULL, NULL);
	g_assert_nonnull (info);
	g_assert_true (g_file_set_attribute_uint64 (file, G_FILE_ATTRIBUTE_TIME_MODIFIED,
		g_file_info_get_attribute_uint64 (info, G_FILE_ATTRIBUTE_TIME_MODIFIED) + 10,
		G_FILE_QUERY_INFO_NONE, NULL, NULL));
	nemo_quick_preview_show_file (preview, file, NULL);
	WAIT_UNTIL (preview->media_ready);
	g_assert_cmpint (media_position (preview), ==, 0);
	g_assert_false (nemo_media_position_lookup (file, &saved));
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	remove_fixture (file);
	remove_fixture (other);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
}

static void
test_media_fractional_frame_number (void)
{
	g_autofree char *path = preview_media_encode_fixture (
		"videotestsrc num-buffers=90 ! video/x-raw,width=128,height=72,framerate=30000/1001 ! "
		"vp8enc deadline=1 keyframe-max-dist=1 ! webmmux ! filesink name=output", "webm");
	GFile *file = g_file_new_for_path (path);
	NemoQuickPreview *preview = g_object_ref_sink (g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));
	nemo_quick_preview_show_file (preview, file, NULL);
	WAIT_UNTIL (preview->media_ready && preview->frame_surface != NULL);
	media_seek_to (preview, 1001 * GST_MSECOND);
	seek_position_update_cb (preview);
	g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (preview->time_label)), ==,
		"00:00:01:00  Frame 30");
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	remove_fixture (file);
}

static void
test_media_fullscreen_controls (void)
{
	g_autofree char *path = preview_media_fixture (128, 72);
	GFile *file = g_file_new_for_path (path);
	NemoQuickPreview *preview = g_object_ref_sink (g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));
	nemo_quick_preview_show_file (preview, file, NULL);
	WAIT_UNTIL (preview->media_ready && gtk_widget_get_mapped (preview->media_overlay));
	g_assert_true (gtk_revealer_get_reveal_child (GTK_REVEALER (preview->transport_revealer)));
	g_assert_true (gtk_widget_get_parent (preview->transport_revealer) == preview->media_box);
	/* Xvfb has no window manager: deliver the actual GTK window-state signal. */
	GdkEventWindowState state = { .type = GDK_WINDOW_STATE,
		.changed_mask = GDK_WINDOW_STATE_FULLSCREEN, .new_window_state = GDK_WINDOW_STATE_FULLSCREEN };
	gboolean handled;
	g_signal_emit_by_name (preview, "window-state-event", &state, &handled);
	iterate_for (30);
	g_assert_false (gtk_revealer_get_reveal_child (GTK_REVEALER (preview->transport_revealer)));
	g_assert_true (gtk_widget_get_parent (preview->transport_revealer) == preview->media_overlay);
	g_assert_false (gtk_widget_get_visible (preview->filename_label));
	gint x, y, origin_x, origin_y;
	g_assert_true (gtk_widget_translate_coordinates (preview->media_overlay,
		GTK_WIDGET (preview), 0, 0, &x, &y));
	gdk_window_get_origin (gtk_widget_get_window (GTK_WIDGET (preview)), &origin_x, &origin_y);
	GdkEventMotion motion = { .type = GDK_MOTION_NOTIFY,
		.x_root = origin_x + x + gtk_widget_get_allocated_width (preview->media_overlay) / 2,
		.y_root = origin_y + y + gtk_widget_get_allocated_height (preview->media_overlay) - 2 };
	g_signal_emit_by_name (preview->video_area, "motion-notify-event", &motion, &handled);
	g_assert_true (gtk_revealer_get_reveal_child (GTK_REVEALER (preview->transport_revealer)));
	iterate_for (30);
	motion.y_root -= 32;
	g_signal_emit_by_name (preview, "motion-notify-event", &motion, &handled);
	g_assert_true (gtk_revealer_get_reveal_child (GTK_REVEALER (preview->transport_revealer)));
	motion.y_root = origin_y + y + 5;
	g_signal_emit_by_name (preview->video_area, "motion-notify-event", &motion, &handled);
	g_assert_false (gtk_revealer_get_reveal_child (GTK_REVEALER (preview->transport_revealer)));
	media_seek_to (preview, 1800 * GST_SECOND);
	state.new_window_state = 0;
	g_signal_emit_by_name (preview, "window-state-event", &state, &handled);
	g_assert_true (gtk_revealer_get_reveal_child (GTK_REVEALER (preview->transport_revealer)));
	g_assert_true (gtk_widget_get_parent (preview->transport_revealer) == preview->media_box);
	g_assert_true (gtk_widget_get_visible (preview->filename_label));
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	remove_fixture (file);
}

static void
assert_transport_theme (NemoQuickPreview *preview, guint32 background, const char *foreground)
{
	GtkWidget *events = gtk_bin_get_child (GTK_BIN (preview->transport_revealer));
	GtkWidget *transport = gtk_bin_get_child (GTK_BIN (events));
	g_assert_false (gtk_event_box_get_visible_window (GTK_EVENT_BOX (events)));
	iterate_for (100);
	gtk_container_check_resize (GTK_CONTAINER (preview));
	gint width = gtk_widget_get_allocated_width (transport);
	gint height = gtk_widget_get_allocated_height (transport);
	g_assert_cmpint (width, >, 10);
	g_assert_cmpint (height, >, 10);
	cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, width, height);
	cairo_t *cr = cairo_create (surface);
	gtk_widget_draw (transport, cr);
	cairo_destroy (cr);
	cairo_surface_flush (surface);
	guint32 pixel;
	memcpy (&pixel, cairo_image_surface_get_data (surface) +
		(height - 2) * cairo_image_surface_get_stride (surface) + 2 * 4, sizeof pixel);
	g_assert_cmphex (pixel, ==, background);
	cairo_surface_destroy (surface);
	GdkRGBA actual, expected;
	g_assert_true (gdk_rgba_parse (&expected, foreground));
	gtk_style_context_get_color (gtk_widget_get_style_context (preview->time_label),
		GTK_STATE_FLAG_NORMAL, &actual);
	g_assert_true (gdk_rgba_equal (&actual, &expected));
}

static void
test_media_transport_theme (void)
{
	g_autoptr (GtkCssProvider) provider = gtk_css_provider_new ();
	g_autoptr (GError) error = NULL;
	g_assert_true (gtk_css_provider_load_from_data (provider,
		".nemo-quick-preview .background { background-color: white; color: black; }"
		".nemo-quick-preview box.toolbar { background-color: #2d353b;"
		"background-image: none; color: #d3c6aa; transition: none; }", -1, &error));
	g_assert_no_error (error);
	gtk_style_context_add_provider_for_screen (gdk_screen_get_default (),
		GTK_STYLE_PROVIDER (provider), GTK_STYLE_PROVIDER_PRIORITY_USER);
	g_autofree char *path = preview_media_fixture (128, 72);
	GFile *file = g_file_new_for_path (path);
	NemoQuickPreview *preview = g_object_ref_sink (g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));
	nemo_quick_preview_show_file (preview, file, NULL);
	WAIT_UNTIL (preview->media_ready);
	assert_transport_theme (preview, 0xff2d353b, "#d3c6aa");
	GdkEventWindowState state = { .type = GDK_WINDOW_STATE,
		.changed_mask = GDK_WINDOW_STATE_FULLSCREEN, .new_window_state = GDK_WINDOW_STATE_FULLSCREEN };
	gboolean handled;
	g_signal_emit_by_name (preview, "window-state-event", &state, &handled);
	gtk_revealer_set_reveal_child (GTK_REVEALER (preview->transport_revealer), TRUE);
	assert_transport_theme (preview, 0xff2d353b, "#d3c6aa");
	g_assert_true (gtk_css_provider_load_from_data (provider,
		".nemo-quick-preview .background { background-color: white; color: black; }"
		".nemo-quick-preview box.toolbar { background-color: #eee8d5;"
		"background-image: none; color: #073642; transition: none; }", -1, &error));
	g_assert_no_error (error);
	gtk_style_context_reset_widgets (gdk_screen_get_default ());
	assert_transport_theme (preview, 0xffeee8d5, "#073642");
	state.new_window_state = 0;
	g_signal_emit_by_name (preview, "window-state-event", &state, &handled);
	assert_transport_theme (preview, 0xffeee8d5, "#073642");
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	gtk_style_context_remove_provider_for_screen (gdk_screen_get_default (), GTK_STYLE_PROVIDER (provider));
	remove_fixture (file);
}

static void
test_media_frame_metadata (void)
{
	GstCaps *caps = gst_caps_from_string (
		"video/x-raw,format=BGRx,width=2,height=2,framerate=25/1");
	GstBuffer *buffer = gst_buffer_new_allocate (NULL, 40, NULL);
	gsize offsets[GST_VIDEO_MAX_PLANES] = { 8 };
	gint strides[GST_VIDEO_MAX_PLANES] = { 16 };
	gst_buffer_memset (buffer, 0, 0, 40);
	gst_buffer_memset (buffer, 8, 0x44, 8);
	gst_buffer_memset (buffer, 24, 0x88, 8);
	g_assert_nonnull (gst_buffer_add_video_meta_full (
		buffer, GST_VIDEO_FRAME_FLAG_NONE, GST_VIDEO_FORMAT_BGRx, 2, 2, 1, offsets, strides));
	GstSample *sample = gst_sample_new (buffer, caps, NULL, NULL);
	GstVideoInfo info;
	GError *error = NULL;
	cairo_surface_t *surface = nemo_preview_media_render_frame (sample, &info, &error);
	g_assert_no_error (error);
	g_assert_nonnull (surface);
	const guint8 *pixels = cairo_image_surface_get_data (surface);
	int stride = cairo_image_surface_get_stride (surface);
	for (int column = 0; column < 8; column++) {
		g_assert_cmphex (pixels[column], ==, 0x44);
		g_assert_cmphex (pixels[stride + column], ==, 0x88);
	}
	cairo_surface_destroy (surface);
	gst_sample_unref (sample);
	gst_buffer_unref (buffer);
	buffer = gst_buffer_new_allocate (NULL, 1, NULL);
	sample = gst_sample_new (buffer, caps, NULL, NULL);
	g_assert_null (nemo_preview_media_render_frame (sample, &info, &error));
	g_assert_error (error, GST_RESOURCE_ERROR, GST_RESOURCE_ERROR_READ);
	g_clear_error (&error);
	gst_sample_unref (sample);
	gst_buffer_unref (buffer);
	gst_caps_unref (caps);
}

static void
test_media_aspect_ratio (void)
{
	const struct {
		int width, height, par_n, par_d, output_width, output_height;
	} cases[] = {
		{ 2160, 3840, 1, 1, 608, 1080 },
		{ 3840, 1600, 1, 1, 1920, 800 },
		{ 720, 576, 16, 15, 768, 576 },
		{ 128, 72, 1, 1, 128, 72 },
	};
	for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
		g_autofree char *description = g_strdup_printf (
			"videotestsrc num-buffers=1 pattern=red ! "
			"video/x-raw,width=%d,height=%d,pixel-aspect-ratio=%d/%d ! "
			"videoconvert ! videoscale",
			cases[i].width, cases[i].height, cases[i].par_n, cases[i].par_d);
		GError *error = NULL;
		GstElement *source = gst_parse_bin_from_description (description, TRUE, &error);
		g_assert_no_error (error);
		GstElement *sink = nemo_preview_media_create_sink (&error);
		g_assert_no_error (error);
		GstElement *pipeline = gst_pipeline_new (NULL);
		gst_bin_add_many (GST_BIN (pipeline), source, sink, NULL);
		g_assert_true (gst_element_link (source, sink));
		g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PAUSED),
				 !=, GST_STATE_CHANGE_FAILURE);
		g_assert_cmpint (gst_element_get_state (pipeline, NULL, NULL, 5 * GST_SECOND),
				 ==, GST_STATE_CHANGE_SUCCESS);
		GstSample *sample = gst_app_sink_pull_preroll (GST_APP_SINK (sink));
		g_assert_nonnull (sample);
		GstVideoInfo info;
		cairo_surface_t *surface = nemo_preview_media_render_frame (sample, &info, &error);
		g_assert_no_error (error);
		g_assert_nonnull (surface);
		g_assert_cmpint (cairo_image_surface_get_width (surface), ==, cases[i].output_width);
		g_assert_cmpint (cairo_image_surface_get_height (surface), ==, cases[i].output_height);
		g_assert_cmpint (GST_VIDEO_INFO_PAR_N (&info), ==, 1);
		g_assert_cmpint (GST_VIDEO_INFO_PAR_D (&info), ==, 1);
		gboolean retain_sample;
		guint max_buffers;
		g_object_get (sink, "enable-last-sample", &retain_sample, "max-buffers", &max_buffers, NULL);
		g_assert_false (retain_sample);
		g_assert_cmpuint (max_buffers, ==, 1);
		cairo_surface_destroy (surface);
		gst_sample_unref (sample);
		gst_element_set_state (pipeline, GST_STATE_NULL);
		gst_object_unref (pipeline);
	}
}

static void
test_media_optional_decoders (void)
{
	GstElement *source = gst_pipeline_new (NULL);
	const char *types[] = { "audio/x-opus", "video/x-vp8", "text/x-raw" };

	for (guint i = 0; i < G_N_ELEMENTS (types); i++) {
		GstCaps *caps = gst_caps_from_string (types[i]);
		GstMessage *message = gst_missing_decoder_message_new (source, caps);
		g_autofree char *video_error = nemo_preview_media_missing_plugin (message, FALSE);
		g_autofree char *audio_error = nemo_preview_media_missing_plugin (message, TRUE);
		g_assert_cmpint (video_error != NULL, ==, i == 1);
		g_assert_cmpint (audio_error != NULL, ==, i == 0);
		gst_message_unref (message);
		gst_caps_unref (caps);
	}
	gst_object_unref (source);
}
#endif

static void
test_optional_hidden_attribute (void)
{
	GFileInfo *info = g_file_info_new ();

	g_file_info_set_name (info, "member.txt");
	g_assert_false (preview_file_info_is_hidden (info));
	g_file_info_set_name (info, ".hidden");
	g_assert_true (preview_file_info_is_hidden (info));
	g_file_info_set_is_hidden (info, FALSE);
	g_assert_false (preview_file_info_is_hidden (info));
	g_file_info_set_name (info, "member.txt");
	g_file_info_set_is_hidden (info, TRUE);
	g_assert_true (preview_file_info_is_hidden (info));
	g_object_unref (info);
}

static void
test_optional_file_information (void)
{
	char *directory = g_dir_make_tmp ("nemo-preview-info-XXXXXX", NULL);
	char *path = g_build_filename (directory, "unknown.dat", NULL);
	GFile *file = g_file_new_for_path (path);
	GFileInfo *info = g_file_info_new ();
	NemoQuickPreview *preview = g_object_ref_sink (
		g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));

	g_assert_true (g_file_set_contents (path, "\0\1\2", 3, NULL));
	g_file_info_set_file_type (info, G_FILE_TYPE_REGULAR);
	show_file_content (preview, file, info);
	g_assert_cmpint (preview->mode, ==, PREVIEW_HEX);
	g_assert_cmpint (nemo_paged_viewer_get_mode (preview->paged_viewer), ==, NEMO_VIEWER_MODE_HEX);
	g_assert_cmpstr (gtk_header_bar_get_subtitle (GTK_HEADER_BAR (preview->header_bar)),
			 ==, "Size unknown — unknown");
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	g_object_unref (info);
	remove_fixture (file);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
	g_free (path);
	g_free (directory);
}

static void
test_parent_entry (void)
{
	NemoQuickPreview *preview = g_object_ref_sink (
		g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));
	NemoFile *parent = nemo_file_new_parent_entry ();
	GFile *location = nemo_file_get_location (parent);
	nemo_quick_preview_show_file (preview, location, NULL);
	g_assert_null (preview->current_file);
	g_assert_false (gtk_widget_get_visible (GTK_WIDGET (preview)));
	g_object_unref (location);
	nemo_file_unref (parent);
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
}

static void
complete_preview_delete (gboolean cancelled, gboolean remove)
{
	g_assert_nonnull (delete_callback);
	if (remove)
		g_assert_true (g_file_delete (delete_target, NULL, NULL));
	NemoDeleteCallback callback = delete_callback;
	gpointer data = delete_callback_data;
	delete_callback = NULL;
	delete_callback_data = NULL;
	callback (NULL, cancelled, data);
	g_clear_object (&delete_target);
}

static void
test_quick_delete (void)
{
	char *directory = g_dir_make_tmp ("nemo-preview-delete-XXXXXX", NULL);
	GFile *first = write_image (directory, "a.png", 0xff0000ff);
	GFile *second = write_image (directory, "b.png", 0x00ff00ff);
	GFile *third = write_image (directory, "c.png", 0x0000ffff);
	NemoQuickPreview *preview = g_object_ref_sink (g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));
	nemo_quick_preview_show_file (preview, first, NULL);
	WAIT_UNTIL (preview->mode == PREVIEW_IMAGE && preview->dir_files != NULL);
	GdkEventKey key = { .keyval = GDK_KEY_Delete };
	delete_calls = 0;
	g_assert_true (on_key_press (GTK_WIDGET (preview), &key, NULL));
	g_assert_true (g_file_equal (delete_target, first));
	g_assert_true (on_key_press (GTK_WIDGET (preview), &key, NULL));
	g_assert_cmpuint (delete_calls, ==, 1);
	navigate_to_offset (preview, 1);
	g_assert_true (g_file_equal (preview->current_file, first));
	complete_preview_delete (TRUE, FALSE);
	g_assert_null (preview->delete_request);
	g_assert_true (g_file_query_exists (first, NULL));
	/* A skipped/failed operation must not remove a file from navigation. */
	g_assert_true (on_key_press (GTK_WIDGET (preview), &key, NULL));
	complete_preview_delete (FALSE, FALSE);
	WAIT_UNTIL (preview->delete_request == NULL);
	g_assert_true (g_file_equal (preview->current_file, first));
	g_assert_cmpuint (preview->dir_files->len, ==, 3);
	/* Search entry Delete edits text rather than deleting the preview file. */
	gtk_search_bar_set_search_mode (GTK_SEARCH_BAR (preview->search_bar), TRUE);
	gtk_widget_grab_focus (preview->search_entry);
	g_assert_false (on_key_press (GTK_WIDGET (preview), &key, NULL));
	g_assert_null (preview->delete_request);
	gtk_search_bar_set_search_mode (GTK_SEARCH_BAR (preview->search_bar), FALSE);
	gtk_widget_grab_focus (preview->next_button);
	key.state = GDK_SHIFT_MASK;
	g_assert_false (on_key_press (GTK_WIDGET (preview), &key, NULL));
	key.state = 0;
	g_assert_true (on_key_press (GTK_WIDGET (preview), &key, NULL));
	complete_preview_delete (FALSE, TRUE);
	WAIT_UNTIL (preview->delete_request == NULL && g_file_equal (preview->current_file, second));
	g_assert_cmpuint (preview->dir_files->len, ==, 2);
	navigate_to_offset (preview, 1);
	g_assert_true (g_file_equal (preview->current_file, third));
	g_assert_true (on_key_press (GTK_WIDGET (preview), &key, NULL));
	complete_preview_delete (FALSE, TRUE);
	WAIT_UNTIL (preview->delete_request == NULL && g_file_equal (preview->current_file, second));
	g_assert_cmpuint (preview->dir_files->len, ==, 1);
	g_assert_true (on_key_press (GTK_WIDGET (preview), &key, NULL));
	complete_preview_delete (FALSE, TRUE);
	WAIT_UNTIL (!gtk_widget_get_visible (GTK_WIDGET (preview)));
	g_assert_null (preview->current_file);
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	g_object_unref (first);
	g_object_unref (second);
	g_object_unref (third);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
	g_free (directory);
}

static void
test_quick_delete_stale (void)
{
	char *directory = g_dir_make_tmp ("nemo-preview-delete-stale-XXXXXX", NULL);
	GFile *first = write_image (directory, "a.png", 0xff0000ff);
	GFile *second = write_image (directory, "b.png", 0x00ff00ff);
	NemoQuickPreview *preview = g_object_ref_sink (g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));
	nemo_quick_preview_show_file (preview, first, NULL);
	WAIT_UNTIL (preview->dir_files != NULL);
	preview_delete_current_file (preview);
	nemo_quick_preview_dismiss (preview);
	nemo_quick_preview_show_file (preview, second, NULL);
	complete_preview_delete (FALSE, TRUE);
	iterate_for (50);
	g_assert_true (g_file_equal (preview->current_file, second));
	preview_delete_current_file (preview);
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	complete_preview_delete (TRUE, FALSE);
	remove_fixture (second);
	g_object_unref (first);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
	g_free (directory);
}

static void
test_quick_delete_real_trash (void)
{
	char *directory = g_dir_make_tmp ("nemo-preview-real-trash-XXXXXX", NULL);
	GFile *file = write_image (directory, "cleanup.png", 0xff0000ff);
	NemoQuickPreview *preview = g_object_ref_sink (g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL));
	nemo_quick_preview_show_file (preview, file, NULL);
	WAIT_UNTIL (preview->dir_files != NULL);
	g_settings_set_boolean (nemo_preferences, NEMO_PREFERENCES_CONFIRM_TRASH, FALSE);
	real_preview_delete = TRUE;
	preview_delete_current_file (preview);
	WAIT_UNTIL (!gtk_widget_get_visible (GTK_WIDGET (preview)));
	real_preview_delete = FALSE;
	g_assert_false (g_file_query_exists (file, NULL));
	g_autofree char *trashed_path = g_build_filename (g_get_user_data_dir (), "Trash", "files", "cleanup.png", NULL);
	g_assert_true (g_file_test (trashed_path, G_FILE_TEST_IS_REGULAR));
	gtk_widget_destroy (GTK_WIDGET (preview));
	g_object_unref (preview);
	g_object_unref (file);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
	g_free (directory);
}

#ifdef HAVE_GSTREAMER
static GFile *
player_track_fixture (const char *directory, const char *name)
{
	g_autofree char *encoded = preview_media_encode_fixture (
		"audiotestsrc num-buffers=200 samplesperbuffer=4800 freq=440 ! "
		"audio/x-raw,rate=48000 ! wavenc ! filesink name=output", "wav");
	g_autofree char *path = g_build_filename (directory, name, NULL);
	g_assert_cmpint (g_rename (encoded, path), ==, 0);
	return g_file_new_for_path (path);
}

static void
assert_player_playlist_row (NemoQuickPreview *player, gint index)
{
	GtkTreeView *view = GTK_TREE_VIEW (player->playlist_view);
	GtkTreePath *cursor = NULL, *start = NULL, *end = NULL;
	gtk_tree_view_get_cursor (view, &cursor, NULL);
	g_assert_nonnull (cursor);
	g_assert_cmpint (gtk_tree_path_get_indices (cursor)[0], ==, index);
	GtkTreeModel *model;
	GtkTreeIter iter;
	g_assert_true (gtk_tree_selection_get_selected (gtk_tree_view_get_selection (view), &model, &iter));
	GtkTreePath *selected = gtk_tree_model_get_path (model, &iter);
	g_assert_cmpint (gtk_tree_path_compare (selected, cursor), ==, 0);
	g_assert_true (gtk_tree_view_get_visible_range (view, &start, &end));
	g_assert_cmpint (gtk_tree_path_compare (start, cursor), <=, 0);
	g_assert_cmpint (gtk_tree_path_compare (cursor, end), <=, 0);
	gtk_tree_path_free (selected);
	gtk_tree_path_free (cursor);
	gtk_tree_path_free (start);
	gtk_tree_path_free (end);
}

static void
assert_player_playlist_highlight (NemoQuickPreview *player)
{
	GtkWidget *view = player->playlist_view;
	GtkStyleContext *style = gtk_widget_get_style_context (view);
	for (guint backdrop = 0; backdrop < 2; backdrop++) {
		GdkRGBA background, foreground;
		GtkStateFlags state = GTK_STATE_FLAG_SELECTED |
			(backdrop ? GTK_STATE_FLAG_BACKDROP : 0);
		gtk_style_context_get_background_color (style, state, &background);
		gtk_style_context_get_color (style, state, &foreground);
		g_assert_cmpfloat_with_epsilon (background.red, 1.0, 0.001);
		g_assert_cmpfloat_with_epsilon (background.green, 138.0 / 255, 0.001);
		g_assert_cmpfloat_with_epsilon (background.blue, 48.0 / 255, 0.001);
		g_assert_cmpfloat_with_epsilon (foreground.red + foreground.green + foreground.blue, 0, 0.001);
	}

	GtkTreePath *path = gtk_tree_path_new_from_indices (player->current_index, -1);
	GdkRectangle area;
	gtk_tree_view_get_background_area (GTK_TREE_VIEW (view), path,
		gtk_tree_view_get_column (GTK_TREE_VIEW (view), 0), &area);
	gtk_tree_path_free (path);
	gint x, y;
	gtk_tree_view_convert_bin_window_to_widget_coords (GTK_TREE_VIEW (view),
		area.x + area.width - 12, area.y + area.height / 2, &x, &y);
	cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32,
		gtk_widget_get_allocated_width (view), gtk_widget_get_allocated_height (view));
	cairo_t *cr = cairo_create (surface);
	gtk_widget_draw (view, cr);
	cairo_destroy (cr);
	cairo_surface_flush (surface);
	g_assert_cmpint (x, >=, 0);
	g_assert_cmpint (x, <, cairo_image_surface_get_width (surface));
	g_assert_cmpint (y, >=, 0);
	g_assert_cmpint (y, <, cairo_image_surface_get_height (surface));
	guint32 pixel = *(guint32 *) (cairo_image_surface_get_data (surface) +
		y * cairo_image_surface_get_stride (surface) + x * 4);
	g_assert_cmphex (pixel, ==, 0xffff8a30);
	cairo_surface_destroy (surface);
}

static void
test_player_playlist_follows_track (void)
{
	GtkCssProvider *theme = gtk_css_provider_new ();
	GdkScreen *screen = gdk_screen_get_default ();
	gtk_css_provider_load_from_data (theme,
		"@define-color theme_selected_bg_color #ff8a30;"
		"@define-color theme_selected_fg_color #000000;"
		".nemo-quick-preview .view { background-color: #000000; color: #ffffff; }"
		"treeview:selected { background-color: #ff8a30; color: #000000; }", -1, NULL);
	gtk_style_context_add_provider_for_screen (screen, GTK_STYLE_PROVIDER (theme),
		GTK_STYLE_PROVIDER_PRIORITY_USER);
	g_autofree char *directory = g_dir_make_tmp ("nemo-player-playlist-XXXXXX", NULL);
	GFile *track = player_track_fixture (directory, "track-220.wav");
	for (guint i = 0; i < 240; i++) {
		if (i == 220)
			continue;
		g_autofree char *name = g_strdup_printf ("track-%03u.wav", i);
		g_autofree char *path = g_build_filename (directory, name, NULL);
		g_autoptr (GFile) file = g_file_new_for_path (path);
		GError *error = NULL;
		g_assert_true (g_file_make_symbolic_link (file, "track-220.wav", NULL, &error));
		g_assert_no_error (error);
	}
	NemoQuickPreview *player = g_object_ref_sink (nemo_quick_preview_new_player ());
	nemo_quick_preview_show_file (player, track, NULL);
	WAIT_UNTIL (player->media_ready && player->dir_files != NULL && player->playlist_fill_id == 0);
	g_assert_cmpuint (player->dir_files->len, ==, 240);
	g_assert_cmpint (player->current_index, ==, 220);
	GdkEventKey key = { .type = GDK_KEY_PRESS, .keyval = GDK_KEY_l, .state = GDK_CONTROL_MASK };
	g_assert_true (on_key_press (GTK_WIDGET (player), &key, NULL));
	iterate_for (100);
	assert_player_playlist_row (player, 220);
	assert_player_playlist_highlight (player);
	GtkTreePath *browse = gtk_tree_path_new_from_indices (5, -1);
	gtk_tree_view_set_cursor (GTK_TREE_VIEW (player->playlist_view), browse, NULL, FALSE);
	gtk_tree_path_free (browse);
	g_assert_true (on_key_press (GTK_WIDGET (player), &key, NULL));
	g_assert_true (on_key_press (GTK_WIDGET (player), &key, NULL));
	iterate_for (100);
	assert_player_playlist_row (player, 220);
	key.keyval = GDK_KEY_Right;
	g_assert_true (on_key_press (GTK_WIDGET (player), &key, NULL));
	WAIT_UNTIL (player->media_ready && player->current_index == 221);
	iterate_for (50);
	assert_player_playlist_row (player, 221);
	assert_player_playlist_highlight (player);
	key.keyval = GDK_KEY_Left;
	g_assert_true (on_key_press (GTK_WIDGET (player), &key, NULL));
	WAIT_UNTIL (player->media_ready && player->current_index == 220);
	iterate_for (50);
	assert_player_playlist_row (player, 220);
	assert_player_playlist_highlight (player);
	gpointer weak = player;
	g_object_add_weak_pointer (G_OBJECT (player), &weak);
	gtk_widget_destroy (GTK_WIDGET (player));
	g_object_unref (player);
	WAIT_UNTIL (weak == NULL);
	for (guint i = 0; i < 240; i++) {
		g_autofree char *name = g_strdup_printf ("track-%03u.wav", i);
		g_autofree char *path = g_build_filename (directory, name, NULL);
		g_assert_cmpint (g_unlink (path), ==, 0);
	}
	g_object_unref (track);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
	gtk_style_context_remove_provider_for_screen (screen, GTK_STYLE_PROVIDER (theme));
	g_object_unref (theme);
}

static void
test_player_transport (void)
{
	g_autofree char *directory = g_dir_make_tmp ("nemo-player-XXXXXX", NULL);
	GFile *first = player_track_fixture (directory, "a.wav");
	GFile *second = player_track_fixture (directory, "b.wav");
	GFile *image = write_image (directory, "c.png", 0xff0000ff);
	NemoQuickPreview *player = g_object_ref_sink (nemo_quick_preview_new_player ());
	nemo_quick_preview_show_file (player, first, NULL);
	WAIT_UNTIL (player->media_ready && player->video_playing && player->dir_files != NULL &&
		    player->playlist_fill_id == 0);
	g_assert_cmpint (NEMO_MEDIA_VISUALIZER (player->visualizer)->last_pcm, ==, 0);
	g_assert_null (NEMO_MEDIA_VISUALIZER (player->visualizer)->frame);
	g_assert_cmpuint (player->dir_files->len, ==, 2);
	g_assert_cmpint (gtk_tree_model_iter_n_children (GTK_TREE_MODEL (player->playlist_model), NULL), ==, 2);
	g_assert_false (player->video_muted);
	double volume;
	gtk_range_set_value (GTK_RANGE (player->volume_scale), 37);
	g_object_get (player->pipeline, "volume", &volume, NULL);
	g_assert_cmpfloat_with_epsilon (volume, 0.37, 0.0001);
	mute_clicked_cb (GTK_BUTTON (player->mute_btn), player);
	g_assert_true (player->video_muted);
	gtk_range_set_value (GTK_RANGE (player->volume_scale), 24);
	mute_clicked_cb (GTK_BUTTON (player->mute_btn), player);
	g_object_get (player->pipeline, "volume", &volume, NULL);
	g_assert_false (player->video_muted);
	g_assert_cmpfloat_with_epsilon (volume, 0.24, 0.0001);
	gtk_widget_grab_focus (player->volume_scale);
	GdkEventKey volume_key = { .type = GDK_KEY_PRESS, .keyval = GDK_KEY_Right };
	g_assert_false (on_key_press (GTK_WIDGET (player), &volume_key, NULL));
	GdkEvent *key_event = gdk_event_new (GDK_KEY_PRESS);
	key_event->key.keyval = GDK_KEY_Right;
	GdkKeymapKey *entries = NULL;
	gint n_entries = 0;
	g_assert_true (gdk_keymap_get_entries_for_keyval (
		gdk_keymap_get_for_display (gtk_widget_get_display (GTK_WIDGET (player))),
		GDK_KEY_Right, &entries, &n_entries));
	g_assert_cmpint (n_entries, >, 0);
	key_event->key.hardware_keycode = entries[0].keycode;
	key_event->key.group = entries[0].group;
	g_free (entries);
	key_event->key.window = g_object_ref (gtk_widget_get_window (player->volume_scale));
	gdk_event_set_device (key_event, gdk_seat_get_keyboard (
		gdk_display_get_default_seat (gtk_widget_get_display (GTK_WIDGET (player)))));
	gboolean handled = FALSE;
	g_signal_emit_by_name (player->volume_scale, "key-press-event", &key_event->key, &handled);
	gdk_event_free (key_event);
	g_assert_true (handled);
	g_object_get (player->pipeline, "volume", &volume, NULL);
	g_assert_cmpfloat_with_epsilon (volume, 0.25, 0.0001);
	gtk_range_set_value (GTK_RANGE (player->volume_scale), 24);
	gtk_widget_grab_focus (player->video_area);
	g_assert_cmpint (gtk_combo_box_get_active (GTK_COMBO_BOX (player->visuals_combo)), ==, 0);
	g_assert_true (gtk_widget_get_parent (player->mute_btn) == gtk_widget_get_parent (player->volume_scale));
	GList *volume_children = gtk_container_get_children (GTK_CONTAINER (gtk_widget_get_parent (player->mute_btn)));
	GList *mute_child = g_list_find (volume_children, player->mute_btn);
	g_assert_nonnull (mute_child);
	g_assert_nonnull (mute_child->next);
	g_assert_true (mute_child->next->data == player->volume_scale);
	g_list_free (volume_children);
	g_assert_false (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (player->binaural_button)));
	g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (player->player_display)), ==, "audio");
#ifdef HAVE_PROJECTM
	gint chosen = nemo_media_visualizer_get_n_presets () - 1;
	gtk_combo_box_set_active (GTK_COMBO_BOX (player->visuals_combo), chosen + 2);
	NemoMediaVisualizer *visual = NEMO_MEDIA_VISUALIZER (player->visualizer);
	WAIT_UNTIL (visual->last_pcm > 0 && (visual->frame != NULL || visual->render_error != NULL));
	g_assert_null (visual->render_error);
	if (g_getenv ("NEMO_TEST_VISUAL_OUTPUT") != NULL) {
		iterate_for (400);
		GdkWindow *window = gtk_widget_get_window (GTK_WIDGET (player));
		GdkPixbuf *shot = gdk_pixbuf_get_from_window (window, 0, 0,
			gdk_window_get_width (window), gdk_window_get_height (window));
		g_assert_nonnull (shot);
		g_autofree char *path = g_build_filename (g_getenv ("NEMO_TEST_VISUAL_OUTPUT"),
			"player-projectm-controls.png", NULL);
		GError *error = NULL;
		g_assert_true (gdk_pixbuf_save (shot, path, "png", &error, NULL));
		g_assert_no_error (error);
		g_object_unref (shot);
	}
	g_assert_cmpuint (visual->preset, ==, chosen);
	g_assert_false (visual->automatic);
	visual->preset_time = 29.99;
	iterate_for (150);
	g_assert_cmpuint (visual->preset, ==, chosen);
	gtk_combo_box_set_active (GTK_COMBO_BOX (player->visuals_combo), 1);
	visual->preset_time = 29.99;
	WAIT_UNTIL (visual->preset != chosen);
	g_assert_true (visual->automatic);
	gtk_combo_box_set_active (GTK_COMBO_BOX (player->visuals_combo), 0);
	WAIT_UNTIL (!visual->rendering);
	g_assert_cmpuint (visual->tick, ==, 0);
	gint64 last_pcm = visual->last_pcm;
	iterate_for (100);
	/* Previously queued bus messages may arrive once after opt-out. */
	last_pcm = visual->last_pcm;
	iterate_for (100);
	g_assert_cmpint (visual->last_pcm, ==, last_pcm);
#endif
	GdkEventKey key = { .type = GDK_KEY_PRESS, .keyval = GDK_KEY_l, .state = GDK_CONTROL_MASK };
	g_assert_true (on_key_press (GTK_WIDGET (player), &key, NULL));
	g_assert_true (gtk_widget_get_visible (player->playlist_scroll));
	GtkCssProvider *playlist_css = gtk_css_provider_new ();
	gtk_css_provider_load_from_resource (playlist_css, "/org/nemo/nemo-style-application.css");
	gtk_style_context_add_provider_for_screen (gtk_widget_get_screen (GTK_WIDGET (player)),
		GTK_STYLE_PROVIDER (playlist_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	GtkStyleContext *playlist_context = gtk_widget_get_style_context (player->playlist_view);
	GdkRGBA expected_bg, expected_fg;
	g_assert_true (gtk_style_context_lookup_color (playlist_context, "theme_selected_bg_color", &expected_bg));
	g_assert_true (gtk_style_context_lookup_color (playlist_context, "theme_selected_fg_color", &expected_fg));
	GtkStateFlags selection_states[] = { GTK_STATE_FLAG_SELECTED,
		GTK_STATE_FLAG_SELECTED | GTK_STATE_FLAG_BACKDROP };
	for (guint i = 0; i < G_N_ELEMENTS (selection_states); i++) {
		GdkRGBA bg, fg;
		gtk_style_context_get_background_color (playlist_context, selection_states[i], &bg);
		gtk_style_context_get_color (playlist_context, selection_states[i], &fg);
		g_assert_true (gdk_rgba_equal (&bg, &expected_bg));
		g_assert_true (gdk_rgba_equal (&fg, &expected_fg));
	}
	gtk_style_context_remove_provider_for_screen (gtk_widget_get_screen (GTK_WIDGET (player)),
		GTK_STYLE_PROVIDER (playlist_css));
	g_object_unref (playlist_css);
	play_pause_clicked_cb (GTK_BUTTON (player->play_btn), player);
	g_assert_false (player->video_playing);
	for (gint speed = 5; speed <= 6; speed++) {
		gtk_combo_box_set_active (GTK_COMBO_BOX (player->speed_combo), speed);
		g_assert_cmpfloat (player->playback_rate, ==, speed == 5 ? 2 : 3);
		iterate_for (100);
		g_assert_false (player->video_playing);
		play_pause_clicked_cb (GTK_BUTTON (player->play_btn), player);
		iterate_for (200);
		gint64 before, after;
		g_assert_true (gst_element_query_position (player->pipeline, GST_FORMAT_TIME, &before));
		gint64 start = g_get_monotonic_time ();
		iterate_for (250);
		g_assert_true (gst_element_query_position (player->pipeline, GST_FORMAT_TIME, &after));
		double measured = (after - before) / ((g_get_monotonic_time () - start) * 1000.0);
		g_assert_cmpfloat (fabs (measured - player->playback_rate), <, 0.35);
		play_pause_clicked_cb (GTK_BUTTON (player->play_btn), player);
	}
	gtk_combo_box_set_active_id (GTK_COMBO_BOX (player->visuals_combo), "stereo-spectrum");
	g_signal_emit_by_name (player->next_button, "clicked");
	WAIT_UNTIL (player->media_ready && player->video_playing && g_file_equal (player->current_file, second));
	g_object_get (player->pipeline, "volume", &volume, NULL);
	g_assert_cmpfloat_with_epsilon (volume, 0.24, 0.0001);
	g_assert_cmpfloat (player->playback_rate, ==, 3);
	g_assert_cmpstr (gtk_combo_box_get_active_id (GTK_COMBO_BOX (player->visuals_combo)), ==, "stereo-spectrum");
	g_assert_cmpuint (NEMO_MEDIA_VISUALIZER (player->visualizer)->preset, ==, 18);
	g_assert_false (NEMO_MEDIA_VISUALIZER (player->visualizer)->automatic);
	g_signal_emit_by_name (player->prev_button, "clicked");
	WAIT_UNTIL (player->media_ready && g_file_equal (player->current_file, first));
	g_assert_cmpstr (gtk_combo_box_get_active_id (GTK_COMBO_BOX (player->visuals_combo)), ==, "stereo-spectrum");
	gtk_combo_box_set_active_id (GTK_COMBO_BOX (player->visuals_combo), "off");
	key.keyval = GDK_KEY_Delete;
	key.state = 0;
	g_assert_true (on_key_press (GTK_WIDGET (player), &key, NULL));
	g_assert_true (g_file_equal (delete_target, first));
	complete_preview_delete (TRUE, FALSE);
	g_assert_true (g_file_equal (player->current_file, first));
	g_assert_true (on_key_press (GTK_WIDGET (player), &key, NULL));
	complete_preview_delete (FALSE, TRUE);
	WAIT_UNTIL (player->delete_request == NULL && player->media_ready &&
		    g_file_equal (player->current_file, second) && player->playlist_fill_id == 0);
	g_assert_cmpuint (player->dir_files->len, ==, 1);
	g_assert_cmpint (gtk_tree_model_iter_n_children (GTK_TREE_MODEL (player->playlist_model), NULL), ==, 1);
	g_assert_true (g_file_query_exists (image, NULL));
	g_assert_cmpfloat (gtk_widget_get_opacity (GTK_WIDGET (player)), ==, 1);
	GdkEventWindowState fullscreen = { .new_window_state = GDK_WINDOW_STATE_FULLSCREEN };
	preview_window_state (GTK_WIDGET (player), &fullscreen, NULL);
	g_assert_true (gtk_widget_get_parent (player->transport_revealer) == player->media_overlay);
	g_assert_true (gtk_widget_is_ancestor (player->volume_scale, player->transport_revealer));
	key.keyval = GDK_KEY_Escape;
	g_assert_true (on_key_press (GTK_WIDGET (player), &key, NULL));
	g_assert_false (player->destroyed);
	fullscreen.new_window_state = 0;
	preview_window_state (GTK_WIDGET (player), &fullscreen, NULL);
	gint64 duration;
	g_assert_true (gst_element_query_duration (player->pipeline, GST_FORMAT_TIME, &duration));
	g_assert_true (media_seek_with_rate (player, GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE,
					   duration - GST_SECOND / 5));
	WAIT_UNTIL (player->player_finished && player->advance_id == 0);
	g_assert_false (player->video_playing);
	g_assert_true (g_file_equal (player->current_file, second));
	play_pause_clicked_cb (GTK_BUTTON (player->play_btn), player);
	g_assert_true (player->video_playing);
	g_assert_false (player->player_finished);
	key.keyval = GDK_KEY_Delete;
	g_assert_true (on_key_press (GTK_WIDGET (player), &key, NULL));
	complete_preview_delete (FALSE, TRUE);
	WAIT_UNTIL (player->destroyed);
	gtk_widget_destroy (GTK_WIDGET (player));
	g_object_unref (player);
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	g_object_unref (second);
	remove_fixture (image);
	g_object_unref (first);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
}

static void
test_player_video_loop (void)
{
	g_autofree char *directory = g_dir_make_tmp ("nemo-player-loop-XXXXXX", NULL);
	g_autofree char *encoded = preview_media_encode_fixture (
		"videotestsrc num-buffers=60 pattern=smpte ! "
		"video/x-raw,format=I420,width=128,height=72,framerate=30/1 ! "
		"vp8enc deadline=1 threads=2 ! webmmux ! filesink name=output", "webm");
	g_autofree char *path = g_build_filename (directory, "a.webm", NULL);
	g_assert_cmpint (g_rename (encoded, path), ==, 0);
	GFile *video = g_file_new_for_path (path);
	GFile *first_audio = player_track_fixture (directory, "b.wav");
	GFile *second_audio = player_track_fixture (directory, "c.wav");
	NemoQuickPreview *player = g_object_ref_sink (nemo_quick_preview_new_player ());
	nemo_quick_preview_show_file (player, video, NULL);
	WAIT_UNTIL (player->media_ready && player->video_playing &&
		    player->frame_surface != NULL && player->dir_files != NULL &&
		    player->playlist_fill_id == 0);
	g_assert_false (player->media_is_audio);
	g_assert_cmpuint (player->dir_files->len, ==, 3);
	GstElement *pipeline = player->pipeline;
	gint64 duration, position;
	g_assert_true (gst_element_query_duration (pipeline, GST_FORMAT_TIME, &duration));
	for (guint i = 0; i < 2; i++) {
		gtk_combo_box_set_active (GTK_COMBO_BOX (player->speed_combo), i == 0 ? 2 : 5);
		iterate_for (100);
		g_assert_true (media_seek_with_rate (player, GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE,
						   duration - GST_SECOND / 5));
		WAIT_UNTIL (gst_element_query_position (pipeline, GST_FORMAT_TIME, &position) &&
			    position < duration / 2 && player->video_playing && !player->player_finished);
		g_assert_true (player->pipeline == pipeline);
		g_assert_true (g_file_equal (player->current_file, video));
		g_assert_cmpint (player->current_index, ==, 0);
		g_assert_cmpfloat (player->playback_rate, ==, i == 0 ? 1 : 2);
		g_assert_cmpuint (player->advance_id, ==, 0);
		gint64 before = position;
		iterate_for (100);
		g_assert_true (gst_element_query_position (pipeline, GST_FORMAT_TIME, &position));
		g_assert_cmpint (position, >, before);
	}
	g_signal_emit_by_name (player->next_button, "clicked");
	WAIT_UNTIL (player->media_ready && player->video_playing &&
		    g_file_equal (player->current_file, first_audio));
	g_assert_true (player->media_is_audio);
	g_assert_true (gst_element_query_duration (player->pipeline, GST_FORMAT_TIME, &duration));
	g_assert_true (media_seek_with_rate (player, GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE,
					   duration - GST_SECOND / 5));
	WAIT_UNTIL (player->media_ready && player->video_playing &&
		    g_file_equal (player->current_file, second_audio));
	gtk_widget_destroy (GTK_WIDGET (player));
	g_object_unref (player);
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	remove_fixture (video);
	remove_fixture (first_audio);
	remove_fixture (second_audio);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
}

static void
test_player_voice_pitch (void)
{
	g_autofree char *directory = g_dir_make_tmp ("nemo-player-pitch-XXXXXX", NULL);
	GFile *file = player_track_fixture (directory, "voice.wav");
	g_autofree char *uri = g_file_get_uri (file);
	for (guint rate = 2; rate <= 3; rate++) {
		GError *error = NULL;
		GstElement *pipeline = gst_element_factory_make ("playbin", NULL);
		GstElement *filter = nemo_media_audio_filter_new (&error);
		GstElement *sink = gst_element_factory_make ("appsink", NULL);
		g_assert_no_error (error);
		gst_object_ref_sink (sink);
		GstCaps *caps = gst_caps_new_simple ("audio/x-raw", "channels", G_TYPE_INT, 2,
			"rate", G_TYPE_INT, 48000, "format", G_TYPE_STRING,
			G_BYTE_ORDER == G_LITTLE_ENDIAN ? "F32LE" : "F32BE", NULL);
		g_object_set (sink, "caps", caps, NULL);
		gst_caps_unref (caps);
		g_object_set (pipeline, "uri", uri, "audio-filter", filter, "audio-sink", sink, NULL);
		g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PAUSED), !=, GST_STATE_CHANGE_FAILURE);
		g_assert_cmpint (gst_element_get_state (pipeline, NULL, NULL, 5 * GST_SECOND), ==, GST_STATE_CHANGE_SUCCESS);
		g_assert_true (gst_element_seek (pipeline, rate, GST_FORMAT_TIME,
			GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE,
			GST_SEEK_TYPE_SET, 0, GST_SEEK_TYPE_NONE, GST_CLOCK_TIME_NONE));
		g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
		guint frames = 0, crossings = 0;
		float previous = 0;
		while (frames < 48000) {
			GstSample *sample = gst_app_sink_try_pull_sample (GST_APP_SINK (sink), 5 * GST_SECOND);
			g_assert_nonnull (sample);
			GstMapInfo map;
			g_assert_true (gst_buffer_map (gst_sample_get_buffer (sample), &map, GST_MAP_READ));
			float *values = (float *) map.data;
			for (guint i = 0; i < map.size / sizeof (float); i += 2) {
				if (values[i] > 0 && previous <= 0)
					crossings++;
				previous = values[i];
				frames++;
			}
			gst_buffer_unmap (gst_sample_get_buffer (sample), &map);
			gst_sample_unref (sample);
		}
		double frequency = crossings * 48000.0 / frames;
		g_assert_cmpfloat (fabs (frequency - 440), <, 8);
		gst_element_set_state (pipeline, GST_STATE_NULL);
		gst_object_unref (pipeline);
		gst_object_unref (sink);
		gst_object_unref (filter);
	}
	remove_fixture (file);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
}

static double
visual_frame_difference (cairo_surface_t *first, cairo_surface_t *second)
{
	guint32 *a = (guint32 *) cairo_image_surface_get_data (first);
	guint32 *b = (guint32 *) cairo_image_surface_get_data (second);
	double difference = 0;
	gint count = cairo_image_surface_get_height (first) * cairo_image_surface_get_stride (first) / 4;
	for (gint i = 0; i < count; i++)
		for (guint channel = 0; channel < 3; channel++)
			difference += abs ((gint) ((a[i] >> (channel * 8)) & 255) -
				(gint) ((b[i] >> (channel * 8)) & 255));
	return difference / (count * 3);
}

static void
visual_save_example (cairo_surface_t *surface, const char *name)
{
	const char *directory = g_getenv ("NEMO_TEST_VISUAL_OUTPUT");
	if (directory == NULL)
		return;
	g_autofree char *path = g_build_filename (directory, name, NULL);
	cairo_surface_t *output = cairo_image_surface_create (CAIRO_FORMAT_RGB24, 960, 540);
	cairo_t *cr = cairo_create (output);
	cairo_set_source_rgb (cr, 0.012, 0.008, 0.025);
	cairo_paint (cr);
	cairo_scale (cr, 960.0 / cairo_image_surface_get_width (surface),
		540.0 / cairo_image_surface_get_height (surface));
	cairo_set_source_surface (cr, surface, 0, 0);
	cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_BILINEAR);
	cairo_paint (cr);
	g_assert_cmpint (cairo_surface_write_to_png (output, path), ==, CAIRO_STATUS_SUCCESS);
	cairo_destroy (cr);
	cairo_surface_destroy (output);
}

#ifdef HAVE_PROJECTM
static cairo_surface_t *
visual_render_test_preset (NemoMediaVisualizer *visual, const char *preset)
{
	VisualEngine *gpu = &visual->gpu;
	g_assert_true (eglBindAPI (EGL_OPENGL_API));
	g_assert_true (eglMakeCurrent (gpu->display, gpu->surface, gpu->surface, gpu->context));
	projectm_load_preset_data (gpu->engine, preset, FALSE);
	g_assert_null (gpu->error);
	g_assert_true (eglMakeCurrent (gpu->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
	gpu->preset = visual->preset;
	VisualFrame request = { .preset = visual->preset };
	memcpy (request.pcm, visual->pcm, sizeof request.pcm);
	cairo_surface_t *frame = NULL;
	for (guint i = 0; i < 2; i++) {
		g_clear_pointer (&frame, cairo_surface_destroy);
		GTask *task = g_task_new (visual, NULL, NULL, NULL);
		visual_render_worker (task, visual, &request, NULL);
		GError *error = NULL;
		frame = g_task_propagate_pointer (task, &error);
		g_assert_no_error (error);
		g_assert_nonnull (frame);
		g_object_unref (task);
	}
	gpu->preset = G_MAXUINT;
	return frame;
}

static void
visual_assert_shader (NemoMediaVisualizer *visual, const char *preset, const char *stage)
{
	g_auto (GStrv) lines = g_strsplit (preset, "\n", -1);
	gint last = -1;
	for (guint i = 0; lines[i] != NULL; i++)
		if (g_str_has_prefix (lines[i], stage))
			last = i;
	g_assert_cmpint (last, >=, 0);
	GString *probe = g_string_new (NULL);
	for (guint i = 0; lines[i] != NULL; i++) {
		if (g_str_equal (stage, "warp_") && g_str_has_prefix (lines[i], "comp_"))
			continue;
		if ((gint) i == last) {
			char *end = strrchr (lines[i], '}');
			g_assert_nonnull (end);
			g_string_append_len (probe, lines[i], end - lines[i]);
			g_string_append (probe, " ret = float3(1,0,1); ");
			g_string_append (probe, end);
		} else {
			g_string_append (probe, lines[i]);
		}
		g_string_append_c (probe, '\n');
	}
	g_test_message ("Checking %s shader", stage);
	cairo_surface_t *frame = visual_render_test_preset (visual, probe->str);
	g_string_free (probe, TRUE);
	guint32 *pixels = (guint32 *) cairo_image_surface_get_data (frame);
	guint magenta = 0, sampled = 0;
	for (guint y = 16; y < VISUAL_HEIGHT - 16; y += 16)
		for (guint x = 16; x < VISUAL_WIDTH - 16; x += 16) {
			guint32 pixel = pixels[y * VISUAL_WIDTH + x];
			if (((pixel >> 16) & 255) > 200 && (pixel & 255) > 200 &&
			    ((pixel >> 8) & 255) < 60)
				magenta++;
			sampled++;
		}
	/* projectM can silently substitute a default shader after compilation errors. */
	g_assert_cmpuint (magenta, >, sampled * 9 / 10);
	cairo_surface_destroy (frame);
}

static guint
visual_nebula_star_brightness (NemoMediaVisualizer *visual, const char *preset,
			      const char *time, const char *kick, const char *treble)
{
	const char *statement = strstr (preset, "float inten = ");
	g_assert_nonnull (statement);
	const char *end = strchr (statement, ';');
	g_assert_nonnull (end);
	g_autofree char *expression = g_strndup (statement, end - statement + 1);
	g_auto (GStrv) parts = g_strsplit (expression, "time", -1);
	g_autofree char *timed = g_strjoinv (time, parts);
	g_autofree char *probe = g_strdup_printf (
		"[preset00]\nMILKDROP_PRESET_VERSION=201\nPSVERSION_COMP=2\n"
		"per_frame_1=q1=%s; q5=%s;\n"
		"comp_1=`shader_body { float4 rn = float4(0.5,0,0.5,0.5); %s "
		"ret = float3(inten*0.25,0,0); }\n", kick, treble, timed);
	cairo_surface_t *frame = visual_render_test_preset (visual, probe);
	guint32 pixel = *(guint32 *) (cairo_image_surface_get_data (frame) +
		(VISUAL_HEIGHT / 2) * cairo_image_surface_get_stride (frame) + (VISUAL_WIDTH / 2) * 4);
	cairo_surface_destroy (frame);
	g_assert_cmphex (pixel & 0x00ffff, ==, 0);
	guint red = (pixel >> 16) & 255;
	g_assert_cmpuint (red, >, 30);
	g_assert_cmpuint (red, <, 120);
	return red;
}

static void
test_player_projectm_music_accents (void)
{
	NemoMediaVisualizer *visual = NEMO_MEDIA_VISUALIZER (nemo_media_visualizer_new ());
	g_object_ref_sink (visual);
	g_assert_true (visual_engine_init (&visual->gpu));
	g_autoptr (GBytes) bytes = g_resources_lookup_data (
		"/org/nemo/player-presets/nebula-forge.milk", G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
	g_assert_nonnull (bytes);
	g_autofree char *preset = g_strndup (g_bytes_get_data (bytes, NULL), g_bytes_get_size (bytes));
	guint steady = visual_nebula_star_brightness (visual, preset, "0.0", "0", "1");
	guint later = visual_nebula_star_brightness (visual, preset, "0.5235987756", "0", "1");
	g_assert_cmpuint (steady, ==, later);
	guint hit = visual_nebula_star_brightness (visual, preset, "0.5235987756", "1", "1");
	g_assert_cmpuint (hit, >, steady + 12);
	guint loud = visual_nebula_star_brightness (visual, preset, "0.5235987756", "1", "20");
	g_assert_cmpuint (loud, ==, hit);

	g_autoptr (GBytes) neon = g_resources_lookup_data (
		"/org/nemo/player-presets/neon-sacred-geometry.milk", G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
	g_assert_nonnull (neon);
	g_autofree char *source = g_strndup (g_bytes_get_data (neon, NULL), g_bytes_get_size (neon));
	g_auto (GStrv) lines = g_strsplit (source, "\n", -1);
	GString *probe = g_string_new (NULL);
	for (guint i = 0; lines[i] != NULL; i++)
		if (!g_str_has_prefix (lines[i], "warp_") && !g_str_has_prefix (lines[i], "comp_"))
			g_string_append_printf (probe, "%s\n", lines[i]);
	g_string_append (probe, "per_frame_init_2=tb=-10;\n"
		"comp_1=`shader_body { ret = float3(q2,0,0); }\n");
	cairo_surface_t *frame = visual_render_test_preset (visual, probe->str);
	g_string_free (probe, TRUE);
	guint32 pixel = *(guint32 *) (cairo_image_surface_get_data (frame) +
		(VISUAL_HEIGHT / 2) * cairo_image_surface_get_stride (frame) + (VISUAL_WIDTH / 2) * 4);
	g_assert_cmphex (pixel, ==, 0xff000000);
	cairo_surface_destroy (frame);
	g_object_unref (visual);
}
#endif

static gboolean
visual_test_bus (GstBus *bus, GstMessage *message, gpointer data)
{
	if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_ERROR) {
		GError *error = NULL;
		gst_message_parse_error (message, &error, NULL);
		g_error ("projectM fixture: %s", error->message);
	}
	if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_ELEMENT)
		nemo_media_visualizer_handle_message (NEMO_MEDIA_VISUALIZER (data), message);
	return G_SOURCE_CONTINUE;
}

static void
test_player_native_visuals (void)
{
	GError *error = NULL;
	GstElement *pipeline = gst_parse_launch (
		"interleave name=stereo ! audioconvert ! "
		"audio/x-raw,rate=44100,format=F32LE,channels=2 ! identity name=audio "
		"audiotestsrc is-live=true freq=440 ! audio/x-raw,rate=44100 ! stereo.sink_0 "
		"audiotestsrc is-live=true freq=3520 ! audio/x-raw,rate=44100 ! stereo.sink_1", &error);
	g_assert_no_error (error);
	GstElement *audio = gst_bin_get_by_name (GST_BIN (pipeline), "audio");
	GstElement *filter = nemo_media_audio_filter_new (&error);
	GstElement *sink = gst_element_factory_make ("fakesink", NULL);
	g_assert_no_error (error);
	g_assert_nonnull (sink);
	g_object_set (sink, "sync", TRUE, NULL);
	gst_bin_add_many (GST_BIN (pipeline), filter, sink, NULL);
	g_assert_true (gst_element_link_many (audio, filter, sink, NULL));
	gst_object_unref (audio);
	nemo_media_audio_set_visuals (filter, TRUE);
	GtkWidget *window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
	NemoMediaVisualizer *visual = NEMO_MEDIA_VISUALIZER (nemo_media_visualizer_new ());
	nemo_media_visualizer_set_preset (visual, 18);
	gtk_container_add (GTK_CONTAINER (window), GTK_WIDGET (visual));
	gtk_widget_show_all (window);
#ifndef HAVE_PROJECTM
	nemo_media_visualizer_set_preset (visual, 0);
	WAIT_UNTIL (visual->render_error != NULL);
	nemo_media_visualizer_set_preset (visual, 18);
#endif
	GstBus *bus = gst_element_get_bus (pipeline);
	guint watch = gst_bus_add_watch (bus, visual_test_bus, visual);
	gst_object_unref (bus);
	g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
	nemo_media_visualizer_set_playing (visual, TRUE);
	WAIT_UNTIL (visual->rendered_frames >= 8 || visual->render_error != NULL);
	g_assert_null (visual->render_error);
	g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PAUSED), !=, GST_STATE_CHANGE_FAILURE);
	GstState state;
	gst_element_get_state (pipeline, &state, NULL, GST_SECOND);
	g_assert_cmpint (state, ==, GST_STATE_PAUSED);
	iterate_for (100);
	nemo_media_visualizer_set_playing (visual, FALSE);
	WAIT_UNTIL (!visual->rendering);
	guint peaks[2] = { 0, 0 };
	for (guint channel = 0; channel < 2; channel++) {
		for (guint band = 1; band < SPECTRUM_BANDS; band++)
			if (visual->native.levels[channel][band] > visual->native.levels[channel][peaks[channel]])
				peaks[channel] = band;
		double expected = channel == 0 ? 440 : 3520;
		g_assert_cmpfloat (fabs (log (spectrum_frequency (peaks[channel]) / expected)), <, 0.1);
		g_assert_cmpfloat (visual->native.levels[channel][peaks[channel]], >, 0.7);
	}
	g_assert_cmpfloat (visual->native.levels[0][peaks[1]], <, 0.2);
	g_assert_cmpfloat (visual->native.levels[1][peaks[0]], <, 0.2);
	visual_save_example (visual->frame, "player-stereo-spectrum.png");
	guint before = visual->rendered_frames;
	nemo_media_visualizer_set_preset (visual, 19);
	WAIT_UNTIL (visual->rendered_frames > before && !visual->rendering);
	g_assert_null (visual->render_error);
	g_assert_nonnull (visual->native.history);
	guint column = visual->native.history_write;
	g_assert_cmpuint (column, >, 0);
	guint32 *pixels = (guint32 *) cairo_image_surface_get_data (visual->native.history);
	for (guint channel = 0; channel < 2; channel++)
		g_assert_cmphex (pixels[(channel * SPECTRUM_BANDS + SPECTRUM_BANDS - 1 - peaks[channel]) *
			HISTORY_COLUMNS + column - 1], !=, 0xff000000);
	before = visual->rendered_frames;
	nemo_media_visualizer_set_playing (visual, TRUE);
	WAIT_UNTIL (visual->rendered_frames > before + 3);
	nemo_media_visualizer_set_playing (visual, FALSE);
	WAIT_UNTIL (!visual->rendering);
	g_assert_cmpuint (visual->native.history_write, ==, column);
	g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
	before = visual->rendered_frames;
	nemo_media_visualizer_set_playing (visual, TRUE);
	WAIT_UNTIL (visual->rendered_frames > before + 8);
	nemo_media_visualizer_set_playing (visual, FALSE);
	WAIT_UNTIL (!visual->rendering);
	g_assert_cmpuint (visual->native.history_write, >, column);
	visual_save_example (visual->frame, "player-spectrogram.png");
	before = visual->rendered_frames;
	nemo_media_visualizer_set_preset (visual, 20);
	WAIT_UNTIL (visual->rendered_frames > before && !visual->rendering);
	cairo_surface_t *first = cairo_surface_reference (visual->frame);
	before = visual->rendered_frames;
	nemo_media_visualizer_set_playing (visual, TRUE);
	WAIT_UNTIL (visual->rendered_frames > before + 6);
	nemo_media_visualizer_set_playing (visual, FALSE);
	WAIT_UNTIL (!visual->rendering);
	g_assert_cmpfloat (visual_frame_difference (first, visual->frame), >, 0.1);
	cairo_surface_destroy (first);
	visual_save_example (visual->frame, "player-digital-rain.png");
	gst_element_set_state (pipeline, GST_STATE_NULL);
	iterate_for (50);
	nemo_media_visualizer_reset (visual);
	before = visual->rendered_frames;
	nemo_media_visualizer_set_preset (visual, 19);
	WAIT_UNTIL (visual->rendered_frames > before && !visual->rendering);
	for (guint channel = 0; channel < 2; channel++)
		for (guint band = 0; band < SPECTRUM_BANDS; band++)
			g_assert_cmpfloat (visual->native.levels[channel][band], ==, 0);
	g_source_remove (watch);
	gtk_widget_destroy (window);
	gst_object_unref (pipeline);
	gst_object_unref (filter);
}

static void
test_player_projectm_visuals (void)
{
	GtkWidget *window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
	NemoMediaVisualizer *visual = NEMO_MEDIA_VISUALIZER (nemo_media_visualizer_new ());
	nemo_media_visualizer_set_preset (visual, 6);
	gtk_container_add (GTK_CONTAINER (window), GTK_WIDGET (visual));
	gtk_window_set_default_size (GTK_WINDOW (window), 960, 540);
	gtk_widget_show_all (window);
	g_object_set (gtk_widget_get_settings (GTK_WIDGET (visual)), "gtk-enable-animations", TRUE, NULL);
	GError *error = NULL;
	GstElement *pipeline = gst_pipeline_new (NULL);
	GstElement *source = gst_element_factory_make ("audiotestsrc", NULL);
	GstElement *capsfilter = gst_element_factory_make ("capsfilter", NULL);
	GstElement *convert = gst_element_factory_make ("audioconvert", NULL);
	GstElement *filter = nemo_media_audio_filter_new (&error);
	GstElement *sink = gst_element_factory_make ("fakesink", NULL);
	g_assert_no_error (error);
	nemo_media_audio_set_visuals (filter, TRUE);
	g_object_set (source, "is-live", TRUE, "freq", 70.0, "volume", 0.8,
		"samplesperbuffer", 128, NULL);
	GstCaps *audio_caps = gst_caps_new_simple ("audio/x-raw", "rate", G_TYPE_INT, 192000, NULL);
	g_object_set (capsfilter, "caps", audio_caps, NULL);
	gst_caps_unref (audio_caps);
	g_object_set (sink, "sync", TRUE, NULL);
	gst_bin_add_many (GST_BIN (pipeline), source, capsfilter, convert, filter, sink, NULL);
	g_assert_true (gst_element_link_many (source, capsfilter, convert, filter, sink, NULL));
	GstBus *bus = gst_element_get_bus (pipeline);
	guint watch = gst_bus_add_watch (bus, visual_test_bus, visual);
	gst_object_unref (bus);
	g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
	nemo_media_visualizer_set_playing (visual, TRUE);
	WAIT_UNTIL (visual->last_pcm > 0);
	g_object_set (source, "freq", 1000.0, NULL);
	iterate_for (150);
	guint crossings = 0;
	for (guint i = 1; i < PCM_FRAMES; i++)
		if (visual->pcm[(i - 1) * 2] <= 0 && visual->pcm[i * 2] > 0)
			crossings++;
	g_assert_cmpuint (crossings, >=, 10);
	g_assert_cmpuint (crossings, <=, 13);
#ifdef HAVE_PROJECTM
	WAIT_UNTIL (visual->rendered_frames >= 24 || visual->render_error != NULL);
	g_assert_null (visual->render_error);
	g_assert_nonnull (visual->frame);
	cairo_surface_t *first = cairo_surface_reference (visual->frame);
	visual_save_example (first, "projectm-flow.png");
	guint before = visual->rendered_frames;
	nemo_media_visualizer_next (visual);
	g_assert_cmpuint (visual->preset, ==, 7);
	/* Wait out the four-second blend without assuming a GPU frame rate. */
	iterate_for (5000);
	before = visual->rendered_frames;
	WAIT_UNTIL (visual->rendered_frames > before + 2 || visual->render_error != NULL);
	g_assert_null (visual->render_error);
	g_assert_cmpfloat (visual_frame_difference (first, visual->frame), >, 3);
	visual_save_example (visual->frame, "projectm-lattice.png");
	cairo_surface_destroy (first);
	nemo_media_visualizer_set_preset (visual, -1);
	visual->preset_time = 29.99;
	before = visual->preset;
	WAIT_UNTIL (visual->preset != before);
#else
	WAIT_UNTIL (visual->render_error != NULL);
	g_assert_null (visual->frame);
#endif
	nemo_media_visualizer_set_playing (visual, FALSE);
	WAIT_UNTIL (!visual->rendering);
#ifdef HAVE_PROJECTM
	projectm_set_soft_cut_duration (visual->gpu.engine, 0);
	for (guint preset = 0; preset < nemo_media_visualizer_get_n_presets (); preset++) {
		VisualFrame request = { .preset = preset };
		memcpy (request.pcm, visual->pcm, sizeof request.pcm);
		GTask *task = g_task_new (visual, NULL, NULL, NULL);
		visual_render_worker (task, visual, &request, NULL);
		GError *render_error = NULL;
		cairo_surface_t *frame = g_task_propagate_pointer (task, &render_error);
		g_assert_no_error (render_error);
		g_assert_nonnull (frame);
		cairo_surface_destroy (frame);
		g_object_unref (task);
		if (visual_presets[preset].resource != NULL) {
			g_test_message ("Checking actual warp/comp shaders: %s", visual_presets[preset].name);
			g_autofree char *data = visual_preset (preset, &render_error);
			g_assert_no_error (render_error);
			visual_assert_shader (visual, data, "warp_");
			visual_assert_shader (visual, data, "comp_");
		}
	}
	cairo_surface_t *black_test = visual_render_test_preset (visual,
		"[preset00]\nMILKDROP_PRESET_VERSION=201\nPSVERSION_COMP=2\n"
		"fGammaAdj=1\nfWaveAlpha=0\nfVideoEchoAlpha=0\n"
		"comp_1=`shader_body { ret = uv.x < 0.5 ? float3(0.03,0.03,0.03) : float3(1,1,1); }\n");
	guint32 *black_pixels = (guint32 *) cairo_image_surface_get_data (black_test);
	g_assert_cmphex (black_pixels[(VISUAL_HEIGHT / 2) * VISUAL_WIDTH + VISUAL_WIDTH / 4], ==, 0xff000000);
	g_assert_cmphex (black_pixels[(VISUAL_HEIGHT / 2) * VISUAL_WIDTH + 3 * VISUAL_WIDTH / 4], ==, 0xffffffff);
	cairo_surface_destroy (black_test);
	projectm_set_soft_cut_duration (visual->gpu.engine, 4);
#endif
	g_assert_cmpuint (visual->tick, ==, 0);
	guint count = visual->rendered_frames;
	iterate_for (150);
	g_assert_cmpuint (visual->rendered_frames, ==, count);
	g_object_set (gtk_widget_get_settings (GTK_WIDGET (visual)), "gtk-enable-animations", FALSE, NULL);
	nemo_media_visualizer_set_playing (visual, TRUE);
	g_assert_cmpuint (visual->tick, ==, 0);
	iterate_for (150);
	g_assert_cmpuint (visual->rendered_frames, ==, count);
	g_object_set (gtk_widget_get_settings (GTK_WIDGET (visual)), "gtk-enable-animations", TRUE, NULL);
#ifdef HAVE_PROJECTM
	g_assert_cmpuint (visual->tick, >, 0);
#endif
	gtk_widget_hide (GTK_WIDGET (visual));
	g_assert_cmpuint (visual->tick, ==, 0);
	WAIT_UNTIL (!visual->rendering);
	gtk_widget_show (GTK_WIDGET (visual));
#ifdef HAVE_PROJECTM
	WAIT_UNTIL (visual->rendering);
#endif
	gpointer weak = visual;
	g_object_add_weak_pointer (G_OBJECT (visual), &weak);
	g_source_remove (watch);
	gtk_widget_destroy (window);
	WAIT_UNTIL (weak == NULL);
	gst_element_set_state (pipeline, GST_STATE_NULL);
	gst_object_unref (pipeline);
	gst_object_unref (filter);
}

static void
test_player_preferences_restart (void)
{
	const char *stage = g_getenv ("NEMO_TEST_PLAYER_PREFERENCES_STAGE");
	if (stage == NULL) {
		const char *choices[] = { "stereo-spectrum", "automatic", "off",
#ifdef HAVE_PROJECTM
			"stellar-voyage", "earthflight",
#endif
		};
		for (guint choice = 0; choice < G_N_ELEMENTS (choices); choice++)
			for (guint step = 0; step < 2; step++) {
				GSubprocessLauncher *launcher = g_subprocess_launcher_new (
					G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
				g_subprocess_launcher_setenv (launcher, "NEMO_TEST_PLAYER_PREFERENCES_STAGE",
					step == 0 ? "write" : "read", TRUE);
				g_subprocess_launcher_setenv (launcher, "NEMO_TEST_PLAYER_PREFERENCES_VISUAL", choices[choice], TRUE);
				GError *error = NULL;
				GSubprocess *child = g_subprocess_launcher_spawn (launcher, &error, test_program,
					"-p", "/preview/player/preferences-process-restart", NULL);
				g_assert_no_error (error);
				g_object_unref (launcher);
				g_autofree char *output = NULL;
				g_autofree char *diagnostic = NULL;
				g_assert_true (g_subprocess_communicate_utf8 (child, NULL, NULL, &output, &diagnostic, &error));
				g_assert_no_error (error);
				if (!g_subprocess_get_successful (child))
					g_error ("Player preference %s/%s (%s %d): %s\n%s", choices[choice],
						step == 0 ? "write" : "read",
						g_subprocess_get_if_signaled (child) ? "signal" : "exit",
						g_subprocess_get_if_signaled (child) ? g_subprocess_get_term_sig (child) :
							g_subprocess_get_exit_status (child), output, diagnostic);
				g_object_unref (child);
			}
		return;
	}
	g_autofree char *directory = g_dir_make_tmp ("nemo-player-preferences-XXXXXX", NULL);
	GFile *file = player_track_fixture (directory, "preferences.wav");
	NemoQuickPreview *player = g_object_ref_sink (nemo_quick_preview_new_player ());
	const char *choice = g_getenv ("NEMO_TEST_PLAYER_PREFERENCES_VISUAL");
	if (g_str_equal (stage, "read")) {
		g_assert_cmpfloat_with_epsilon (gtk_range_get_value (GTK_RANGE (player->volume_scale)), 23, 0.0001);
		g_assert_cmpstr (gtk_combo_box_get_active_id (GTK_COMBO_BOX (player->visuals_combo)), ==, choice);
		g_assert_true (player->video_muted);
		g_assert_true (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (player->normalization_button)));
	}
	nemo_quick_preview_show_file (player, file, NULL);
	WAIT_UNTIL (player->media_ready && player->video_playing);
	if (g_str_equal (stage, "write")) {
		gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (player->normalization_button), TRUE);
		gtk_range_set_value (GTK_RANGE (player->volume_scale), 23);
		if (!player->video_muted)
			mute_clicked_cb (GTK_BUTTON (player->mute_btn), player);
		g_assert_true (gtk_combo_box_set_active_id (GTK_COMBO_BOX (player->visuals_combo), choice));
	} else {
		double volume;
		gboolean muted;
		g_object_get (player->pipeline, "volume", &volume, "mute", &muted, NULL);
		g_assert_cmpfloat_with_epsilon (volume, 0.23, 0.0001);
		g_assert_true (muted);
		NemoMediaVisualizer *visual = NEMO_MEDIA_VISUALIZER (player->visualizer);
		if (!g_str_equal (choice, "off") && !g_str_equal (choice, "automatic")) {
			WAIT_UNTIL (visual->frame != NULL || visual->render_error != NULL);
			g_assert_null (visual->render_error);
			g_assert_false (visual->automatic);
			g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (player->player_display)), ==, "visualizer");
		} else if (g_str_equal (choice, "automatic")) {
			g_assert_true (visual->automatic);
		} else {
			g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (player->player_display)), ==, "audio");
			g_assert_cmpuint (visual->tick, ==, 0);
		}
		NemoQuickPreview *other = g_object_ref_sink (nemo_quick_preview_new_player ());
		gtk_range_set_value (GTK_RANGE (other->volume_scale), 41);
		gtk_combo_box_set_active_id (GTK_COMBO_BOX (other->visuals_combo), "off");
		gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (other->normalization_button), FALSE);
		g_assert_true (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (player->normalization_button)));
		g_assert_cmpfloat_with_epsilon (player->player_volume, 0.23, 0.0001);
		g_assert_cmpstr (gtk_combo_box_get_active_id (GTK_COMBO_BOX (player->visuals_combo)), ==, choice);
		gtk_widget_destroy (GTK_WIDGET (other));
		g_object_unref (other);
	}
	gpointer weak = player;
	gpointer weak_visual = player->visualizer;
	g_object_add_weak_pointer (G_OBJECT (player), &weak);
	g_object_add_weak_pointer (G_OBJECT (player->visualizer), &weak_visual);
	gtk_widget_destroy (GTK_WIDGET (player));
	g_object_unref (player);
	WAIT_UNTIL (weak == NULL && weak_visual == NULL);
	remove_fixture (file);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
}

typedef struct {
	NemoMediaVisualizer *visual;
	gboolean explicit_quit;
} VisualizerExitTest;

static void
visualizer_finalized_on_main (gpointer data, GObject *object)
{
	g_assert_true (g_thread_self () == main_thread);
}

static void
visualizer_exit_activate (GtkApplication *application, gpointer data)
{
	VisualizerExitTest *test = data;
	GtkWidget *window = gtk_application_window_new (application);
	test->visual = NEMO_MEDIA_VISUALIZER (nemo_media_visualizer_new ());
	g_object_add_weak_pointer (G_OBJECT (test->visual), (gpointer *) &test->visual);
	g_object_weak_ref (G_OBJECT (test->visual), visualizer_finalized_on_main, NULL);
#ifndef HAVE_PROJECTM
	nemo_media_visualizer_set_preset (test->visual, 18);
#endif
	gtk_container_add (GTK_CONTAINER (window), GTK_WIDGET (test->visual));
	gtk_widget_show_all (window);
	WAIT_UNTIL (visualizer_is_visible (test->visual));
	visual_request_frame (test->visual);
	g_assert_true (test->visual->rendering);
	gtk_window_close (GTK_WINDOW (window));
	if (test->explicit_quit)
		g_application_quit (G_APPLICATION (application));
}

static void
test_visualizer_application_exit (gconstpointer data)
{
	if (!g_test_subprocess ()) {
		g_test_trap_subprocess (NULL, 15 * G_USEC_PER_SEC, 0);
		g_test_trap_assert_passed ();
		return;
	}
	GtkApplication *application = gtk_application_new (
		"org.Nemo.VisualizerExitTest", G_APPLICATION_NON_UNIQUE);
	VisualizerExitTest test = { .explicit_quit = GPOINTER_TO_INT (data) };
	g_signal_connect (application, "activate", G_CALLBACK (visualizer_exit_activate), &test);
	char *argv[] = { "nemo-visualizer-exit", NULL };
	g_assert_cmpint (g_application_run (G_APPLICATION (application), 1, argv), ==, 0);
	if (test.explicit_quit) {
		g_assert_null (visual_pool);
		WAIT_UNTIL (test.visual == NULL);
	} else {
		g_assert_null (test.visual);
	}
	g_object_unref (application);
}

static void
assert_no_fluid_decoder (GstElement *pipeline, GstElement *element, gpointer unused)
{
	GstElementFactory *factory = gst_element_get_factory (element);
	if (factory != NULL)
		g_assert_cmpstr (gst_plugin_feature_get_name (GST_PLUGIN_FEATURE (factory)), !=, "fluiddec");
}

static void
complete_midi_loudness (GObject *source, GAsyncResult *result, gpointer data)
{
	g_autoptr (GError) error = NULL;
	g_autofree NemoMediaLoudness *measurement = nemo_media_loudness_finish (result, &error);
	g_assert_true (measurement != NULL || error != NULL);
	*(gboolean *) data = TRUE;
}

static void
test_midi_decoder_safety (void)
{
	if (!g_test_subprocess ()) {
		g_test_trap_subprocess (NULL, 20 * G_USEC_PER_SEC, 0);
		g_test_trap_assert_passed ();
		return;
	}
	g_autofree char *path = preview_midi_fixture ();
	const char *input = g_getenv ("NEMO_TEST_MIDI_FILE");
	GFile *file = g_file_new_for_path (input != NULL ? input : path);
	gboolean loudness_done = FALSE;
	nemo_media_loudness_analyze_async (file, NULL, complete_midi_loudness, &loudness_done);
	NemoQuickPreview *previews[3];
	for (guint i = 0; i < G_N_ELEMENTS (previews); i++) {
		previews[i] = g_object_ref_sink (i == 0 ?
			g_object_new (NEMO_TYPE_QUICK_PREVIEW, NULL) : nemo_quick_preview_new_player ());
		preview_show_media (previews[i], file, TRUE);
		g_assert_nonnull (previews[i]->pipeline);
		g_signal_connect (previews[i]->pipeline, "element-setup",
				  G_CALLBACK (assert_no_fluid_decoder), NULL);
	}
	for (guint i = 0; i < G_N_ELEMENTS (previews); i++) {
		WAIT_UNTIL (previews[i]->media_ready || previews[i]->pipeline == NULL);
		if (previews[i]->pipeline == NULL) {
			g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (previews[i]->stack)), ==, "status");
			g_assert_cmpuint (strlen (gtk_label_get_text (GTK_LABEL (previews[i]->status_label))), >, 0);
		}
		gtk_widget_destroy (GTK_WIDGET (previews[i]));
		g_object_unref (previews[i]);
	}
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	WAIT_UNTIL (loudness_done);
	g_object_unref (file);
	g_assert_cmpint (g_unlink (path), ==, 0);
}

static void
test_player_error_recovery (void)
{
	g_autofree char *directory = g_dir_make_tmp ("nemo-player-errors-XXXXXX", NULL);
	GFile *valid = player_track_fixture (directory, "a.wav");
	g_autofree char *broken_path = g_build_filename (directory, "broken.wav", NULL);
	g_assert_true (g_file_set_contents (broken_path, "not audio", -1, NULL));
	GFile *broken = g_file_new_for_path (broken_path);
	NemoQuickPreview *player = g_object_ref_sink (nemo_quick_preview_new_player ());
	nemo_quick_preview_show_file (player, broken, NULL);
	WAIT_UNTIL (player->mode == PREVIEW_MEDIA && player->pipeline == NULL &&
		    player->dir_files != NULL && player->playlist_fill_id == 0);
	g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (player->stack)), ==, "status");
	gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (player->playlist_button), TRUE);
	WAIT_UNTIL (gtk_widget_get_mapped (player->playlist_view));
	GtkTreePath *path = gtk_tree_path_new_from_indices (0, -1);
	player_row_activated (GTK_TREE_VIEW (player->playlist_view), path, NULL, player);
	gtk_tree_path_free (path);
	WAIT_UNTIL (player->media_ready && player->video_playing);
	g_assert_true (g_file_equal (player->current_file, valid));
	g_autofree char *encoded = preview_media_fixture (0, 0);
	g_autofree char *webm_path = g_build_filename (directory, "audio-only.webm", NULL);
	g_assert_cmpint (g_rename (encoded, webm_path), ==, 0);
	GFile *webm = g_file_new_for_path (webm_path);
	nemo_quick_preview_show_file (player, webm, NULL);
	WAIT_UNTIL (player->media_ready);
	g_assert_true (player->media_is_audio);
	g_assert_nonnull (player->pipeline);
	g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (player->player_display)), ==, "audio");
	gtk_widget_destroy (GTK_WIDGET (player));
	g_object_unref (player);
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	remove_fixture (valid);
	remove_fixture (broken);
	remove_fixture (webm);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
}

typedef struct {
	GtkApplication *application;
	GFile *file;
	GtkWidget *browsers[2];
	NemoQuickPreview *players[3];
	guint stage;
	gboolean finished;
} PlayerApplicationTest;

static gboolean
player_application_close_windows (gpointer data)
{
	PlayerApplicationTest *test = data;
	NemoQuickPreview *first = test->players[0];
	NemoQuickPreview *extra = test->players[1];
	NemoQuickPreview *second = test->players[2];

	if (test->stage == 0) {
		for (guint i = 0; i < G_N_ELEMENTS (test->players); i++) {
			if (!test->players[i]->media_ready)
				return G_SOURCE_CONTINUE;
			g_assert_true (test->players[i]->video_playing);
		}
		gtk_window_close (GTK_WINDOW (test->browsers[0]));
		test->stage++;
	} else if (test->stage == 1) {
		if (!first->destroyed || !extra->destroyed)
			return G_SOURCE_CONTINUE;
		g_assert_null (first->player_application);
		g_assert_null (extra->player_application);
		g_assert_null (first->pipeline);
		g_assert_null (extra->pipeline);
		g_assert_cmpuint (g_list_length (gtk_application_get_windows (test->application)), ==, 1);
		g_assert_true (gtk_widget_get_mapped (test->browsers[1]));
		g_assert_true (second->video_playing);
		g_assert_true (second->player_application == G_APPLICATION (test->application));
		/* A separate operation must survive closing the final player. */
		g_application_hold (G_APPLICATION (test->application));
		gtk_window_close (GTK_WINDOW (second));
		test->stage++;
	} else if (test->stage == 2) {
		if (!second->destroyed)
			return G_SOURCE_CONTINUE;
		g_assert_null (second->player_application);
		gtk_window_close (GTK_WINDOW (test->browsers[1]));
		test->stage++;
	} else {
		if (gtk_application_get_windows (test->application) != NULL)
			return G_SOURCE_CONTINUE;
		test->finished = TRUE;
		g_application_release (G_APPLICATION (test->application));
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

static void
player_application_activate (GtkApplication *application, gpointer data)
{
	PlayerApplicationTest *test = data;
	for (guint i = 0; i < G_N_ELEMENTS (test->browsers); i++) {
		test->browsers[i] = gtk_application_window_new (application);
		gtk_widget_show (test->browsers[i]);
	}
	for (guint i = 0; i < G_N_ELEMENTS (test->players); i++) {
		test->players[i] = g_object_ref_sink (nemo_quick_preview_new_player ());
		GtkWindow *parent = GTK_WINDOW (test->browsers[i < 2 ? 0 : 1]);
		nemo_quick_preview_show_file (test->players[i], test->file, parent);
	}
	g_assert_cmpuint (g_list_length (gtk_application_get_windows (application)), ==, 2);
	g_timeout_add (10, player_application_close_windows, test);
}

static void
test_player_application_lifetime (void)
{
	if (!g_test_subprocess ()) {
		g_test_trap_subprocess (NULL, 15 * G_USEC_PER_SEC, 0);
		g_test_trap_assert_passed ();
		return;
	}

	g_autofree char *directory = g_dir_make_tmp ("nemo-player-application-XXXXXX", NULL);
	PlayerApplicationTest test = { 0 };
	test.application = gtk_application_new ("org.Nemo.PlayerLifetimeTest", G_APPLICATION_NON_UNIQUE);
	test.file = player_track_fixture (directory, "track.wav");
	g_signal_connect (test.application, "activate", G_CALLBACK (player_application_activate), &test);
	char *argv[] = { "nemo-player-lifetime", NULL };
	g_assert_cmpint (g_application_run (G_APPLICATION (test.application), 1, argv), ==, 0);
	g_assert_true (test.finished);
	for (guint i = 0; i < G_N_ELEMENTS (test.players); i++) {
		g_assert_true (test.players[i]->destroyed);
		gtk_widget_destroy (GTK_WIDGET (test.players[i]));
		g_object_unref (test.players[i]);
	}
	g_object_unref (test.application);
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	remove_fixture (test.file);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
}

static void
test_player_independent_windows (void)
{
	g_autofree char *directory = g_dir_make_tmp ("nemo-player-windows-XXXXXX", NULL);
	GFile *file = player_track_fixture (directory, "track.wav");
	NemoQuickPreview *players[6];
	for (guint i = 0; i < G_N_ELEMENTS (players); i++) {
		players[i] = g_object_ref_sink (nemo_quick_preview_new_player ());
		nemo_quick_preview_show_file (players[i], file, NULL);
		WAIT_UNTIL (players[i]->media_ready && players[i]->video_playing);
	}
	double initial_volume = players[1]->player_volume;
	gtk_range_set_value (GTK_RANGE (players[0]->volume_scale), 18);
	for (guint i = 0; i < G_N_ELEMENTS (players); i++) {
		double volume;
		g_object_get (players[i]->pipeline, "volume", &volume, NULL);
		g_assert_cmpfloat_with_epsilon (volume, i == 0 ? 0.18 : initial_volume, 0.0001);
	}
	g_assert_cmpint (g_atomic_int_get (&media_pipeline_count), ==, G_N_ELEMENTS (players));
#ifdef HAVE_PROJECTM
	for (guint i = 0; i < 2; i++)
		gtk_combo_box_set_active (GTK_COMBO_BOX (players[i]->visuals_combo), 8);
	NemoMediaVisualizer *second_visual = NEMO_MEDIA_VISUALIZER (players[1]->visualizer);
	WAIT_UNTIL (NEMO_MEDIA_VISUALIZER (players[0]->visualizer)->frame != NULL &&
		second_visual->frame != NULL);
#endif
	for (guint i = 0; i < G_N_ELEMENTS (players); i++) {
		for (guint j = i + 1; j < G_N_ELEMENTS (players); j++) {
			g_assert_true (players[j]->video_playing);
			g_assert_nonnull (players[j]->pipeline);
			g_assert_true (players[i]->pipeline != players[j]->pipeline);
		}
		gtk_widget_destroy (GTK_WIDGET (players[i]));
		g_object_unref (players[i]);
#ifdef HAVE_PROJECTM
		if (i == 0) {
			guint before = second_visual->rendered_frames;
			WAIT_UNTIL (second_visual->rendered_frames > before);
			g_assert_null (second_visual->render_error);
		}
#endif
	}
	WAIT_UNTIL (g_atomic_int_get (&media_pipeline_count) == 0);
	g_assert_cmpint (g_atomic_int_get (&media_transition_count), ==, 0);
	remove_fixture (file);
	g_assert_cmpint (g_rmdir (directory), ==, 0);
}

static void
test_player_audio_effects (void)
{
	for (guint enabled = 0; enabled <= 1; enabled++) {
		GError *error = NULL;
		GstElement *pipeline = gst_pipeline_new (NULL);
		GstElement *source = gst_element_factory_make ("audiotestsrc", NULL);
		GstElement *capsfilter = gst_element_factory_make ("capsfilter", NULL);
		GstElement *filter = nemo_media_audio_filter_new (&error);
		GstElement *sink = gst_element_factory_make ("appsink", NULL);
		g_assert_no_error (error);
		g_assert_nonnull (filter);
		GstCaps *caps = gst_caps_from_string ("audio/x-raw,rate=48000,channels=2");
		g_object_set (capsfilter, "caps", caps, NULL);
		gst_caps_unref (caps);
		g_object_set (source, "num-buffers", 100, "samplesperbuffer", 480, NULL);
		gst_util_set_object_arg (G_OBJECT (source), "wave", "silence");
		nemo_media_audio_set_binaural (filter, enabled);
		gst_bin_add_many (GST_BIN (pipeline), source, capsfilter, filter, sink, NULL);
		g_assert_true (gst_element_link_many (source, capsfilter, filter, sink, NULL));
		g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
		GArray *samples = g_array_new (FALSE, FALSE, sizeof (float));
		for (;;) {
			GstSample *sample = gst_app_sink_try_pull_sample (GST_APP_SINK (sink), 5 * GST_SECOND);
			if (sample == NULL) {
				g_assert_true (gst_app_sink_is_eos (GST_APP_SINK (sink)));
				break;
			}
			GstMapInfo map;
			g_assert_true (gst_buffer_map (gst_sample_get_buffer (sample), &map, GST_MAP_READ));
			g_array_append_vals (samples, map.data, map.size / sizeof (float));
			gst_buffer_unmap (gst_sample_get_buffer (sample), &map);
			gst_sample_unref (sample);
		}
		g_assert_cmpuint (samples->len, ==, 96000);
		guint crossings[2] = { 0, 0 };
		double squares[2] = { 0, 0 };
		for (guint i = 48000; i < samples->len; i++) {
			float value = g_array_index (samples, float, i);
			g_assert_true (isfinite (value));
			g_assert_cmpfloat (fabs (value), <=, 1);
			squares[i % 2] += value * value;
			if (value > 0 && g_array_index (samples, float, i - 2) <= 0)
				crossings[i % 2]++;
		}
		for (guint channel = 0; channel < 2; channel++) {
			double rms = sqrt (squares[channel] / 24000);
			if (enabled) {
				g_assert_cmpfloat (rms, >, 0.0069);
				g_assert_cmpfloat (rms, <, 0.0072);
				g_assert_cmpint (abs ((gint) crossings[channel] * 2 - (channel == 0 ? 200 : 240)), <=, 2);
			} else
				g_assert_cmpfloat (rms, ==, 0);
		}
		g_array_unref (samples);
		gst_element_set_state (pipeline, GST_STATE_NULL);
		gst_object_unref (pipeline);
		gst_object_unref (filter);
	}
}
#include "test-media-loudness.h"
#endif

int
main (int argc, char **argv)
{
	if (g_strcmp0 (g_getenv ("NEMO_TEST_ISOLATED"), "1") != 0) {
		g_printerr ("Run this test through test/run-isolated-regression.py\n");
		return 77;
	}
	g_setenv ("GDK_BACKEND", "x11", TRUE);
	g_unsetenv ("WAYLAND_DISPLAY");
	g_unsetenv ("AT_SPI_BUS_ADDRESS");
	g_unsetenv ("DBUS_STARTER_ADDRESS");
	g_setenv ("GIO_USE_VFS", "local", TRUE);
	g_setenv ("GSETTINGS_BACKEND",
		g_getenv ("NEMO_TEST_PLAYER_PREFERENCES_STAGE") != NULL ? "keyfile" : "memory", TRUE);
	g_setenv ("NO_AT_BRIDGE", "1", TRUE);
	test_program = argv[0];
	gtk_test_init (&argc, &argv, NULL);
	g_assert_cmpstr (gdk_display_get_name (gdk_display_get_default ()), ==, g_getenv ("DISPLAY"));
	g_test_message ("GTK display: %s", gdk_display_get_name (gdk_display_get_default ()));
#ifdef HAVE_GSTREAMER
	g_test_add_func ("/preview/player/transport-speed-playlist-delete", test_player_transport);
	g_test_add_func ("/preview/player/video-loops-audio-advances", test_player_video_loop);
	g_test_add_func ("/preview/player/playlist-follows-playing-track", test_player_playlist_follows_track);
	g_test_add_func ("/preview/player/stereo-tones-default-off", test_player_audio_effects);
	g_test_add_func ("/preview/player/loudness/cache-playback-volume", test_player_loudness_cache_and_playback);
	g_test_add_func ("/preview/player/loudness/peak-silence-invalidation", test_player_loudness_peak_silence_invalidation);
	g_test_add_func ("/preview/player/loudness/errors-cancel-close", test_player_loudness_errors_and_close);
	g_test_add_func ("/preview/player/loudness/short-peak-corrupt-cache", test_player_loudness_short_peak_and_corrupt_cache);
	g_test_add_data_func ("/preview/player/loudness/application-hold",
		GINT_TO_POINTER (FALSE), test_player_loudness_application_lifetime);
	g_test_add_data_func ("/preview/player/loudness/application-explicit-quit",
		GINT_TO_POINTER (TRUE), test_player_loudness_application_lifetime);
	g_test_add_func ("/preview/player/preserve-voice-pitch-2x-3x", test_player_voice_pitch);
	g_test_add_func ("/preview/player/projectm-audio-lifecycle", test_player_projectm_visuals);
#ifdef HAVE_PROJECTM
	g_test_add_func ("/preview/player/projectm-music-driven-accents", test_player_projectm_music_accents);
#endif
	g_test_add_func ("/preview/player/stereo-spectrum-spectrogram-rain", test_player_native_visuals);
	g_test_add_func ("/preview/player/preferences-process-restart", test_player_preferences_restart);
	g_test_add_func ("/preview/player/codec-error-recovery-audio-webm", test_player_error_recovery);
	g_test_add_func ("/preview/player/midi-decoder-safety", test_midi_decoder_safety);
	g_test_add_data_func ("/preview/player/visualization-process-exit",
		GINT_TO_POINTER (FALSE), test_visualizer_application_exit);
	g_test_add_data_func ("/preview/player/visualization-explicit-quit",
		GINT_TO_POINTER (TRUE), test_visualizer_application_exit);
	g_test_add_func ("/preview/player/six-independent-windows", test_player_independent_windows);
	g_test_add_func ("/preview/player/application-lifetime", test_player_application_lifetime);
	gst_init (&argc, &argv);
#endif
	main_thread = g_thread_self ();
	guint tick = g_timeout_add (10, heartbeat, NULL);
	g_test_add_func ("/preview/image/switch-destroy-delayed-open", test_image_switch_and_destroy);
	g_test_add_func ("/preview/image/error-raw-worker", test_image_error_and_raw_worker);
	g_test_add_func ("/preview/image/rapid-selection-worker-bound", test_rapid_selection_worker_bound);
	g_test_add_func ("/preview/image/worker-creation-failure", test_worker_creation_failure);
	g_test_add_func ("/preview/quick/metadata-navigation-races", test_quick_navigation_races);
	g_test_add_func ("/preview/quick/delete-navigation-cancel-failure", test_quick_delete);
	g_test_add_func ("/preview/quick/delete-stale-destroy", test_quick_delete_stale);
	g_test_add_func ("/preview/quick/delete-real-trash", test_quick_delete_real_trash);
	g_test_add_func ("/preview/quick/navigation-only-parent", test_parent_entry);
	g_test_add_func ("/preview/quick/optional-hidden-attribute", test_optional_hidden_attribute);
	g_test_add_func ("/preview/quick/optional-file-information", test_optional_file_information);
	g_test_add_func ("/preview/quick/filename-image-information", test_quick_image_information);
	g_test_add_func ("/preview/quick/text-search-hex-folder", test_quick_text_search_and_modes);
	g_test_add_func ("/preview/quick/page-and-file-shortcuts", test_quick_page_keys);
#ifdef HAVE_DOCUMENT_PREVIEW
	g_test_add_func ("/preview/quick/rich-document", test_quick_rich_document);
#endif
#ifdef HAVE_GSTREAMER
	g_test_add_func ("/preview/media/bounded-delayed-stop", test_bounded_media_stop);
	g_test_add_func ("/preview/media/quick-close-loading", test_quick_close_while_media_loading);
	g_test_add_func ("/preview/media/start-error", test_media_start_error);
	g_test_add_func ("/preview/media/push-failure", test_media_push_failure);
	g_test_add_func ("/preview/media/frame-lifetime", test_media_frame_lifetime);
	g_test_add_func ("/preview/media/long-4k-webm", test_media_long_webm);
	g_test_add_func ("/preview/media/missing-video-decoder", test_media_missing_video);
	g_test_add_func ("/preview/media/loading-timeout", test_media_loading_timeout);
	g_test_add_func ("/preview/media/audio-only", test_media_audio_only);
	g_test_add_data_func ("/preview/media/resume-video", GINT_TO_POINTER (FALSE), test_media_resume);
	g_test_add_data_func ("/preview/media/resume-audio", GINT_TO_POINTER (TRUE), test_media_resume);
	g_test_add_func ("/preview/media/fullscreen-hover-controls", test_media_fullscreen_controls);
	g_test_add_func ("/preview/media/transport-theme", test_media_transport_theme);
	g_test_add_func ("/preview/media/fractional-frame-number", test_media_fractional_frame_number);
	g_test_add_func ("/preview/media/frame-metadata", test_media_frame_metadata);
	g_test_add_func ("/preview/media/scaled-aspect-ratio", test_media_aspect_ratio);
	g_test_add_func ("/preview/media/optional-decoders", test_media_optional_decoders);
#endif
	int result = g_test_run ();
#ifdef HAVE_GSTREAMER
	/* Widget-only tests have no GApplication shutdown signal. */
	visual_application_shutdown (NULL, NULL);
	nemo_media_loudness_shutdown ();
#endif
	g_source_remove (tick);
	return result;
}
