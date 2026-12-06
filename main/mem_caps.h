#pragma once

// Where large, rarely touched buffers go: PSRAM on boards that have it, the
// ordinary heap on those that don't (the Cardputer-Adv).

#include "sdkconfig.h"
#include "esp_heap_caps.h"

#if CONFIG_SPIRAM
#define MALLOC_CAP_LARGE MALLOC_CAP_SPIRAM
#else
#define MALLOC_CAP_LARGE MALLOC_CAP_DEFAULT
#endif

// An ESP32 build without PSRAM (the Cardputer-Adv): the EchoLink station list
// is kept in a file rather than RAM, and the server list is capped.
#if CONFIG_SPIRAM || CONFIG_EL_LINUX
#define EL_LOW_MEMORY 0
#else
#define EL_LOW_MEMORY 1
#endif
