// Over-the-air updates: verify the running image, check for deployments, install, roll back.
#pragma once

#include "esp_err.h"

esp_err_t ota_start(void);
