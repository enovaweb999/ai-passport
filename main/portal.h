// main/portal.h - setup web form (HTTP on :80) + catch-all DNS (UDP :53) on the
// hotspot. Started / stopped by net.c only.
#pragma once

#include "esp_err.h"

esp_err_t portal_start(void);
void portal_stop(void);
