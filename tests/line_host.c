/* line_host.c - host CLI around rcd_line.c for tests/test_rcdash.py:
 *   rcd_line_host parse  "<line>"                         -> "ok ble=.. have=0x.. lt=.. ... err=.." or "bad"
 *   rcd_line_host screen "<line>|-" AGE RATE "<source>|-" -> the screen lines
 *   rcd_line_host time   MS DECIMALS                       -> formatted time
 */
#include "rcd_line.h"

int main(int argc, char **argv) {
    RcdFrame f;
    char buf[1024];
    if (argc == 3 && !strcmp(argv[1], "parse")) {
        if (!rcd_parse(argv[2], &f)) { printf("bad\n"); return 1; }
        int n = snprintf(buf, sizeof buf, "ok ble=%d have=0x%x", f.ble, f.have);
        for (int k = 0; k < RCD_NKEYS; k++)
            if (f.have & (1u << k)) n += snprintf(buf + n, sizeof buf - (size_t)n, " %s=%ld", rcd_key_name(k), (long)f.v[k]);
        if (f.err[0]) snprintf(buf + n, sizeof buf - (size_t)n, " err=%s", f.err);
        printf("%s\n", buf);
        return 0;
    }
    if (argc == 6 && !strcmp(argv[1], "screen")) {
        int have = strcmp(argv[2], "-") && rcd_parse(argv[2], &f);
        RcdLink link;
        link.source = strcmp(argv[5], "-") ? argv[5] : 0;
        link.age_s = strtol(argv[3], 0, 10);
        link.rate_hz = (unsigned)strtol(argv[4], 0, 10);
        link.bad = 0;
        rcd_screen(have ? &f : 0, &link, buf, sizeof buf);
        printf("%s", buf);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "time")) {
        rcd_fmt_time((int32_t)strtol(argv[2], 0, 10), (int)strtol(argv[3], 0, 10), buf, sizeof buf);
        printf("%s\n", buf);
        return 0;
    }
    printf("usage: rcd_line_host parse LINE | screen LINE AGE RATE SOURCE | time MS DEC\n");
    return 64;
}
