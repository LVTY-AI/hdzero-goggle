#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/wifi_ap.h"

static char *render(int (*fn)(FILE *, const wifi_t *), const wifi_t *w) {
    char *buf = NULL;
    size_t len = 0;
    FILE *fp = open_memstream(&buf, &len);
    assert(fp);
    assert(fn(fp, w) == 0);
    fclose(fp);
    return buf;
}

int main(void) {
    wifi_t w;
    memset(&w, 0, sizeof(w));
    strcpy(w.ip_addr, "192.168.2.122");
    strcpy(w.netmask, "255.255.255.0");
    strcpy(w.gateway, "192.168.2.1");

    char *s = render(wifi_ap_write_start_script, &w);
    assert(strstr(s, "#!/bin/sh\n") == s);
    assert(strstr(s, "insmod /mnt/app/ko/xradio_mac.ko\ninsmod /mnt/app/ko/xradio_core.ko\ninsmod /mnt/app/ko/xradio_wlan.ko\n"));
    assert(strstr(s, "ifconfig wlan0 '192.168.2.122' netmask '255.255.255.0' up\n"));
    assert(strstr(s, "hostapd /tmp/hostapd.conf&\nudhcpd /tmp/udhcpd.conf&\n"));
    assert(!strstr(s, "route add"));
    const char *rtsp = strstr(s, "/mnt/app/app/record/rtspLive > /tmp/rtspLive.log 2>&1 &\n");
    const char *portal = strstr(s, "/mnt/app/app/record/portal -i '192.168.2.122' > /tmp/portal.log 2>&1 &\n");
    assert(rtsp && portal && rtsp < portal);
    free(s);

    strcpy(w.ip_addr, "1.2.3.4'x");
    s = render(wifi_ap_write_start_script, &w);
    assert(strstr(s, "-i '1.2.3.4'\\''x'"));
    free(s);

    // Client mode: web server only, no captive-portal IP.
    char *buf = NULL;
    size_t blen = 0;
    FILE *fp = open_memstream(&buf, &blen);
    assert(fp);
    assert(wifi_write_portal_cmd(fp, NULL) == 0);
    fclose(fp);
    assert(strcmp(buf, "/mnt/app/app/record/portal > /tmp/portal.log 2>&1 &\n") == 0);
    free(buf);

    strcpy(w.ip_addr, "192.168.2.122");
    char *d = render(wifi_ap_write_dhcp_conf, &w);
    assert(strstr(d, "start\t192.168.2.100\n"));
    assert(strstr(d, "end\t192.168.2.254\n"));
    assert(strstr(d, "opt\tdns\t192.168.2.122\n"));
    assert(strstr(d, "opt\trouter\t192.168.2.122\n"));
    assert(strstr(d, "option\tsubnet\t255.255.255.0\n"));
    assert(!strstr(d, "0.0.0.0"));
    free(d);

    puts("PASS");
    return 0;
}
