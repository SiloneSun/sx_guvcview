/******************************************************************************#
#           guvcview              http://guvcview.sourceforge.net              #
*******************************************************************************/

#include <assert.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "gview.h"
#include "gui_gtk3.h"
#include "gui_gtk3_startup.h"

typedef struct _startup_dialog_data_t {
  v4l2_dev_t *vd;
  config_t *config;
  GtkWidget *device;
  GtkWidget *mode;
  GtkWidget *format;
  GtkWidget *resolution;
  GtkWidget *fps;
  GtkWidget *stress_count;
  GtkWidget *stress_open_seconds;
  GtkWidget *stress_close_seconds;
  GtkWidget *stress_pull;
  GtkWidget *stress_select;
  char **device_paths;
  int *format_indices;
  int *resolution_indices;
  startup_stress_case_t *stress_cases;
  int *stress_case_selected;
  int device_count;
  int format_count;
  int resolution_count;
  int stress_case_count;
} startup_dialog_data_t;

static int get_selected_format_index(startup_dialog_data_t *data) {
  const int combo_index = gtk_combo_box_get_active(GTK_COMBO_BOX(data->format));
  if (combo_index < 0 || combo_index >= data->format_count)
    return -1;
  return data->format_indices[combo_index];
}

static int get_selected_resolution_index(startup_dialog_data_t *data) {
  const int combo_index =
      gtk_combo_box_get_active(GTK_COMBO_BOX(data->resolution));
  if (combo_index < 0 || combo_index >= data->resolution_count)
    return -1;
  return data->resolution_indices[combo_index];
}

static int get_selected_device_index(startup_dialog_data_t *data) {
  const int combo_index = gtk_combo_box_get_active(GTK_COMBO_BOX(data->device));
  if (combo_index < 0 || combo_index >= data->device_count)
    return -1;
  return combo_index;
}

static int is_capture_device(const char *path, char *label, size_t label_size) {
  struct v4l2_capability cap;
  memset(&cap, 0, sizeof(cap));

  const int fd = open(path, O_RDWR | O_NONBLOCK, 0);
  if (fd < 0)
    return 0;

  const int ret = ioctl(fd, VIDIOC_QUERYCAP, &cap);
  close(fd);
  if (ret < 0)
    return 0;

  uint32_t caps = cap.capabilities;
  if (cap.capabilities & V4L2_CAP_DEVICE_CAPS)
    caps = cap.device_caps;

  if (!(caps & V4L2_CAP_VIDEO_CAPTURE) || !(caps & V4L2_CAP_STREAMING))
    return 0;

  snprintf(label, label_size, "%s (%s)", cap.card, path);
  return 1;
}

static void clear_probe_device(startup_dialog_data_t *data) {
  if (data->vd) {
    v4l2core_close_dev(data->vd);
    data->vd = NULL;
  }
}

static void clear_format_state(startup_dialog_data_t *data) {
  GtkListStore *format_store =
      GTK_LIST_STORE(gtk_combo_box_get_model(GTK_COMBO_BOX(data->format)));
  GtkListStore *resolution_store = GTK_LIST_STORE(
      gtk_combo_box_get_model(GTK_COMBO_BOX(data->resolution)));
  GtkListStore *fps_store =
      GTK_LIST_STORE(gtk_combo_box_get_model(GTK_COMBO_BOX(data->fps)));

  gtk_list_store_clear(format_store);
  gtk_list_store_clear(resolution_store);
  gtk_list_store_clear(fps_store);

  free(data->format_indices);
  free(data->resolution_indices);
  free(data->stress_cases);
  free(data->stress_case_selected);
  data->format_indices = NULL;
  data->resolution_indices = NULL;
  data->stress_cases = NULL;
  data->stress_case_selected = NULL;
  data->format_count = 0;
  data->resolution_count = 0;
  data->stress_case_count = 0;
}

static int rebuild_stress_cases(startup_dialog_data_t *data) {
  if (!data->vd)
    return -1;

  free(data->stress_cases);
  free(data->stress_case_selected);
  data->stress_cases = NULL;
  data->stress_case_selected = NULL;
  data->stress_case_count = 0;

  const int number_formats = v4l2core_get_number_formats(data->vd);
  v4l2_stream_formats_t *formats = v4l2core_get_formats_list(data->vd);
  int case_count = 0;

  for (int i = 0; i < number_formats; ++i) {
    for (int j = 0; j < formats[i].numb_res; ++j) {
      v4l2_stream_cap_t *cap = &formats[i].list_stream_cap[j];
      if (cap->width > 0 && cap->height > 0)
        case_count++;
    }
  }

  if (case_count <= 0)
    return -1;

  data->stress_cases = calloc(case_count, sizeof(startup_stress_case_t));
  data->stress_case_selected = calloc(case_count, sizeof(int));
  if (!data->stress_cases || !data->stress_case_selected) {
    free(data->stress_cases);
    free(data->stress_case_selected);
    data->stress_cases = NULL;
    data->stress_case_selected = NULL;
    return -1;
  }

  for (int i = 0; i < number_formats; ++i) {
    for (int j = 0; j < formats[i].numb_res; ++j) {
      v4l2_stream_cap_t *cap = &formats[i].list_stream_cap[j];
      if (cap->width <= 0 || cap->height <= 0)
        continue;

      data->stress_cases[data->stress_case_count].format_index = i;
      data->stress_cases[data->stress_case_count].resolution_index = j;
      data->stress_case_selected[data->stress_case_count] = 1;
      data->stress_case_count++;
    }
  }

  return 0;
}

static void populate_fps_combo(startup_dialog_data_t *data) {
  GtkListStore *store =
      GTK_LIST_STORE(gtk_combo_box_get_model(GTK_COMBO_BOX(data->fps)));
  gtk_list_store_clear(store);

  const int format_index = get_selected_format_index(data);
  const int resolution_index = get_selected_resolution_index(data);
  if (format_index < 0 || resolution_index < 0)
    return;

  v4l2_stream_formats_t *formats = v4l2core_get_formats_list(data->vd);
  v4l2_stream_cap_t *cap =
      &formats[format_index].list_stream_cap[resolution_index];

  int default_index = 0;
  char label[32];
  for (int i = 0; i < cap->numb_frates; ++i) {
    snprintf(label, sizeof(label), "%i/%i fps", cap->framerate_denom[i],
             cap->framerate_num[i]);
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(data->fps), label);
    if (data->config->fps_num == cap->framerate_num[i] &&
        data->config->fps_denom == cap->framerate_denom[i]) {
      default_index = i;
    }
  }
  gtk_combo_box_set_active(GTK_COMBO_BOX(data->fps), default_index);
}

static void populate_resolution_combo(startup_dialog_data_t *data) {
  GtkListStore *store = GTK_LIST_STORE(
      gtk_combo_box_get_model(GTK_COMBO_BOX(data->resolution)));
  gtk_list_store_clear(store);
  free(data->resolution_indices);
  data->resolution_indices = NULL;
  data->resolution_count = 0;

  const int format_index = get_selected_format_index(data);
  if (format_index < 0)
    return;

  v4l2_stream_formats_t *formats = v4l2core_get_formats_list(data->vd);
  data->resolution_indices =
      calloc(formats[format_index].numb_res, sizeof(int));
  if (!data->resolution_indices)
    return;

  int default_index = 0;
  char label[32];
  for (int i = 0; i < formats[format_index].numb_res; ++i) {
    v4l2_stream_cap_t *cap = &formats[format_index].list_stream_cap[i];
    if (cap->width <= 0 || cap->height <= 0)
      continue;

    snprintf(label, sizeof(label), "%ix%i", cap->width, cap->height);
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(data->resolution),
                                   label);
    data->resolution_indices[data->resolution_count] = i;
    if (data->config->width == cap->width && data->config->height == cap->height)
      default_index = data->resolution_count;
    data->resolution_count++;
  }
  gtk_combo_box_set_active(GTK_COMBO_BOX(data->resolution), default_index);
  populate_fps_combo(data);
}

static void on_format_changed(GtkComboBox *combo, gpointer user_data) {
  (void)combo;
  populate_resolution_combo((startup_dialog_data_t *)user_data);
}

static void on_resolution_changed(GtkComboBox *combo, gpointer user_data) {
  (void)combo;
  populate_fps_combo((startup_dialog_data_t *)user_data);
}

static void update_mode_sensitive(startup_dialog_data_t *data) {
  const int stress_mode =
      gtk_combo_box_get_active(GTK_COMBO_BOX(data->mode)) == 1;
  gtk_widget_set_sensitive(data->format, !stress_mode);
  gtk_widget_set_sensitive(data->resolution, !stress_mode);
  gtk_widget_set_sensitive(data->fps, !stress_mode);
  gtk_widget_set_sensitive(data->stress_count, stress_mode);
  gtk_widget_set_sensitive(data->stress_open_seconds, stress_mode);
  gtk_widget_set_sensitive(data->stress_close_seconds, stress_mode);
  gtk_widget_set_sensitive(data->stress_pull, stress_mode);
  gtk_widget_set_sensitive(data->stress_select, stress_mode);
}

static void on_mode_changed(GtkComboBox *combo, gpointer user_data) {
  (void)combo;
  update_mode_sensitive((startup_dialog_data_t *)user_data);
}

static int populate_format_combo(startup_dialog_data_t *data) {
  if (!data->vd)
    return -1;

  const int number_formats = v4l2core_get_number_formats(data->vd);
  v4l2_stream_formats_t *formats = v4l2core_get_formats_list(data->vd);
  data->format_indices = calloc(number_formats, sizeof(int));
  if (!data->format_indices)
    return -1;

  int default_index = 0;
  char label[96];
  for (int i = 0; i < number_formats; ++i) {
    if (formats[i].numb_res <= 0)
      continue;

    snprintf(label, sizeof(label), "%s - %s", formats[i].fourcc,
             formats[i].description);
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(data->format), label);
    data->format_indices[data->format_count] = i;
    if ((uint32_t)formats[i].format == data->config->format)
      default_index = data->format_count;
    data->format_count++;
  }

  if (data->format_count <= 0)
    return -1;

  gtk_combo_box_set_active(GTK_COMBO_BOX(data->format), default_index);
  populate_resolution_combo(data);
  rebuild_stress_cases(data);
  return 0;
}

static int open_selected_device(startup_dialog_data_t *data) {
  const int device_index = get_selected_device_index(data);
  if (device_index < 0)
    return -1;

  clear_probe_device(data);
  clear_format_state(data);

  data->vd = v4l2core_init_dev(data->device_paths[device_index]);
  if (!data->vd)
    return -1;

  return populate_format_combo(data);
}

static void on_device_changed(GtkComboBox *combo, gpointer user_data) {
  (void)combo;
  open_selected_device((startup_dialog_data_t *)user_data);
}

static int populate_device_combo(startup_dialog_data_t *data,
                                 const char *current_device) {
  const int max_devices = 64;
  data->device_paths = calloc(max_devices, sizeof(char *));
  if (!data->device_paths)
    return -1;

  int default_index = 0;
  for (int i = 0; i < max_devices; ++i) {
    char path[32];
    char label[160];
    snprintf(path, sizeof(path), "/dev/video%i", i);
    if (!is_capture_device(path, label, sizeof(label)))
      continue;

    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(data->device), label);
    data->device_paths[data->device_count] = strdup(path);
    if (current_device && strcmp(current_device, path) == 0)
      default_index = data->device_count;
    data->device_count++;
  }

  if (data->device_count <= 0)
    return -1;

  gtk_combo_box_set_active(GTK_COMBO_BOX(data->device), default_index);
  return 0;
}

static GtkWidget *add_labeled_combo(GtkWidget *grid, const char *label_text,
                                    int row, GtkWidget **combo) {
  GtkWidget *label = gtk_label_new(label_text);
#if GTK_VER_AT_LEAST(3, 15)
  gtk_label_set_xalign(GTK_LABEL(label), 1);
  gtk_label_set_yalign(GTK_LABEL(label), 0.5);
#else
  gtk_misc_set_alignment(GTK_MISC(label), 1, 0.5);
#endif
  gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);

  *combo = gtk_combo_box_text_new();
  gtk_widget_set_halign(*combo, GTK_ALIGN_FILL);
  gtk_widget_set_hexpand(*combo, TRUE);
  gtk_grid_attach(GTK_GRID(grid), *combo, 1, row, 1, 1);
  return *combo;
}

static GtkWidget *add_labeled_spin(GtkWidget *grid, const char *label_text,
                                   int row, GtkWidget **spin) {
  GtkWidget *label = gtk_label_new(label_text);
#if GTK_VER_AT_LEAST(3, 15)
  gtk_label_set_xalign(GTK_LABEL(label), 1);
  gtk_label_set_yalign(GTK_LABEL(label), 0.5);
#else
  gtk_misc_set_alignment(GTK_MISC(label), 1, 0.5);
#endif
  gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);

  *spin = gtk_spin_button_new_with_range(1, 10000, 1);
  gtk_spin_button_set_digits(GTK_SPIN_BUTTON(*spin), 0);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(*spin), 1);
  gtk_widget_set_halign(*spin, GTK_ALIGN_FILL);
  gtk_widget_set_hexpand(*spin, TRUE);
  gtk_grid_attach(GTK_GRID(grid), *spin, 1, row, 1, 1);
  return *spin;
}

static void show_startup_warning(GtkWindow *parent, const char *message) {
  GtkWidget *dialog = gtk_message_dialog_new(
      parent, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      GTK_MESSAGE_WARNING, GTK_BUTTONS_CLOSE, "%s", message);
  gtk_dialog_run(GTK_DIALOG(dialog));
  gtk_widget_destroy(dialog);
}

static void set_stress_case_checks(GtkWidget *box, int active) {
  GList *children = gtk_container_get_children(GTK_CONTAINER(box));
  for (GList *iter = children; iter != NULL; iter = iter->next) {
    if (GTK_IS_TOGGLE_BUTTON(iter->data))
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(iter->data),
                                   active ? TRUE : FALSE);
  }
  g_list_free(children);
}

static void on_stress_cases_select_all(GtkButton *button, gpointer user_data) {
  (void)button;
  set_stress_case_checks(GTK_WIDGET(user_data), 1);
}

static void on_stress_cases_select_none(GtkButton *button, gpointer user_data) {
  (void)button;
  set_stress_case_checks(GTK_WIDGET(user_data), 0);
}

static int save_stress_case_checks(startup_dialog_data_t *data,
                                   GtkWidget *box) {
  int selected_count = 0;
  GList *children = gtk_container_get_children(GTK_CONTAINER(box));

  for (GList *iter = children; iter != NULL; iter = iter->next) {
    if (!GTK_IS_TOGGLE_BUTTON(iter->data))
      continue;

    const int case_index =
        GPOINTER_TO_INT(g_object_get_data(G_OBJECT(iter->data), "case_index"));
    if (case_index < 0 || case_index >= data->stress_case_count)
      continue;

    if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(iter->data)))
      selected_count++;
  }

  if (selected_count <= 0) {
    g_list_free(children);
    return 0;
  }

  for (GList *iter = children; iter != NULL; iter = iter->next) {
    if (!GTK_IS_TOGGLE_BUTTON(iter->data))
      continue;

    const int case_index =
        GPOINTER_TO_INT(g_object_get_data(G_OBJECT(iter->data), "case_index"));
    if (case_index < 0 || case_index >= data->stress_case_count)
      continue;

    data->stress_case_selected[case_index] =
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(iter->data)) ? 1 : 0;
  }

  g_list_free(children);
  return selected_count;
}

static void on_stress_select_clicked(GtkButton *button, gpointer user_data) {
  startup_dialog_data_t *data = (startup_dialog_data_t *)user_data;
  (void)button;

  if (data->stress_case_count <= 0) {
    show_startup_warning(NULL, _("No stress test item is available."));
    return;
  }

  GtkWidget *dialog = gtk_dialog_new_with_buttons(
      _("Select Stress Test Items"), NULL, GTK_DIALOG_MODAL, _("Cancel"),
      GTK_RESPONSE_CANCEL, _("OK"), GTK_RESPONSE_ACCEPT, NULL);
  gtk_window_set_default_size(GTK_WINDOW(dialog), 420, 520);

  GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
  GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_container_set_border_width(GTK_CONTAINER(outer), 12);
  gtk_box_pack_start(GTK_BOX(content), outer, TRUE, TRUE, 0);

  GtkWidget *button_box = gtk_button_box_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_button_box_set_layout(GTK_BUTTON_BOX(button_box), GTK_BUTTONBOX_SPREAD);
  gtk_box_pack_start(GTK_BOX(outer), button_box, FALSE, FALSE, 0);

  GtkWidget *select_all = gtk_button_new_with_label(_("Select All"));
  GtkWidget *select_none = gtk_button_new_with_label(_("Select None"));
  gtk_container_add(GTK_CONTAINER(button_box), select_all);
  gtk_container_add(GTK_CONTAINER(button_box), select_none);

  GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                 GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
  gtk_box_pack_start(GTK_BOX(outer), scroll, TRUE, TRUE, 0);

  GtkWidget *case_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  gtk_container_add(GTK_CONTAINER(scroll), case_box);

  v4l2_stream_formats_t *formats = v4l2core_get_formats_list(data->vd);
  for (int i = 0; i < data->stress_case_count; ++i) {
    startup_stress_case_t *stress_case = &data->stress_cases[i];
    v4l2_stream_formats_t *format = &formats[stress_case->format_index];
    v4l2_stream_cap_t *cap =
        &format->list_stream_cap[stress_case->resolution_index];
    char label[128];
    snprintf(label, sizeof(label), "%s - %dx%d", format->fourcc, cap->width,
             cap->height);

    GtkWidget *check = gtk_check_button_new_with_label(label);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(check),
                                 data->stress_case_selected[i] ? TRUE : FALSE);
    g_object_set_data(G_OBJECT(check), "case_index", GINT_TO_POINTER(i));
    gtk_box_pack_start(GTK_BOX(case_box), check, FALSE, FALSE, 0);
  }

  g_signal_connect(GTK_BUTTON(select_all), "clicked",
                   G_CALLBACK(on_stress_cases_select_all), case_box);
  g_signal_connect(GTK_BUTTON(select_none), "clicked",
                   G_CALLBACK(on_stress_cases_select_none), case_box);

  gtk_widget_show_all(dialog);

  while (1) {
    const gint response = gtk_dialog_run(GTK_DIALOG(dialog));
    if (response != GTK_RESPONSE_ACCEPT)
      break;

    if (save_stress_case_checks(data, case_box) > 0)
      break;

    show_startup_warning(GTK_WINDOW(dialog),
                         _("Please select at least one stress test item."));
  }

  gtk_widget_destroy(dialog);
}

startup_mode_t gui_gtk3_startup_select(char *device, size_t device_size,
                                       config_t *config, int *stress_count,
                                       int *stress_open_ms, int *stress_close_ms,
                                       int *stress_real_pull,
                                       startup_stress_case_t **stress_cases,
                                       int *stress_case_count) {
  assert(device != NULL);
  assert(config != NULL);
  assert(stress_count != NULL);
  assert(stress_open_ms != NULL);
  assert(stress_close_ms != NULL);
  assert(stress_real_pull != NULL);
  assert(stress_cases != NULL);
  assert(stress_case_count != NULL);
  *stress_count = 0;
  *stress_open_ms = 2000;
  *stress_close_ms = 2000;
  *stress_real_pull = 1;
  *stress_cases = NULL;
  *stress_case_count = 0;

  if (!gtk_init_check(NULL, NULL)) {
    fprintf(stderr, "GUVCVIEW: (startup) Gtk3 can't open display\n");
    return STARTUP_MODE_QUIT;
  }

  startup_dialog_data_t data = {
      .vd = NULL,
      .config = config,
      .device = NULL,
      .mode = NULL,
      .format = NULL,
      .resolution = NULL,
      .fps = NULL,
      .stress_count = NULL,
      .stress_open_seconds = NULL,
      .stress_close_seconds = NULL,
      .stress_pull = NULL,
      .stress_select = NULL,
      .device_paths = NULL,
      .format_indices = NULL,
      .resolution_indices = NULL,
      .stress_cases = NULL,
      .stress_case_selected = NULL,
      .device_count = 0,
      .format_count = 0,
      .resolution_count = 0,
      .stress_case_count = 0,
  };

  GtkWidget *dialog = gtk_dialog_new_with_buttons(
      _("Guvcview Startup"), NULL, GTK_DIALOG_MODAL, _("Quit"),
      GTK_RESPONSE_CANCEL, _("Start"), GTK_RESPONSE_ACCEPT, NULL);
  gtk_window_set_default_size(GTK_WINDOW(dialog), 460, 380);

  GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
  gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
  gtk_box_pack_start(GTK_BOX(content), grid, TRUE, TRUE, 0);

  add_labeled_combo(grid, _("Mode:"), 0, &data.mode);
  gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(data.mode),
                                 _("Normal preview"));
  gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(data.mode),
                                 _("Stress test"));
  gtk_combo_box_set_active(GTK_COMBO_BOX(data.mode), 0);

  add_labeled_combo(grid, _("Device:"), 1, &data.device);
  add_labeled_combo(grid, _("Camera Output:"), 2, &data.format);
  add_labeled_combo(grid, _("Resolution:"), 3, &data.resolution);
  add_labeled_combo(grid, _("Frame Rate:"), 4, &data.fps);
  add_labeled_spin(grid, _("Test Count:"), 5, &data.stress_count);
  add_labeled_spin(grid, _("Stream duration (s):"), 6,
                   &data.stress_open_seconds);
  gtk_spin_button_set_range(GTK_SPIN_BUTTON(data.stress_open_seconds), 1,
                            3600);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(data.stress_open_seconds), 2);
  add_labeled_spin(grid, _("Close interval (s):"), 7,
                   &data.stress_close_seconds);
  gtk_spin_button_set_range(GTK_SPIN_BUTTON(data.stress_close_seconds), 0,
                            3600);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(data.stress_close_seconds), 2);
  data.stress_pull = gtk_check_button_new_with_label(_("Actually pull stream"));
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(data.stress_pull), TRUE);
  gtk_widget_set_halign(data.stress_pull, GTK_ALIGN_START);
  gtk_grid_attach(GTK_GRID(grid), data.stress_pull, 1, 8, 1, 1);
  data.stress_select = gtk_button_new_with_label(_("Select Test Items"));
  gtk_widget_set_halign(data.stress_select, GTK_ALIGN_FILL);
  gtk_widget_set_hexpand(data.stress_select, TRUE);
  gtk_grid_attach(GTK_GRID(grid), data.stress_select, 1, 9, 1, 1);

  if (populate_device_combo(&data, device) != 0) {
    show_startup_warning(GTK_WINDOW(dialog),
                         _("No usable video capture device was found."));
    gtk_widget_destroy(dialog);
    clear_probe_device(&data);
    for (int i = 0; i < data.device_count; ++i)
      free(data.device_paths[i]);
    free(data.device_paths);
    return STARTUP_MODE_QUIT;
  }

  if (open_selected_device(&data) != 0) {
    show_startup_warning(GTK_WINDOW(dialog),
                         _("Could not open the selected video capture device."));
    gtk_widget_destroy(dialog);
    clear_probe_device(&data);
    for (int i = 0; i < data.device_count; ++i)
      free(data.device_paths[i]);
    free(data.device_paths);
    return STARTUP_MODE_QUIT;
  }

  g_signal_connect(GTK_COMBO_BOX_TEXT(data.mode), "changed",
                   G_CALLBACK(on_mode_changed), &data);
  g_signal_connect(GTK_COMBO_BOX_TEXT(data.device), "changed",
                   G_CALLBACK(on_device_changed), &data);
  g_signal_connect(GTK_COMBO_BOX_TEXT(data.format), "changed",
                   G_CALLBACK(on_format_changed), &data);
  g_signal_connect(GTK_COMBO_BOX_TEXT(data.resolution), "changed",
                   G_CALLBACK(on_resolution_changed), &data);
  g_signal_connect(GTK_BUTTON(data.stress_select), "clicked",
                   G_CALLBACK(on_stress_select_clicked), &data);

  gtk_widget_show_all(dialog);
  update_mode_sensitive(&data);

  startup_mode_t mode = STARTUP_MODE_QUIT;
  while (1) {
    const gint response = gtk_dialog_run(GTK_DIALOG(dialog));
    if (response != GTK_RESPONSE_ACCEPT) {
      mode = STARTUP_MODE_QUIT;
      break;
    }

    const int device_index = get_selected_device_index(&data);
    if (device_index < 0)
      continue;

    strncpy(device, data.device_paths[device_index], device_size - 1);
    device[device_size - 1] = '\0';

    if (gtk_combo_box_get_active(GTK_COMBO_BOX(data.mode)) == 1) {
      const int count =
          gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(data.stress_count));
      const int open_seconds = gtk_spin_button_get_value_as_int(
          GTK_SPIN_BUTTON(data.stress_open_seconds));
      const int close_seconds = gtk_spin_button_get_value_as_int(
          GTK_SPIN_BUTTON(data.stress_close_seconds));
      if (count <= 0 || count > 10000)
        continue;
      if (open_seconds <= 0 || open_seconds > 3600 || close_seconds < 0 ||
          close_seconds > 3600)
        continue;
      *stress_count = count;
      *stress_open_ms = open_seconds * 1000;
      *stress_close_ms = close_seconds * 1000;
      *stress_real_pull =
          gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(data.stress_pull))
              ? 1
              : 0;
      int selected_count = 0;
      for (int i = 0; i < data.stress_case_count; ++i) {
        if (data.stress_case_selected[i])
          selected_count++;
      }
      if (selected_count <= 0) {
        show_startup_warning(GTK_WINDOW(dialog),
                             _("Please select at least one stress test item."));
        continue;
      }

      *stress_cases = calloc(selected_count, sizeof(startup_stress_case_t));
      if (!*stress_cases) {
        show_startup_warning(GTK_WINDOW(dialog),
                             _("Could not allocate stress test item list."));
        continue;
      }

      for (int i = 0, out_index = 0; i < data.stress_case_count; ++i) {
        if (!data.stress_case_selected[i])
          continue;
        (*stress_cases)[out_index++] = data.stress_cases[i];
      }
      *stress_case_count = selected_count;
      mode = STARTUP_MODE_STRESS;
      break;
    }

    const int format_index = get_selected_format_index(&data);
    const int resolution_index = get_selected_resolution_index(&data);
    const int fps_index = gtk_combo_box_get_active(GTK_COMBO_BOX(data.fps));
    if (format_index < 0 || resolution_index < 0 || fps_index < 0)
      continue;

    v4l2_stream_formats_t *formats = v4l2core_get_formats_list(data.vd);
    v4l2_stream_cap_t *cap =
        &formats[format_index].list_stream_cap[resolution_index];
    data.config->format = formats[format_index].format;
    data.config->width = cap->width;
    data.config->height = cap->height;
    data.config->fps_num = cap->framerate_num[fps_index];
    data.config->fps_denom = cap->framerate_denom[fps_index];

    mode = STARTUP_MODE_NORMAL;
    break;
  }

  gtk_widget_destroy(dialog);
  while (gtk_events_pending())
    gtk_main_iteration();
  clear_probe_device(&data);
  for (int i = 0; i < data.device_count; ++i)
    free(data.device_paths[i]);
  free(data.device_paths);
  free(data.resolution_indices);
  free(data.format_indices);
  free(data.stress_case_selected);
  free(data.stress_cases);
  return mode;
}
