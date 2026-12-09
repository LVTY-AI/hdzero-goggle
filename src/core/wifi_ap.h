#pragma once

#include <stdio.h>

#include "core/settings.h"

#define PORTAL_BIN "/mnt/app/app/record/portal"

// Writes the line that starts portal in the background. ip != NULL enables
// the captive portal (DNS + redirects, AP mode); NULL runs the web viewer only
// (client mode). Returns 0 on success, -1 on write error.
int wifi_write_portal_cmd(FILE *fp, const char *ip);

// Both return 0 on success, -1 on write error.
int wifi_ap_write_start_script(FILE *fp, const wifi_t *wifi);
int wifi_ap_write_dhcp_conf(FILE *fp, const wifi_t *wifi);
