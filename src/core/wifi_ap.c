#include "wifi_ap.h"

#include "util/strings.h"

int wifi_ap_write_start_script(FILE *fp, const wifi_t *wifi) {
    fprintf(fp, "#!/bin/sh\n");
    fprintf(fp, "insmod /mnt/app/ko/xradio_mac.ko\n");
    fprintf(fp, "insmod /mnt/app/ko/xradio_core.ko\n");
    fprintf(fp, "insmod /mnt/app/ko/xradio_wlan.ko\n");
    fprintf(fp, "ifconfig wlan0 ");
    str_write_shell_arg(fp, wifi->ip_addr);
    fprintf(fp, " netmask ");
    str_write_shell_arg(fp, wifi->netmask);
    fprintf(fp, " up\n");
    fprintf(fp, "hostapd /tmp/hostapd.conf&\n");
    fprintf(fp, "udhcpd /tmp/udhcpd.conf&\n");
    fprintf(fp, "/mnt/app/app/record/rtspLive > /tmp/rtspLive.log 2>&1 &\n");
    return wifi_write_portal_cmd(fp, wifi->ip_addr);
}

int wifi_write_portal_cmd(FILE *fp, const char *ip) {
    fprintf(fp, PORTAL_BIN);
    if (ip) {
        fprintf(fp, " -i ");
        str_write_shell_arg(fp, ip);
    }
    fprintf(fp, " > /tmp/portal.log 2>&1 &\n");
    return ferror(fp) ? -1 : 0;
}

int wifi_ap_write_dhcp_conf(FILE *fp, const wifi_t *wifi) {
    int ip[4] = {0, 0, 0, 0};
    sscanf(wifi->ip_addr, "%d.%d.%d.%d", &ip[3], &ip[2], &ip[1], &ip[0]);
    fprintf(fp, "start\t%d.%d.%d.100\n", ip[3], ip[2], ip[1]);
    fprintf(fp, "end\t%d.%d.%d.254\n", ip[3], ip[2], ip[1]);
    fprintf(fp, "interface\twlan0\n");
    fprintf(fp, "opt\tdns\t%s\n", wifi->ip_addr);
    fprintf(fp, "option\tsubnet\t%s\n", wifi->netmask);
    fprintf(fp, "opt\trouter\t%s\n", wifi->ip_addr);
    fprintf(fp, "option\tdomain\tlocal\n");
    fprintf(fp, "option\tlease\t864000\n");
    return ferror(fp) ? -1 : 0;
}
