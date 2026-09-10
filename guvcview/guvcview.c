/******************************************************************************#
#           guvcview              http://guvcview.sourceforge.net              #
#                                                                              #
#           Paulo Assis <pj.assis@gmail.com>                                   #
#                                                                              #
# This program is free software; you can redistribute it and/or modify         #
# it under the terms of the GNU General Public License as published by         #
# the Free Software Foundation; either version 2 of the License, or            #
# (at your option) any later version.                                          #
#                                                                              #
# This program is distributed in the hope that it will be useful,              #
# but WITHOUT ANY WARRANTY; without even the implied warranty of               #
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the                #
# GNU General Public License for more details.                                 #
#                                                                              #
# You should have received a copy of the GNU General Public License            #
# along with this program; if not, write to the Free Software                  #
# Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA    #
#                                                                              #
*******************************************************************************/

#include <errno.h>
#include <locale.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "config.h"
#include "core_io.h"
#include "gui.h"
#include "gview.h"
#include "gviewencoder.h"
#include "gviewrender.h"
#include "gviewv4l2core.h"
#include "options.h"
#include "video_capture.h"
#if ENABLE_GTK3
#include "gui_gtk3.h"
#include "gui_gtk3_startup.h"
#endif

int debug_level = 0;

static __THREAD_TYPE capture_thread;

__MUTEX_TYPE capture_mutex = __STATIC_MUTEX_INIT;
__COND_TYPE capture_cond;

static void trim_ascii(char *text) {
  char *start = text;
  while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n')
    start++;

  if (start != text)
    memmove(text, start, strlen(start) + 1);

  char *end = text + strlen(text);
  while (end > text &&
         (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' ||
          end[-1] == '\n')) {
    *--end = '\0';
  }
}

static int parse_bool_value(const char *value) {
  return strcasecmp(value, "1") == 0 || strcasecmp(value, "true") == 0 ||
         strcasecmp(value, "yes") == 0 || strcasecmp(value, "on") == 0;
}

static void apply_startup_policy(options_t *my_options, config_t *my_config) {
  const char *policy_files[] = {
      PACKAGE_SYSCONF_DIR "/sx_guvcview_startup.conf",
      "./sx_guvcview_startup.conf",
      "./install_sx/etc/sx_guvcview_startup.conf",
      "../etc/sx_guvcview_startup.conf",
  };

  FILE *fp = NULL;
  for (size_t i = 0; i < sizeof(policy_files) / sizeof(policy_files[0]); ++i) {
    fp = fopen(policy_files[i], "r");
    if (fp)
      break;
  }

  if (!fp)
    return;

  char line[160];
  while (fgets(line, sizeof(line), fp)) {
    trim_ascii(line);
    if (line[0] == '\0' || line[0] == '#')
      continue;

    char *eq = strchr(line, '=');
    if (!eq)
      continue;

    *eq = '\0';
    char *key = line;
    char *value = eq + 1;
    trim_ascii(key);
    trim_ascii(value);

    if (strcmp(key, "force_gui") == 0) {
      strncpy(my_config->gui, value, sizeof(my_config->gui) - 1);
      my_config->gui[sizeof(my_config->gui) - 1] = '\0';
    } else if (strcmp(key, "force_disable_libv4l2") == 0) {
      my_options->disable_libv4l2 = parse_bool_value(value);
    }
  }

  fclose(fp);
}

static void sleep_ms(int milliseconds) {
  struct timespec req = {.tv_sec = milliseconds / 1000,
                         .tv_nsec = (milliseconds % 1000) * 1000000L};
  while (nanosleep(&req, &req) < 0 && errno == EINTR) {
  }
}

static volatile sig_atomic_t stress_preview_stop_requested = 0;

static int stress_preview_wait_ms(int milliseconds) {
  const int step_ms = 100;
  int waited_ms = 0;

  while (waited_ms < milliseconds) {
    if (stress_preview_stop_requested)
      return -1;

    int current_step = milliseconds - waited_ms;
    if (current_step > step_ms)
      current_step = step_ms;

    sleep_ms(current_step);
    waited_ms += current_step;
  }

  return stress_preview_stop_requested ? -1 : 0;
}

typedef struct _stress_preview_control_t {
  v4l2_dev_t *vd;
  const char *device;
  const startup_stress_case_t *cases;
  int case_count;
  int rounds;
  int open_ms;
  int close_ms;
} stress_preview_control_t;

static void apply_first_case_to_device(v4l2_dev_t *vd, config_t *my_config,
                                       const startup_stress_case_t *cases,
                                       int case_count) {
  v4l2_stream_formats_t *formats = v4l2core_get_formats_list(vd);

  if (!cases || case_count <= 0)
    return;

  int format_index = cases[0].format_index;
  int res_index = cases[0].resolution_index;
  v4l2_stream_cap_t *cap = &formats[format_index].list_stream_cap[res_index];

  v4l2core_prepare_new_format(vd, formats[format_index].format);
  v4l2core_prepare_new_resolution(vd, cap->width, cap->height);
  if (cap->numb_frates > 0)
    v4l2core_define_fps(vd, cap->framerate_num[0], cap->framerate_denom[0]);
  my_config->format = formats[format_index].format;
  my_config->width = cap->width;
  my_config->height = cap->height;
  if (cap->numb_frates > 0) {
    my_config->fps_num = cap->framerate_num[0];
    my_config->fps_denom = cap->framerate_denom[0];
  }
}

static void configure_case_to_device(v4l2_dev_t *vd, config_t *my_config,
                                     int format_index, int res_index) {
  v4l2_stream_formats_t *format =
      &v4l2core_get_formats_list(vd)[format_index];
  v4l2_stream_cap_t *cap = &format->list_stream_cap[res_index];
  v4l2core_prepare_new_format(vd, format->format);
  v4l2core_prepare_new_resolution(vd, cap->width, cap->height);
  if (cap->numb_frates > 0)
    v4l2core_define_fps(vd, cap->framerate_num[0], cap->framerate_denom[0]);
  my_config->format = format->format;
  my_config->width = cap->width;
  my_config->height = cap->height;
  if (cap->numb_frates > 0) {
    my_config->fps_num = cap->framerate_num[0];
    my_config->fps_denom = cap->framerate_denom[0];
  }
}

static void *stress_preview_controller_loop(void *arg) {
  stress_preview_control_t *ctx = (stress_preview_control_t *)arg;
  v4l2_dev_t *vd = ctx->vd;
  const char *home = getenv("HOME");
  char *result_file =
      smart_cat(home && home[0] ? home : ".", '/', "uvc_stress_test_result.txt");
  if (!result_file) {
    quit_callback(NULL);
    return NULL;
  }

  FILE *fp = fopen(result_file, "w");
  if (!fp) {
    fprintf(stderr, "GUVCVIEW: could not open stress result file %s: %s\n",
            result_file, strerror(errno));
    free(result_file);
    quit_callback(NULL);
    return NULL;
  }

  const int number_formats = v4l2core_get_number_formats(vd);
  v4l2_stream_formats_t *formats = v4l2core_get_formats_list(vd);
  (void)number_formats;
  int cases_per_round = ctx->case_count;

  fprintf(fp, "# Seevision UVC stress test result\n");
  fprintf(fp, "# mode=active\n");
  fprintf(fp, "# device=%s\n", ctx->device);
  fprintf(fp, "# rounds=%d\n", ctx->rounds);
  fprintf(fp, "# cases_per_round=%d\n", cases_per_round);
  fprintf(fp, "# total_cases=%d\n", cases_per_round * ctx->rounds);
  fprintf(fp, "# open_seconds=%d\n", ctx->open_ms / 1000);
  fprintf(fp, "# close_seconds=%d\n", ctx->close_ms / 1000);
  fprintf(fp, "# result file=%s\n", result_file);
  fprintf(fp, "\n");
  fprintf(fp, "round,case,format,width,height,result,frames,detail\n");

  stress_preview_counter_enable(1);

  for (int round = 1; round <= ctx->rounds; ++round) {
    for (int case_index = 1; case_index <= ctx->case_count; ++case_index) {
      int format_index = ctx->cases[case_index - 1].format_index;
      int res_index = ctx->cases[case_index - 1].resolution_index;
      v4l2_stream_formats_t *format = &formats[format_index];
      v4l2_stream_cap_t *cap = &format->list_stream_cap[res_index];

      if (stress_preview_stop_requested)
        goto stress_done;

      if (!(round == 1 && case_index == 1)) {
        configure_case_to_device(vd, config_get(), format_index, res_index);
        gui_gtk3_sync_video_controls_from_device();
        request_format_update();
      } else {
        gui_gtk3_sync_video_controls_from_device();
      }

      stress_preview_counter_reset();
      int open_interrupted = stress_preview_wait_ms(ctx->open_ms);
      uint64_t frames = stress_preview_counter_get_and_reset();

      render_set_preview_black(1);
      int stop_ret = v4l2core_request_stop_stream(vd);
      if (open_interrupted) {
        fprintf(fp, "%d,%d,%s,%d,%d,interrupted,%llu,interrupted_open\n",
                round, case_index, format->fourcc, cap->width, cap->height,
                (unsigned long long)frames);
        fflush(fp);
        goto stress_done;
      }

      int close_interrupted = stress_preview_wait_ms(ctx->close_ms);
      if (close_interrupted) {
        fprintf(fp, "%d,%d,%s,%d,%d,interrupted,%llu,interrupted_close\n",
                round, case_index, format->fourcc, cap->width, cap->height,
                (unsigned long long)frames);
        fflush(fp);
        goto stress_done;
      }

      fprintf(fp, "%d,%d,%s,%d,%d,%s,%llu,%s\n", round, case_index,
              format->fourcc, cap->width, cap->height,
              (stop_ret == 0 && frames > 0) ? "success" : "fail",
              (unsigned long long)frames,
              (stop_ret == 0) ? "preview" : "stop_failed");
      fflush(fp);

      if (case_index != ctx->case_count || round != ctx->rounds)
        render_prepare_preview_stream();
    }
  }

stress_done:
  stress_preview_counter_enable(0);

  int write_error = fflush(fp);
  if (fsync(fileno(fp)))
    write_error = -1;
  if (fclose(fp))
    write_error = -1;

  if (write_error) {
    fprintf(stderr, "GUVCVIEW: error writing stress result file %s: %s\n",
            result_file, strerror(errno));
    free(result_file);
    quit_callback(NULL);
    return NULL;
  }

  printf("GUVCVIEW: stress test result saved to %s\n", result_file);
  free(result_file);
  quit_callback(NULL);
  return NULL;
}

static int write_stress_plan(v4l2_dev_t *vd, const char *device,
                             int stress_count, int open_ms, int close_ms,
                             const startup_stress_case_t *stress_cases,
                             int stress_case_count) {
  const char *home = getenv("HOME");
  char *result_file =
      smart_cat(home && home[0] ? home : ".", '/', "uvc_stress_test_result.txt");
  if (!result_file)
    return -1;

  FILE *fp = fopen(result_file, "w");
  if (!fp) {
    fprintf(stderr, "GUVCVIEW: could not open stress result file %s: %s\n",
            result_file, strerror(errno));
    free(result_file);
    return -1;
  }

  const int number_formats = v4l2core_get_number_formats(vd);
  v4l2_stream_formats_t *formats = v4l2core_get_formats_list(vd);
  (void)number_formats;
  int cases_per_round = stress_case_count;

  fprintf(fp, "# Seevision UVC stress test result\n");
  fprintf(fp, "# mode=dry_run\n");
  fprintf(fp, "# device=%s\n", device);
  fprintf(fp, "# rounds=%d\n", stress_count);
  fprintf(fp, "# cases_per_round=%d\n", cases_per_round);
  fprintf(fp, "# total_cases=%d\n", cases_per_round * stress_count);
  fprintf(fp, "# open_seconds=%d\n", open_ms / 1000);
  fprintf(fp, "# close_seconds=%d\n", close_ms / 1000);
  fprintf(fp, "# result file=%s\n", result_file);
  fprintf(fp, "\n");
  fprintf(fp, "round,case,format,width,height,result,frames,detail\n");

  for (int round = 1; round <= stress_count; ++round) {
    for (int case_index = 1; case_index <= stress_case_count; ++case_index) {
      int format_index = stress_cases[case_index - 1].format_index;
      int res_index = stress_cases[case_index - 1].resolution_index;
      v4l2_stream_formats_t *format = &formats[format_index];
      v4l2_stream_cap_t *cap = &format->list_stream_cap[res_index];
      fprintf(fp, "%d,%d,%s,%d,%d,not_run,0,dry_run_only\n", round,
              case_index, format->fourcc, cap->width, cap->height);
    }
  }

  int write_error = fflush(fp);
  if (fsync(fileno(fp)))
    write_error = -1;
  if (fclose(fp))
    write_error = -1;

  if (write_error) {
    fprintf(stderr, "GUVCVIEW: error writing stress result file %s: %s\n",
            result_file, strerror(errno));
    free(result_file);
    return -1;
  }

  printf("GUVCVIEW: stress test dry-run result saved to %s\n", result_file);
  free(result_file);
  return 0;
}

static int start_video_capture_thread(options_t *my_options,
                                      config_t *my_config, v4l2_dev_t *vd) {
  /*
   * prepare format:
   *   doing this inside the capture thread may create a race
   *   condition with gui_attach, as it requires the current
   *   format to be set
   */
  v4l2core_prepare_new_format(vd, my_config->format);
  /*prepare resolution*/
  v4l2core_prepare_new_resolution(vd, my_config->width, my_config->height);
  /*try to set the video stream format on the device*/
  int ret = v4l2core_update_current_format(vd);

  if (ret != E_OK) {
    fprintf(stderr, "GUCVIEW: could not set the defined stream format\n");
    fprintf(stderr, "GUCVIEW: trying first listed stream format\n");

    v4l2core_prepare_valid_format(vd);
    v4l2core_prepare_valid_resolution(vd);
    ret = v4l2core_update_current_format(vd);

    if (ret != E_OK) {
      fprintf(stderr,
              "GUCVIEW: also could not set the first listed stream format\n");
      fprintf(stderr, "GUVCVIEW: Video capture failed\n");

      gui_error("Guvcview error",
                "could not start a video stream in the device", 1);
      return -1;
    }
  }

  __INIT_COND(&capture_cond);
  __LOCK_MUTEX(&capture_mutex);

  capture_loop_data_t cl_data;
  cl_data.options = (void *)my_options;
  cl_data.config = (void *)my_config;

  ret = __THREAD_CREATE(&capture_thread, capture_loop, (void *)&cl_data);

  if (ret) {
    fprintf(stderr, "GUVCVIEW: Video thread creation failed\n");
    gui_error("Guvcview error", "could not start the video capture thread", 1);
    __UNLOCK_MUTEX(&capture_mutex);
    __CLOSE_COND(&capture_cond);
    return -1;
  } else if (debug_level > 2) {
    printf("GUVCVIEW: created capture thread with tid: %u\n",
           (unsigned int)capture_thread);
  }

  struct timespec now;
  clock_gettime(CLOCK_REALTIME, &now);
  now.tv_sec += 5; /*wait at most 5 seconds for capture_cond*/
  ret = __COND_TIMED_WAIT(&capture_cond, &capture_mutex, &now);
  __UNLOCK_MUTEX(&capture_mutex);
  __CLOSE_COND(&capture_cond);

  if (ret == ETIMEDOUT)
    fprintf(stderr, "GUVCVIEW: capture_cond wait timedout (5 sec)\n");
  else if (ret != 0)
    fprintf(stderr, "GUVCVIEW: capture_cond wait unknown error: %i\n", ret);

  return 0;
}

/*
 * signal callback
 * args:
 *    signum - signal number
 *
 * return: none
 */
void signal_callback_handler(int signum) {
  printf("GUVCVIEW Caught signal %d\n", signum);

  switch (signum) {
  case SIGINT:
    /* Terminate program */
    quit_callback(NULL);
    break;

  case SIGUSR1:
    gui_click_video_capture_button();
    break;

  case SIGUSR2:
    /* save image */
    video_capture_save_image();
    break;
  }
}

int main(int argc, char *argv[]) {
  /*check stack size*/
  const rlim_t kStackSize = 128L * 1024L * 1024L; /* min stack size = 128 Mb*/
  struct rlimit rl;
  int result;

  result = getrlimit(RLIMIT_STACK, &rl);
  if (result == 0) {
    if (rl.rlim_cur < kStackSize) {
      rl.rlim_cur = kStackSize;
      result = setrlimit(RLIMIT_STACK, &rl);
      if (result != 0) {
        fprintf(stderr, "GUVCVIEW: setrlimit returned result = %d\n", result);
      }
    }
  }

  // Register signal and signal handler
  signal(SIGINT, signal_callback_handler);
  signal(SIGUSR1, signal_callback_handler);
  signal(SIGUSR2, signal_callback_handler);

  /*localization*/
  char *lc_all = setlocale(LC_ALL, "");
  char *lc_dir = bindtextdomain(GETTEXT_PACKAGE, PACKAGE_LOCALE_DIR);
  bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
  char *txtdom = textdomain(GETTEXT_PACKAGE);

  /*parse command line options*/
  if (options_parse(argc, argv))
    return 0;

  printf("GUVCVIEW: version %s\n", VERSION);

  /*get command line options*/
  options_t *my_options = options_get();

  char *config_path = smart_cat(getenv("HOME"), '/', ".config/guvcview2");
  mkdir(config_path, 0777);

  char *device_name = get_file_basename(my_options->device);

  char *config_file = smart_cat(config_path, '/', device_name);

  /*clean strings*/
  free(config_path);
  free(device_name);

  /*load config data*/
  config_load(config_file);

  /*update config with options*/
  config_update(my_options);

  /*get config data*/
  config_t *my_config = config_get();

  apply_startup_policy(my_options, my_config);

  debug_level = my_options->verbosity;

  if (debug_level > 1)
    printf("GUVCVIEW: language catalog=> dir:%s type:%s cat:%s.mo\n", lc_dir,
           lc_all, txtdom);

  /*select render API*/
  int render = RENDER_SDL;

  if (strcasecmp(my_config->render, "none") == 0)
    render = RENDER_NONE;
  else if (strcasecmp(my_config->render, "sdl") == 0) {
#if ENABLE_SDL2
    render = RENDER_SDL;
#elif ENABLE_SFML
    render = RENDER_SFML;
    printf(
        "GUVCVIEW: not build with sdl2 support (rebuild with --enable-sdl2)\n");
    printf("GUVCVIEW: using sfml render instead\n");
#else
    render = RENDER_NONE;
    printf("GUVCVIEW: not build with sfml or sdl2 support\n");
    printf("GUVCVIEW: not rendering any video preview\n");
#endif
  } else if (strcasecmp(my_config->render, "sfml") == 0) {
#if ENABLE_SFML
    render = RENDER_SFML;
#elif ENABLE_SDL2
    render = RENDER_SDL;
    printf(
        "GUVCVIEW: not build with sfml support (rebuild with --enable-sfml)\n");
    printf("GUVCVIEW: using sdl2 render instead\n");
#else
    render = RENDER_NONE;
    printf("GUVCVIEW: not build with sfml or sdl2 support\n");
    printf("GUVCVIEW: not rendering any video preview\n");
#endif
  }

/*select default gui API*/
#if ENABLE_GTK3
  int gui = GUI_GTK3;
#elif ENABLE_QT6
  int gui = GUI_QT6;
#else
  int gui = GUI_NONE;
#endif

  if (strncasecmp(my_config->gui, "none", 4) == 0)
    gui = GUI_NONE;
  else if (strncasecmp(my_config->gui, "gtk3", 4) == 0) {
#if ENABLE_GTK3
    gui = GUI_GTK3;
#elif ENABLE_QT6
    gui = GUI_QT6;
    fprintf(stderr, "Guvcview was not build with Gtk3 support: using Qt6\n");
    strncpy(my_config->gui, "qt6", 4);
#else
    gui = GUI_NONE;
    fprintf(stderr, "Guvcview was not build with gui support\n");
    strncpy(my_config->gui, "none", 4);
#endif
  } else if (strncasecmp(my_config->gui, "qt6", 3) == 0) {
#if ENABLE_QT6
    gui = GUI_QT6;
#elif ENABLE_GTK3
    gui = GUI_GTK3;
    fprintf(stderr, "Guvcview was not build with Qt6 support: using Gtk3\n");
    strncpy(my_config->gui, "gtk3", 5);
#else
    gui = GUI_NONE;
    fprintf(stderr, "Guvcview was not build with gui support\n");
    strncpy(my_config->gui, "none", 5);
#endif
  }

  if (debug_level > 0)
    printf("Guvcview: using GUI %i for option %c%c%c\n", gui, my_config->gui[0],
           my_config->gui[1], my_config->gui[2]);

  set_gui_api(gui);

  /*select audio API*/
  int audio = AUDIO_PORTAUDIO;

  if (strcasecmp(my_config->audio, "none") == 0)
    audio = AUDIO_NONE;
  else if (strcasecmp(my_config->audio, "port") == 0)
    audio = AUDIO_PORTAUDIO;
#if HAS_PULSEAUDIO
  else if (strcasecmp(my_config->audio, "pulse") == 0)
    audio = AUDIO_PULSE;
#endif

  if (debug_level > 1)
    printf("GUVCVIEW: main thread (tid: %u)\n",
           (unsigned int)syscall(SYS_gettid));

  /*set the v4l2 core verbosity*/
  v4l2core_set_verbosity(debug_level);

  if (my_options->disable_libv4l2)
    v4l2core_disable_libv4l2();

#if ENABLE_GTK3
  int startup_stress_count = 0;
  int startup_stress_open_ms = 2000;
  int startup_stress_close_ms = 2000;
  int startup_stress_real_pull = 1;
  startup_stress_case_t *startup_stress_cases = NULL;
  int startup_stress_case_count = 0;
  startup_mode_t startup_mode = STARTUP_MODE_NORMAL;
  __THREAD_TYPE stress_thread;
  int stress_thread_started = 0;
  stress_preview_control_t stress_ctx = {.vd = NULL,
                                         .device = NULL,
                                         .rounds = 0,
                                         .open_ms = 2000,
                                         .close_ms = 2000};
#endif

#if ENABLE_GTK3
  if (!my_options->control_panel && gui == GUI_GTK3) {
    startup_mode = gui_gtk3_startup_select(
        my_options->device, sizeof(my_options->device), my_config,
        &startup_stress_count, &startup_stress_open_ms,
        &startup_stress_close_ms, &startup_stress_real_pull,
        &startup_stress_cases, &startup_stress_case_count);
    if (startup_mode == STARTUP_MODE_QUIT) {
      config_clean();
      options_clean();
      free(config_file);
      return 0;
    }

    char *selected_config_path =
        smart_cat(getenv("HOME"), '/', ".config/guvcview2");
    char *selected_device_name = get_file_basename(my_options->device);
    char *selected_config_file =
        smart_cat(selected_config_path, '/', selected_device_name);
    free(config_file);
    config_file = selected_config_file;
    free(selected_config_path);
    free(selected_device_name);
  }
#endif

  /*set the v4l2core device (redefines language catalog)*/
  v4l2_dev_t *vd = create_v4l2_device_handler(my_options->device);
  if (!vd) {
    char message[55];
    snprintf(message, 54, "no video device (%s) found", my_options->device);
    gui_error("Guvcview error", message, 1);
    config_clean();
    options_clean();
    free(startup_stress_cases);
    free(config_file);
    return -1;
  } else
    set_render_flag(render);

#if ENABLE_GTK3
  if (startup_mode == STARTUP_MODE_STRESS) {
    if (startup_stress_real_pull) {
      apply_first_case_to_device(vd, my_config, startup_stress_cases,
                                 startup_stress_case_count);
      stress_ctx.vd = vd;
      stress_ctx.device = my_options->device;
      stress_ctx.cases = startup_stress_cases;
      stress_ctx.case_count = startup_stress_case_count;
      stress_ctx.rounds = startup_stress_count;
      stress_ctx.open_ms = startup_stress_open_ms;
      stress_ctx.close_ms = startup_stress_close_ms;
    } else {
      int ret = write_stress_plan(vd, my_options->device, startup_stress_count,
                                  startup_stress_open_ms,
                                  startup_stress_close_ms, startup_stress_cases,
                                  startup_stress_case_count);
      close_v4l2_device_handler();
      config_clean();
      options_clean();
      free(startup_stress_cases);
      free(config_file);
      return ret;
    }
  }
#endif

  /*select capture method*/
  if (strcasecmp(my_config->capture, "read") == 0)
    v4l2core_set_capture_method(vd, IO_READ);
  else
    v4l2core_set_capture_method(vd, IO_MMAP);

  /*set software autofocus sort method*/
  v4l2core_soft_autofocus_set_sort(AUTOF_SORT_INSERT);

  /*set the intended fps*/
  v4l2core_define_fps(vd, my_config->fps_num, my_config->fps_denom);

  /*set fx masks*/
  set_render_fx_mask(my_config->video_fx);
  set_audio_fx_mask(my_config->audio_fx);

  set_fx_bin_threshold(my_config->fx_bin_threshold);

  /*set OSD mask*/
  /*make sure VU meter OSD is disabled since it's set by the audio capture*/
  my_config->osd_mask &= ~REND_OSD_VUMETER_MONO;
  my_config->osd_mask &= ~REND_OSD_VUMETER_STEREO;
  render_set_osd_mask(my_config->osd_mask);

  /*select video codec*/
  if (debug_level > 1)
    printf("GUVCVIEW: setting video codec to '%s'\n", my_config->video_codec);

  int vcodec_ind = encoder_get_video_codec_ind_4cc(my_config->video_codec);
  if (vcodec_ind < 0) {
    char message[50];
    snprintf(message, 49, "invalid video codec '%s' using raw input",
             my_config->video_codec);
    gui_error("Guvcview warning", message, 0);

    fprintf(stderr, "GUVCVIEW: invalid video codec '%s' using raw input\n",
            my_config->video_codec);
    vcodec_ind = 0;
  }
  set_video_codec_ind(vcodec_ind);

  /*select audio codec*/
  if (debug_level > 1)
    printf("GUVCVIEW: setting audio codec to '%s'\n", my_config->audio_codec);
  int acodec_ind = encoder_get_audio_codec_ind_name(my_config->audio_codec);
  if (acodec_ind < 0) {
    char message[50];
    snprintf(message, 49, "invalid audio codec '%s' using pcm input",
             my_config->audio_codec);
    gui_error("Guvcview warning", message, 0);

    fprintf(stderr, "GUVCVIEW: invalid audio codec '%s' using pcm input\n",
            my_config->audio_codec);
    acodec_ind = 0;
  }
  set_audio_codec_ind(acodec_ind);

  /*check if need to load a profile*/
  if (my_options->prof_filename)
    v4l2core_load_control_profile(vd, my_options->prof_filename);

  /*set the profile file*/
  if (!my_config->profile_name)
    my_config->profile_name = strdup(get_profile_name());
  if (!my_config->profile_path)
    my_config->profile_path = strdup(get_profile_path());
  set_profile_name(my_config->profile_name);
  set_profile_path(my_config->profile_path);

  /*set the video file*/
  if (!my_config->video_name)
    my_config->video_name = strdup(get_video_name());
  if (!my_config->video_path)
    my_config->video_path = strdup(get_video_path());
  set_video_name(my_config->video_name);
  set_video_path(my_config->video_path);

  /*set the photo(image) file*/
  if (!my_config->photo_name)
    my_config->photo_name = strdup(get_photo_name());
  if (!my_config->photo_path)
    my_config->photo_path = strdup(get_photo_path());
  set_photo_name(my_config->photo_name);
  set_photo_path(my_config->photo_path);

  /*set audio interface verbosity*/
  audio_set_verbosity(debug_level);

  /*create the inital audio context (stored staticly in video_capture)*/
  audio_context_t *audio_ctx =
      create_audio_context(audio, my_config->audio_device);

  if (audio_ctx != NULL)
    my_config->audio_device = audio_get_device_index(audio_ctx);
  else
    fprintf(stderr, "GUVCVIEW: couldn't get a valid audio context for the "
                    "selected api - disabling audio\n");

  encoder_set_verbosity(debug_level);

  int capture_started = 0;

  /*start capture thread if not in control_panel mode*/
  if (!my_options->control_panel) {
    if (start_video_capture_thread(my_options, my_config, vd) != 0)
      goto cleanup;
    capture_started = 1;
  }

  /*initialize the gui */
  gui_attach(800, 600, my_options->control_panel);

#if ENABLE_GTK3
  if (startup_mode == STARTUP_MODE_STRESS && startup_stress_real_pull) {
    gui_gtk3_set_stress_controls_locked(1);
    gui_gtk3_sync_video_controls_from_device();
    stress_preview_stop_requested = 0;

    int ret = __THREAD_CREATE(&stress_thread, stress_preview_controller_loop,
                              (void *)&stress_ctx);
    if (ret) {
      fprintf(stderr, "GUVCVIEW: stress controller thread creation failed\n");
      quit_callback(NULL);
      __THREAD_JOIN(capture_thread);
      capture_started = 0;
      goto cleanup;
    }
    stress_thread_started = 1;
  }
#endif

  /*run the gui loop*/
  gui_run();
  stress_preview_stop_requested = 1;

  if (debug_level > 2)
    printf("GUVCVIEW: joining capture thread\n");
  if (stress_thread_started)
    __THREAD_JOIN(stress_thread);
  if (capture_started)
    __THREAD_JOIN(capture_thread);

cleanup:
  if (debug_level > 1)
    printf("GUVCVIEW: closing audio context\n");
  /*closes the audio context (stored staticly in video_capture)*/
  close_audio_context();
  /*closes the v4l2 device handler (stored staticly in video_capture)*/
  close_v4l2_device_handler();

  /*save config before cleaning the options*/
  config_save(config_file);

  if (config_file)
    free(config_file);

  config_clean();
  options_clean();
  free(startup_stress_cases);

  if (debug_level > 0)
    printf("GUVCVIEW: good bye\n");

  return 0;
}
