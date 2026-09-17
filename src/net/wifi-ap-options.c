#include "qemu/osdep.h"
#include "net/wifi-ap-options.h"

static GPtrArray *wifi_ap_options;

void qemu_wifi_ap_add_option(const char *spec)
{
    if (!wifi_ap_options) {
        wifi_ap_options = g_ptr_array_new_with_free_func(g_free);
    }
    g_ptr_array_add(wifi_ap_options, g_strdup(spec));
}

size_t qemu_wifi_ap_option_count(void)
{
    return wifi_ap_options ? wifi_ap_options->len : 0;
}

const char *qemu_wifi_ap_option_get(size_t index)
{
    if (!wifi_ap_options || index >= wifi_ap_options->len) {
        return NULL;
    }
    return g_ptr_array_index(wifi_ap_options, index);
}
