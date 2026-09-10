/******************************************************************************#
#           guvcview              http://guvcview.sourceforge.net              #
*******************************************************************************/

#ifndef GUI_GTK3_STARTUP_H
#define GUI_GTK3_STARTUP_H

#include <stddef.h>

#include "config.h"
#include "gviewv4l2core.h"

typedef enum _startup_mode_t {
  STARTUP_MODE_QUIT = 0,
  STARTUP_MODE_NORMAL = 1,
  STARTUP_MODE_STRESS = 2,
} startup_mode_t;

typedef struct _startup_stress_case_t {
  int format_index;
  int resolution_index;
} startup_stress_case_t;

startup_mode_t gui_gtk3_startup_select(char *device, size_t device_size,
                                       config_t *config, int *stress_count,
                                       int *stress_open_ms, int *stress_close_ms,
                                       int *stress_real_pull,
                                       startup_stress_case_t **stress_cases,
                                       int *stress_case_count);

#endif
