// The home screen: shows the apps and opens the one you tap.
#pragma once

#include <stddef.h>
#include "app_core.h"

#ifdef __cplusplus
extern "C" {
#endif

// Builds the launcher on a new screen and returns it (not loaded yet).
lv_obj_t *launcher_create(const app_t *const *apps, size_t count);

// Called by app_core each time an app closes.
void launcher_on_home(const app_t *closed);

#ifdef __cplusplus
}
#endif
