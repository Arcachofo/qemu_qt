#pragma once

#include <stddef.h>

void qemu_wifi_ap_add_option(const char *spec);
size_t qemu_wifi_ap_option_count(void);
const char *qemu_wifi_ap_option_get(size_t index);
